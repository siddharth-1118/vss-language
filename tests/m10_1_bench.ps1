# M10.1 Corrected Benchmark Harness (Windows x64)
# Separates compilation phases, process startup, and steady-state execution.
$ErrorActionPreference = "Stop"
$root = "e:\projects\vss-language"
Set-Location $root

function Get-Stats($arr) {
    $sorted = $arr | Sort-Object
    $n = $sorted.Count
    $med = if ($n % 2 -eq 1) { $sorted[[int]($n / 2)] } else { ($sorted[$n/2 - 1] + $sorted[$n/2]) / 2.0 }
    $mean = ($sorted | Measure-Object -Average).Average
    $sq = 0.0
    foreach ($x in $sorted) { $sq += ($x - $mean) * ($x - $mean) }
    $stdev = if ($n -gt 1) { [Math]::Sqrt($sq / ($n - 1)) } else { 0.0 }
    [PSCustomObject]@{ Median = $med; Min = $sorted[0]; Max = $sorted[-1]; Stdev = $stdev }
}

$sysSrc = @"
profile systems
shape Acc
    field sum: i64
    field cnt: i64
finish
task work(n: i64) -> i64
    make a: Acc = Acc { sum: 0, cnt: 0 }
    make i: i64 = 0
    during i below n
        a.sum = (a.sum + i) % 100003
        a.cnt = a.cnt + 1
        i = i + 1
    finish
    send a.sum + a.cnt
finish
make r: i64 = work(500000)
say r
"@

$vmSrc = @"
task work(n)
    make s = 0
    make c = 0
    make i = 0
    during i below n
        s = (s + i) % 100003
        c = c + 1
        i = i + 1
    finish
    send s + c
finish
make r = work(500000)
say r
"@

$noopSrc = @"
profile systems
make x: i64 = 0
"@

Set-Content -Path "$root\m10_1_bench_sys.vss" -Value $sysSrc -Encoding ASCII
Set-Content -Path "$root\m10_1_bench_vm.vss" -Value $vmSrc -Encoding ASCII
Set-Content -Path "$root\m10_1_bench_noop.vss" -Value $noopSrc -Encoding ASCII

# Compile native bench & noop
$tComp = Measure-Command {
    & "$root\vss\vss.exe" compile-native "$root\m10_1_bench_sys.vss" -o "$root\m10_1_bench_sys.obj" --force | Out-Null
    & "$root\vss\vss.exe" compile-native "$root\m10_1_bench_noop.vss" -o "$root\m10_1_bench_noop.obj" --force | Out-Null
}
if ($LASTEXITCODE -ne 0) { throw "compile-native failed" }

. "$PSScriptRoot\find_vcvars.ps1"
$vcvars = Get-VssVcVars64
$vcPrefix = if ($vcvars) { "call `"$vcvars`" >nul && " } else { "" }
$linkCmd = "${vcPrefix}cl.exe /nologo /O2 /Fe:`"$root\m10_1_bench_sys.exe`" `"$root\tests\vss_native_rt.c`" `"$root\m10_1_bench_sys.obj`" >nul && cl.exe /nologo /O2 /Fe:`"$root\m10_1_bench_noop.exe`" `"$root\tests\vss_native_rt.c`" `"$root\m10_1_bench_noop.obj`" >nul"
$tLink = Measure-Command { cmd /c $linkCmd }
if ($LASTEXITCODE -ne 0) { throw "cl.exe link failed" }

$runs = 7
$noopTimes = @()
$natTimes = @()
$vmTimes = @()
$natOut = ""
$vmOut = ""

for ($r = 0; $r -lt $runs; $r++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & "$root\m10_1_bench_noop.exe" | Out-Null
    $sw.Stop()
    $noopTimes += $sw.Elapsed.TotalMilliseconds

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $natOut = (& "$root\m10_1_bench_sys.exe" | Out-String).Trim()
    $sw.Stop()
    $natTimes += $sw.Elapsed.TotalMilliseconds

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $vmOut = (& "$root\vss\vss.exe" "$root\m10_1_bench_vm.vss" | Out-String).Trim()
    $sw.Stop()
    $vmTimes += $sw.Elapsed.TotalMilliseconds
}

if ($natOut -ne $vmOut) {
    throw "Output mismatch! Native='$natOut' vs VM='$vmOut'"
}

$sNoop = Get-Stats $noopTimes
$sNat = Get-Stats $natTimes
$sVm = Get-Stats $vmTimes
$steadyNat = [Math]::Max(0.0, $sNat.Median - $sNoop.Median)

Write-Host "=== M10.1 Corrected Benchmark ($runs runs, opt_level=none) ==="
Write-Host ("  Output equality:      {0} (Native == VM)" -f $natOut)
Write-Host ("  Compile (2 modules):  {0:N2} ms" -f $tComp.TotalMilliseconds)
Write-Host ("  MSVC Link (w/vcvars): {0:N2} ms" -f $tLink.TotalMilliseconds)
Write-Host ("  Native startup noop:  median={0:N2} ms (min={1:N2}, max={2:N2}, stdev={3:N2})" -f $sNoop.Median, $sNoop.Min, $sNoop.Max, $sNoop.Stdev)
Write-Host ("  Native total (500k):  median={0:N2} ms (min={1:N2}, max={2:N2}, stdev={3:N2})" -f $sNat.Median, $sNat.Min, $sNat.Max, $sNat.Stdev)
Write-Host ("  Native steady-state:  {0:N2} ms (total - startup)" -f $steadyNat)
Write-Host ("  VM total (500k):      median={0:N2} ms (min={1:N2}, max={2:N2}, stdev={3:N2})" -f $sVm.Median, $sVm.Min, $sVm.Max, $sVm.Stdev)

Remove-Item -Force -ErrorAction SilentlyContinue "$root\m10_1_bench_*"
