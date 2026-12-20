param(
    [int]$Seed = 18102026,
    [int]$Kills = 100
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$vssProd = Join-Path $root "vss\vss.exe"
$vssTest = Join-Path $root "vss\vss_durable_test.exe"
$rfScript = Join-Path $root "examples\flagship\report_factory\report_factory.vss"
$sqliteExe = Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\sqlite3.exe"

if (-not (Test-Path $vssProd)) { throw "Missing production binary: $vssProd" }
if (-not (Test-Path $vssTest)) { throw "Missing test binary: $vssTest" }

$baseDir = Join-Path $env:TEMP "vss_phase18_stress_10k"
if (Test-Path $baseDir) { Remove-Item -Recurse -Force $baseDir }
New-Item -ItemType Directory -Path $baseDir | Out-Null

# Independent reference implementation of Report Factory student evaluation
$FirstNames = @("Aarav", "Ananya", "Vivaan", "Diya", "Aditya", "Ishita", "Rohan", "Kavya", "Arjun", "Meera", "Siddharth", "Nisha", "Kiran", "Pooja", "Vikram", "Sneha", "Rahul", "Tanvi", "Nikhil", "Riya")
$LastNames = @("Sharma", "Patel", "Reddy", "Nair", "Iyer", "Verma", "Gupta", "Mehta", "Joshi", "Rao", "Singh", "Kumar", "Das", "Bose", "Kulkarni", "Desai", "Menon", "Choudhary", "Bhat", "Kapoor")

function Get-ExpectedReport([int]$id) {
    $sid = "STU-" + $id.ToString("D5")
    $sname = $FirstNames[($id * 7 + 3) % 20] + " " + $LastNames[($id * 13 + 5) % 20]
    $m1 = 30 + (($id * 17 + 11) % 71)
    $m2 = 30 + (($id * 23 + 19) % 71)
    $m3 = 30 + (($id * 29 + 7) % 71)
    $m4 = 30 + (($id * 31 + 13) % 71)
    $m5 = 30 + (($id * 37 + 29) % 71)
    $total = $m1 + $m2 + $m3 + $m4 + $m5
    $pct = $total / 5.0
    $grade = if ($pct -ge 90) { "A+" } elseif ($pct -ge 80) { "A" } elseif ($pct -ge 70) { "B" } elseif ($pct -ge 60) { "C" } elseif ($pct -ge 50) { "D" } else { "F" }
    $status = if ($m1 -lt 35 -or $m2 -lt 35 -or $m3 -lt 35 -or $m4 -lt 35 -or $m5 -lt 35 -or $pct -lt 40) { "FAIL" } else { "PASS" }
    $pctStr = $pct.ToString("G15", [System.Globalization.CultureInfo]::InvariantCulture)
    $badgeColor = if ($status -eq "FAIL") { "#991b1b" } else { "#166534" }
    $badgeBg = if ($status -eq "FAIL") { "#fee2e2" } else { "#dcfce7" }
    $tdS = "padding:8px 12px;border-bottom:1px solid #e2e8f0;text-align:left;"
    $thS = "padding:8px 12px;border-bottom:1px solid #e2e8f0;text-align:left;background:#f1f5f9;"
    $html = "<!DOCTYPE html><html lang=`"en`"><head><meta charset=`"UTF-8`"><title>Report Card - $sid</title></head>" +
        "<body style=`"font-family:system-ui,sans-serif;background:#f8fafc;color:#0f172a;margin:32px;`">" +
        "<main style=`"max-width:640px;margin:auto;background:#fff;border:1px solid #e2e8f0;border-radius:10px;padding:24px;`">" +
        "<h1 style=`"margin:0 0 6px;font-size:22px;`">VSS Academy Report Card</h1>" +
        "<div style=`"color:#475569;margin-bottom:16px;`">Student ID: <strong>$sid</strong> | Name: <strong>$sname</strong></div>" +
        "<table style=`"width:100%;border-collapse:collapse;margin:16px 0;`"><thead><tr><th style=`"$thS`">Subject</th><th style=`"$thS`">Marks (Max 100)</th></tr></thead><tbody>" +
        "<tr><td style=`"$tdS`">Mathematics</td><td style=`"$tdS`">$m1</td></tr>" +
        "<tr><td style=`"$tdS`">Science</td><td style=`"$tdS`">$m2</td></tr>" +
        "<tr><td style=`"$tdS`">English</td><td style=`"$tdS`">$m3</td></tr>" +
        "<tr><td style=`"$tdS`">History</td><td style=`"$tdS`">$m4</td></tr>" +
        "<tr><td style=`"$tdS`">Computing</td><td style=`"$tdS`">$m5</td></tr>" +
        "</tbody></table>" +
        "<p><strong>Total:</strong> $total / 500 | <strong>Percentage:</strong> $pctStr% | <strong>Grade:</strong> $grade | <span style=`"display:inline-block;padding:3px 10px;border-radius:999px;font-weight:700;color:$badgeColor;background:$badgeBg;`">$status</span></p>" +
        "</main></body></html>"
    return @{ sid = $sid; html = $html; total = $total }
}

try {
    # 1. Baseline uninterrupted execution
    $cleanState = Join-Path $baseDir "clean_state"
    $cleanOut = Join-Path $baseDir "clean_out"
    $env:VSS_STATE_DIR = $cleanState
    $env:VSS_OUTPUT_DIR = $cleanOut
    $swClean = [Diagnostics.Stopwatch]::StartNew()
    $cleanRes = (& $vssProd run --json $rfScript | ConvertFrom-Json)
    $swClean.Stop()
    if ($cleanRes.status -ne "COMPLETED" -or $cleanRes.committed_items -ne 10000) {
        throw "Clean 10k baseline failed"
    }
    $cleanSec = [math]::Round($swClean.Elapsed.TotalSeconds, 3)
    Write-Host "Clean 10,000-report baseline: ${cleanSec}s"

    # 2. 100-interruption stress run with deterministic seed
    $stressState = Join-Path $baseDir "stress_state"
    $stressOut = Join-Path $baseDir "stress_out"
    New-Item -ItemType Directory -Path $stressOut -Force | Out-Null
    $sentinelFile = Join-Path $stressOut "unrelated_user_file.txt"
    [System.IO.File]::WriteAllText($sentinelFile, "DO_NOT_TOUCH_18_10", [System.Text.UTF8Encoding]::new($false))

    $rng = New-Object System.Random($Seed)
    $stages = @("BEFORE_INTENT", "AFTER_INTENT", "DURING_TMP_WRITE", "AFTER_TMP_COMPLETE", "BEFORE_PUBLISH", "AFTER_PUBLISH_BEFORE_DB", "AFTER_DB_COMMIT")

    # Generate 100 strictly increasing kill positions across [1..10000] (1 per 100-item window)
    $killPlan = @()
    $window = [int][math]::Floor(10000 / $Kills)
    for ($k = 0; $k -lt $Kills; $k++) {
        $lo = $k * $window + 1
        $hi = if ($k -eq ($Kills - 1)) { 10000 } else { ($k + 1) * $window }
        $item = $rng.Next($lo, $hi + 1)
        $stage = $stages[$rng.Next(0, $stages.Length)]
        $killPlan += @{ idx = ($k + 1); item = $item; stage = $stage }
    }

    $runId = $null
    $actualKills = 0
    $peakRssBytes = [int64]0
    $resumeLatenciesMs = New-Object System.Collections.Generic.List[double]
    $totalReusedArtifacts = 0
    $totalRepairedArtifacts = 0

    $swStress = [Diagnostics.Stopwatch]::StartNew()

    for ($k = 0; $k -lt $killPlan.Count; $k++) {
        $kp = $killPlan[$k]
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $vssTest
        $psi.Arguments = if ($k -eq 0) { "run `"$rfScript`"" } else { "resume $runId" }
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        $psi.EnvironmentVariables["VSS_STATE_DIR"] = $stressState
        $psi.EnvironmentVariables["VSS_OUTPUT_DIR"] = $stressOut
        $psi.EnvironmentVariables["VSS_ARTIFACT_PAUSE_STAGE"] = $kp.stage
        $psi.EnvironmentVariables["VSS_ARTIFACT_PAUSE_ITEM"] = "$($kp.item)"

        $swStep = [Diagnostics.Stopwatch]::StartNew()
        $proc = [System.Diagnostics.Process]::Start($psi)
        $marker = "ARTIFACT_TEST_BREAKPOINT_$($kp.stage)_$($kp.item)"
        $hit = $false
        $deadline = [DateTime]::UtcNow.AddSeconds(60)
        while ([DateTime]::UtcNow -lt $deadline) {
            try {
                if (-not $proc.HasExited) {
                    $proc.Refresh()
                    if ($proc.PeakWorkingSet64 -gt $peakRssBytes) { $peakRssBytes = $proc.PeakWorkingSet64 }
                }
            } catch {}
            $line = $proc.StandardOutput.ReadLine()
            if ($null -eq $line) {
                if ($proc.HasExited) { break }
                Start-Sleep -Milliseconds 5
                continue
            }
            if ($line -match '^Run ID:\s*(\S+)') { $runId = $Matches[1] }
            if ($line -eq $marker) {
                $hit = $true
                try {
                    $proc.Refresh()
                    if ($proc.PeakWorkingSet64 -gt $peakRssBytes) { $peakRssBytes = $proc.PeakWorkingSet64 }
                } catch {}
                $proc.Kill()
                $proc.WaitForExit()
                $actualKills++
                break
            }
        }
        $swStep.Stop()
        if ($k -gt 0) { $resumeLatenciesMs.Add($swStep.Elapsed.TotalMilliseconds) }
        if (-not $hit) {
            if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
            $errOut = $proc.StandardError.ReadToEnd()
            throw "Kill #$($kp.idx) did not hit $marker (runId=$runId, err=$errOut)"
        }
        if (($actualKills % 25) -eq 0) {
            Write-Host "  ... $actualKills / $Kills forced terminations completed (last item=$($kp.item), stage=$($kp.stage))"
        }
    }

    # Final resume to complete
    $env:VSS_STATE_DIR = $stressState
    $env:VSS_OUTPUT_DIR = $stressOut
    $env:VSS_ARTIFACT_PAUSE_STAGE = $null
    $env:VSS_ARTIFACT_PAUSE_ITEM = $null
    $swFinal = [Diagnostics.Stopwatch]::StartNew()
    $finalRes = (& $vssProd resume $runId --json | ConvertFrom-Json)
    $swFinal.Stop()
    $resumeLatenciesMs.Add($swFinal.Elapsed.TotalMilliseconds)
    $swStress.Stop()

    if ($finalRes.status -ne "COMPLETED" -or $finalRes.committed_items -ne 10000) {
        throw "Final resume did not complete: $($finalRes | ConvertTo-Json -Compress)"
    }

    # Idempotent re-resume check
    $idempRes = (& $vssProd resume $runId --json | ConvertFrom-Json)
    if (-not $idempRes.already_completed -or $idempRes.reused_artifacts -ne 10000) {
        throw "Completed job re-resume was not idempotent: $($idempRes | ConvertTo-Json -Compress)"
    }

    # vss verify check
    $verRes = (& $vssProd verify $runId --json | ConvertFrom-Json)
    if (-not $verRes.fully_verified -or $verRes.verified -ne 10000 -or $verRes.missing -ne 0 -or $verRes.modified_or_conflict -ne 0) {
        throw "vss verify failed: $($verRes | ConvertTo-Json -Compress)"
    }

    # Independent verification of all 10,000 HTML files & contents
    $reportsDir = Join-Path $stressOut "reports"
    $allFiles = Get-ChildItem -Path $reportsDir -File
    $tmpLeftovers = Get-ChildItem -Path $stressOut -Recurse -Filter "*.vss_tmp*" -ErrorAction SilentlyContinue
    $missing = 0
    $incorrect = 0
    $totalOutBytes = [int64]0
    for ($id = 1; $id -le 10000; $id++) {
        $exp = Get-ExpectedReport $id
        $fpath = Join-Path $reportsDir ("student_" + $exp.sid + ".html")
        if (-not (Test-Path $fpath)) {
            $missing++
            continue
        }
        $fi = Get-Item $fpath
        $totalOutBytes += $fi.Length
        $actualHtml = [System.IO.File]::ReadAllText($fpath, [System.Text.UTF8Encoding]::new($false))
        if ($actualHtml -ne $exp.html) {
            $incorrect++
            if ($incorrect -le 3) { Write-Host "MISMATCH ID ${id}:" }
        }
    }

    $unrelatedOk = ([System.IO.File]::ReadAllText($sentinelFile, [System.Text.UTF8Encoding]::new($false)) -eq "DO_NOT_TOUCH_18_10")
    $dbBytes = (Get-ChildItem -Path $stressState -Filter "durable.sqlite*" | Measure-Object -Property Length -Sum).Sum

    # Latency stats
    $sortedLat = $resumeLatenciesMs | Sort-Object
    $medLat = [math]::Round($sortedLat[[int]($sortedLat.Count * 0.50)], 2)
    $p95Lat = [math]::Round($sortedLat[[int]([math]::Min($sortedLat.Count - 1, [math]::Floor($sortedLat.Count * 0.95)))], 2)
    $maxLat = [math]::Round($sortedLat[$sortedLat.Count - 1], 2)

    $stressSec = [math]::Round($swStress.Elapsed.TotalSeconds, 3)
    $peakRssMb = [math]::Round($peakRssBytes / 1MB, 2)
    $outMb = [math]::Round($totalOutBytes / 1MB, 2)
    $dbMb = [math]::Round($dbBytes / 1MB, 2)

    Write-Host ""
    Write-Host "=== PHASE 18.10 FLAGSHIP STRESS TEST RESULTS ==="
    Write-Host "Run ID:                    $runId"
    Write-Host "Random Seed:               $Seed"
    Write-Host "Actual Forced Kills:       $actualKills / $Kills"
    Write-Host "Clean 10k Execution Time:  ${cleanSec}s"
    Write-Host "Interrupted Total Time:    ${stressSec}s"
    Write-Host "Resume Latency Median:     ${medLat} ms"
    Write-Host "Resume Latency P95:        ${p95Lat} ms"
    Write-Host "Resume Latency Max:        ${maxLat} ms"
    Write-Host "HTML Files Found:          $($allFiles.Count)"
    Write-Host "Missing Reports:           $missing"
    Write-Host "Incorrect Reports:         $incorrect"
    Write-Host "Leftover Temp Files:       $($tmpLeftovers.Count)"
    Write-Host "Unrelated File Untouched:  $unrelatedOk"
    Write-Host "Total Output Size:         ${outMb} MB ($totalOutBytes bytes)"
    Write-Host "SQLite+WAL Footprint:      ${dbMb} MB ($dbBytes bytes)"
    Write-Host "Worker Peak RSS:           ${peakRssMb} MB"
    Write-Host "Final Resume Reused Art:   $($finalRes.reused_artifacts)"
    Write-Host "Final Resume Repaired Art: $($finalRes.repaired_artifacts)"
    Write-Host "Final Resume Published:    $($finalRes.published_artifacts)"
    Write-Host "vss verify fully_verified: $($verRes.fully_verified)"

    if ($allFiles.Count -ne 10000 -or $missing -ne 0 -or $incorrect -ne 0 -or $tmpLeftovers.Count -ne 0 -or -not $unrelatedOk -or $actualKills -ne $Kills) {
        throw "Flagship stress test invariants failed!"
    }
    Write-Host "FLAGSHIP 10,000-REPORT / 100-CRASH STRESS TEST PASSED!"
} finally {
    $env:VSS_STATE_DIR = $null
    $env:VSS_OUTPUT_DIR = $null
    $env:VSS_ARTIFACT_PAUSE_STAGE = $null
    $env:VSS_ARTIFACT_PAUSE_ITEM = $null
    if (Test-Path $baseDir) { Remove-Item -Recurse -Force $baseDir -ErrorAction SilentlyContinue }
}
