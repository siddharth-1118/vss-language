$ErrorActionPreference = "Stop"

$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$vssExe = "$root\vss\vss.exe"
$rtC = "$root\tests\vss_native_rt.c"
$tmpDir = "$root\tests\.m9_1_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null
. "$PSScriptRoot\find_vcvars.ps1"
$vcvars = Get-VssVcVars64

function Get-Stats($vals) {
    $sorted = $vals | Sort-Object
    $n = $sorted.Count
    $median = if ($n % 2 -eq 1) { $sorted[[int]($n / 2)] } else { ($sorted[$n/2 - 1] + $sorted[$n/2]) / 2.0 }
    return @{ median = $median; min = $sorted[0]; max = $sorted[$n - 1] }
}

Write-Host "=== 1. M9.1 Unmodified Systems Oracle Differential Tests ==="
$sysOracleCases = @(
    @{
        name = "sys_i64_boundaries"
        expected = "-9223372036854775807`n9223372036854775807`nyes`nno"
        src = @"
profile systems
task add_edge(a: i64, b: i64) -> i64
    send a + b
finish
task cmp_signed(a: i64, b: i64) -> Bool
    send a below b
finish
task cmp_unsigned(a: u64, b: u64) -> Bool
    send a below b
finish
say add_edge(-9223372036854775807, 0)
say add_edge(9223372036854775806, 1)
say cmp_signed(-1, 1)
say cmp_unsigned(-1 as u64, 1 as u64)
"@
    },
    @{
        name = "sys_casts_and_trunc_div"
        expected = "-14`n-2`n-1`n3"
        src = @"
profile systems
task sdiv(a: i64, b: i64) -> i64
    send a / b
finish
task srem(a: i64, b: i64) -> i64
    send a % b
finish
make narrowed: i8 = 511 as i8
make f_to_i: i64 = 3.9 as i64
say sdiv(-100, 7)
say srem(-100, 7)
say (narrowed as i64)
say f_to_i
"@
    },
    @{
        name = "sys_edit_ref_and_calls"
        expected = "57"
        src = @"
profile systems
task bump(r: edit i64, delta: i64)
    make cur: i64 = *r
    make nxt: i64 = cur + delta
    *r = nxt
finish
make v: i64 = 42
when yes
    make r: edit i64 = edit v
    bump(r, 15)
finish
say v
"@
    }
)

foreach ($c in $sysOracleCases) {
    $vssFile = "$tmpDir\$($c.name).vss"
    $objFile = "$tmpDir\$($c.name).obj"
    $exeFile = "$tmpDir\$($c.name).exe"
    Set-Content -Path $vssFile -Value $c.src -Encoding ASCII

    & $vssExe compile-native $vssFile -o $objFile --force | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "compile-native failed for $($c.name)" }
    cmd /c "call `"$vcvars`" >nul && cl.exe /nologo /O2 /W3 `"$rtC`" `"$objFile`" /Fe:`"$exeFile`" >nul"
    if ($LASTEXITCODE -ne 0) { throw "MSVC link failed for $($c.name)" }

    $natOut = ((& $exeFile | Out-String) -replace "`r`n", "`n").Trim()
    if ($LASTEXITCODE -ne 0) { throw "native execution failed for $($c.name)" }
    if ($natOut -ne $c.expected) {
        throw "Oracle mismatch ($($c.name)):`nExpected:`n$($c.expected)`nActual:`n$natOut"
    }
    Write-Host ("  [PASS] {0,-26} (unmodified Systems vs oracle)" -f $c.name)
}

Write-Host "`n=== 2. M9.1 Split Benchmark (5 Runs Each, Median/Min/Max) ==="
$noopVss = "$tmpDir\noop.vss"
$noopObj = "$tmpDir\noop.obj"
$noopExe = "$tmpDir\noop.exe"
Set-Content -Path $noopVss -Value "profile systems`nsay 0`n" -Encoding ASCII
& $vssExe compile-native $noopVss -o $noopObj --force | Out-Null
cmd /c "call `"$vcvars`" >nul && cl.exe /nologo /O2 /W3 `"$rtC`" `"$noopObj`" /Fe:`"$noopExe`" >nul"

$startupTimes = @()
for ($r = 0; $r -lt 5; $r++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $noopExe | Out-Null
    $sw.Stop()
    $startupTimes += $sw.Elapsed.TotalMilliseconds
}
$startupStats = Get-Stats $startupTimes

$benchVss = "$tmpDir\bench.vss"
$benchVmVss = "$tmpDir\bench.vm.vss"
$benchObj = "$tmpDir\bench.obj"
$benchExe = "$tmpDir\bench.exe"
$benchSrc = @"
profile systems
task step_val(x: i64) -> i64
    when (x % 2) same_as 0
        send x * 3
    otherwise
        send (x * 2) + 1
    finish
finish
task run_bench(iters: i64) -> i64
    make i: i64 = 1
    make acc: i64 = 0
    during i at_most iters
        acc = acc + step_val(i)
        i = i + 1
    finish
    send acc
finish
say run_bench(500000)
"@
Set-Content -Path $benchVss -Value $benchSrc -Encoding ASCII
$benchVmSrc = (($benchSrc -replace '(?m)^profile systems\r?\n', '') -replace ':\s*(i64|f64|Bool)\b', '') -replace '\s*->\s*(i64|f64|Bool)\b', ''
Set-Content -Path $benchVmVss -Value $benchVmSrc -Encoding ASCII

$feTimes = @()
$mirTimes = @()
$cgTimes = @()
for ($r = 0; $r -lt 5; $r++) {
    $tOut = (& $vssExe compile-native $benchVss -o $benchObj --force --timings | Out-String)
    if ($tOut -match 'frontend_ms=([0-9.]+)\s+mir_safety_ms=([0-9.]+)\s+codegen_emit_ms=([0-9.]+)') {
        $feTimes += [double]$Matches[1]
        $mirTimes += [double]$Matches[2]
        $cgTimes += [double]$Matches[3]
    } else {
        throw "Missing TIMINGS output: $tOut"
    }
}
$objBytes = (Get-Item $benchObj).Length

$swLink = [System.Diagnostics.Stopwatch]::StartNew()
cmd /c "call `"$vcvars`" >nul && cl.exe /nologo /O2 /W3 `"$rtC`" `"$benchObj`" /Fe:`"$benchExe`" >nul"
$swLink.Stop()

$natTimes = @()
$natOut = ""
for ($r = 0; $r -lt 5; $r++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $natOut = (& $benchExe | Out-String).Trim()
    $sw.Stop()
    $natTimes += $sw.Elapsed.TotalMilliseconds
}

$vmTimes = @()
$vmOut = ""
for ($r = 0; $r -lt 5; $r++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $vmOut = (& $vssExe run $benchVmVss | Out-String).Trim()
    $sw.Stop()
    $vmTimes += $sw.Elapsed.TotalMilliseconds
}

if ([double]$natOut -ne [double]$vmOut) {
    throw "Benchmark output mismatch: VM=$vmOut Native=$natOut"
}

$feS = Get-Stats $feTimes
$mirS = Get-Stats $mirTimes
$cgS = Get-Stats $cgTimes
$natS = Get-Stats $natTimes
$vmS = Get-Stats $vmTimes
$steadyNative = [Math]::Max(0.0, $natS.median - $startupStats.median)

Write-Host ("  Workload output:       {0} (VM == Native)" -f $natOut)
Write-Host ("  Object size:           {0} bytes" -f $objBytes)
Write-Host ("  Frontend+TypeCheck:    median={0:N3} ms (min={1:N3}, max={2:N3})" -f $feS.median, $feS.min, $feS.max)
Write-Host ("  MIR+Safety (M5-M8):    median={0:N3} ms (min={1:N3}, max={2:N3})" -f $mirS.median, $mirS.min, $mirS.max)
Write-Host ("  Cranelift+ObjEmit:     median={0:N3} ms (min={1:N3}, max={2:N3})" -f $cgS.median, $cgS.min, $cgS.max)
Write-Host ("  MSVC Link (w/ vcvars): {0:N2} ms" -f $swLink.Elapsed.TotalMilliseconds)
Write-Host ("  Native startup (noop): median={0:N2} ms (min={1:N2}, max={2:N2})" -f $startupStats.median, $startupStats.min, $startupStats.max)
Write-Host ("  Native total (500k):   median={0:N2} ms (min={1:N2}, max={2:N2})" -f $natS.median, $natS.min, $natS.max)
Write-Host ("  Native steady-state:   ~{0:N2} ms (total - startup)" -f $steadyNative)
Write-Host ("  VM total (500k):       median={0:N2} ms (min={1:N2}, max={2:N2})" -f $vmS.median, $vmS.min, $vmS.max)

Remove-Item -Recurse -Force $tmpDir
Write-Host "`nALL M9.1 ORACLE DIFFERENTIAL TESTS AND SPLIT BENCHMARKS PASSED."
