param(
    [int]$Total = 1000000,
    [int]$BatchSize = 5000,
    [int]$Interruptions = 100,
    [int]$Seed = 20261220
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$vssProd = Join-Path $root "vss\vss.exe"
$vssTest = Join-Path $root "vss\vss_durable_test.exe"
$sqliteCli = (Get-Command sqlite3.exe -ErrorAction SilentlyContinue).Source
if (-not $sqliteCli) {
    $cand = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\sqlite3.exe"
    if (Test-Path $cand) { $sqliteCli = $cand }
}
if (-not $sqliteCli) { throw "sqlite3.exe not found" }

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("vss_1m_stress_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

try {
    $jobFile = Join-Path $tmpDir "stress_1m.vss"
    Set-Content $jobFile "durable task stress_squares needs ids`n    repeat each id in ids`n        emit id, id * id`n        checkpoint every $BatchSize items`n    finish`nfinish`nstress_squares(range(1, $Total))" -Encoding ASCII

    # Generate 100 strictly increasing deterministic crash points across [1..Total-1]
    $rng = New-Object System.Random($Seed)
    $step = [int][Math]::Floor($Total / ($Interruptions + 1))
    $crashPoints = @()
    for ($k = 1; $k -le $Interruptions; $k++) {
        $lo = ($k - 1) * $step + 1
        $hi = $k * $step
        $crashPoints += $rng.Next($lo, $hi)
    }

    # 1. Measure uninterrupted durable baseline
    $sClean = Join-Path $tmpDir "clean_state"
    $env:VSS_STATE_DIR = $sClean
    $swClean = [System.Diagnostics.Stopwatch]::StartNew()
    $rClean = (& $vssProd run --json $jobFile | ConvertFrom-Json)
    $swClean.Stop()
    if ($rClean.committed_items -ne $Total) { throw "Uninterrupted run failed" }
    $cleanDbSize = (Get-Item (Join-Path $sClean "durable.sqlite")).Length

    # 2. Run with 100 forced process terminations
    $sCrash = Join-Path $tmpDir "crash_state"
    $swStress = [System.Diagnostics.Stopwatch]::StartNew()
    $runId = $null
    $recomputedEst = 0

    for ($idx = 0; $idx -lt $crashPoints.Count; $idx++) {
        $pt = $crashPoints[$idx]
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $vssTest
        if ($null -eq $runId) {
            $psi.Arguments = "run `"$jobFile`""
        } else {
            $psi.Arguments = "resume $runId"
        }
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        $psi.EnvironmentVariables["VSS_STATE_DIR"] = $sCrash
        if ($env:VSS_SQLITE_LIB) { $psi.EnvironmentVariables["VSS_SQLITE_LIB"] = $env:VSS_SQLITE_LIB }
        $psi.EnvironmentVariables["VSS_DURABLE_PAUSE_AT_ITEM"] = "$pt"

        $p = [System.Diagnostics.Process]::Start($psi)
        $hitBreakpoint = $false
        while (-not $p.StandardOutput.EndOfStream) {
            $line = $p.StandardOutput.ReadLine()
            if ($null -eq $runId -and $line -match '^Run ID:\s*(\S+)') { $runId = $Matches[1] }
            if ($line -match "DURABLE_TEST_BREAKPOINT_AT_$pt") {
                $hitBreakpoint = $true
                $p.Kill()
                $p.WaitForExit()
                break
            }
        }
        if (-not $hitBreakpoint) { $p.WaitForExit() }
        $recomputedEst += ($pt % $BatchSize)
    }

    # Final resume to completion
    $env:VSS_STATE_DIR = $sCrash
    $swFinalRes = [System.Diagnostics.Stopwatch]::StartNew()
    $rFinal = (& $vssProd resume $runId --json | ConvertFrom-Json)
    $swFinalRes.Stop()
    $swStress.Stop()

    if ($rFinal.committed_items -ne $Total) { throw "Final resume committed $($rFinal.committed_items) != $Total" }

    # Independent SQLite verification of EVERY record (count, min, max, duplicates, wrong values)
    $dbCrash = Join-Path $sCrash "durable.sqlite"
    $verifyRow = (& $sqliteCli $dbCrash "SELECT COUNT(*), COUNT(DISTINCT item_id), MIN(item_id), MAX(item_id), SUM(CASE WHEN CAST(serialized_result AS INTEGER) != item_id * item_id THEN 1 ELSE 0 END) FROM results WHERE run_id='$runId';" | Out-String).Trim()
    $parts = $verifyRow -split '\|'
    $rowCount = [int64]$parts[0]
    $distinctCount = [int64]$parts[1]
    $minId = [int64]$parts[2]
    $maxId = [int64]$parts[3]
    $wrongVals = [int64]$parts[4]
    $crashDbSize = (Get-Item $dbCrash).Length

    if ($rowCount -ne $Total -or $distinctCount -ne $Total -or $minId -ne 1 -or $maxId -ne $Total -or $wrongVals -ne 0) {
        throw "Verification FAILED: rowCount=$rowCount distinct=$distinctCount min=$minId max=$maxId wrong=$wrongVals"
    }

    Write-Host "=== 1,000,000-RECORD / 100-INTERRUPTION STRESS TEST PASSED ==="
    Write-Host "Total records:              $rowCount"
    Write-Host "Distinct records:           $distinctCount"
    Write-Host "Missing records:            $($Total - $distinctCount)"
    Write-Host "Duplicate committed results:$($rowCount - $distinctCount)"
    Write-Host "Incorrect values:           $wrongVals"
    Write-Host "Batch size:                 $BatchSize"
    Write-Host "Random seed:                $Seed"
    Write-Host "Interruptions:              $Interruptions"
    Write-Host ("Uninterrupted durable time: {0:N2} s (throughput: {1:N0} rec/s)" -f $swClean.Elapsed.TotalSeconds, ($Total / $swClean.Elapsed.TotalSeconds))
    Write-Host ("100-crash stress total:     {0:N2} s" -f $swStress.Elapsed.TotalSeconds)
    Write-Host ("Final resume latency:       {0:N2} ms" -f $swFinalRes.Elapsed.TotalMilliseconds)
    Write-Host "Recomputed uncommitted est: $recomputedEst items"
    Write-Host ("Clean DB size:              {0:N2} MB" -f ($cleanDbSize / 1MB))
    Write-Host ("Stress DB size:             {0:N2} MB" -f ($crashDbSize / 1MB))
} finally {
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpDir
}
