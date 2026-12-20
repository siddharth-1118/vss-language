$ErrorActionPreference = "Stop"

$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$vssExe = "$root\vss\vss.exe"
$rtC = "$root\tests\vss_native_rt.c"
$tmpDir = "$root\tests\.m9_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

. "$PSScriptRoot\find_vcvars.ps1"
$vcvars = Get-VssVcVars64

# Systems source (with required E0205 type annotations on tasks) is compiled natively via
# `vss compile-native`. For reference VM execution (`vss run`), Standard `semantic.c`
# does not support `i64`/`f64`/`Bool` annotations, so the harness strips those annotations
# for the reference VM copy when needed and keeps top-level inferred programs identical.
$cases = @(
    @{
        name = "int_const_and_arith"
        expect_fail = $false
        src = @"
profile systems
task calc(a: i64, b: i64) -> i64
    make s = a + b
    make d = s - 3
    make m = d * 4
    make r = m % 7
    send r + m
finish
say calc(10, 5)
"@
    },
    @{
        name = "bool_and_cmp"
        expect_fail = $false
        src = @"
profile systems
task check_vals(a: i64, b: i64) -> Bool
    make c1 = a below b
    make c2 = a not_same_as b
    make c3 = c1 and c2
    send c3
finish
say check_vals(3, 8)
say check_vals(9, 8)
"@
    },
    @{
        name = "float_arith"
        expect_fail = $false
        src = @"
profile systems
task fp_ops(x: f64) -> f64
    make half = x / 2.0
    send half + 1.25
finish
make r = fp_ops(7.0)
say r
"@
    },
    @{
        name = "branches_and_loops"
        expect_fail = $false
        src = @"
profile systems
task sum_even(n: i64) -> i64
    make i = 1
    make acc = 0
    during i at_most n
        when (i % 2) same_as 0
            acc = acc + i
        finish
        i = i + 1
    finish
    send acc
finish
say sum_even(20)
"@
    },
    @{
        name = "multi_fn_and_recursion"
        expect_fail = $false
        src = @"
profile systems
task helper(x: i64) -> i64
    send x * 2 + 1
finish
task fib(n: i64) -> i64
    when n at_most 1
        send n
    finish
    send fib(n - 1) + fib(n - 2)
finish
say helper(fib(10))
"@
    },
    @{
        name = "div_by_zero_semantics"
        expect_fail = $true
        src = @"
profile systems
task bad_div(a: i64, b: i64) -> i64
    send a / b
finish
say bad_div(10, 0)
"@
    }
)

Write-Host "=== M9 Differential Testing (VM Reference vs Cranelift Native) ==="
$passed = 0
foreach ($c in $cases) {
    $vssFile = "$tmpDir\$($c.name).vss"
    $vmFile = "$tmpDir\$($c.name).vm.vss"
    $objFile = "$tmpDir\$($c.name).obj"
    $exeFile = "$tmpDir\$($c.name).exe"
    Set-Content -Path $vssFile -Value $c.src -Encoding ASCII
    $vmSrc = (($c.src -replace '(?m)^profile systems\r?\n', '') -replace ':\s*(i64|f64|Bool)\b', '') -replace '\s*->\s*(i64|f64|Bool)\b', ''
    Set-Content -Path $vmFile -Value $vmSrc -Encoding ASCII

    # 1. Reference VM execution
    $vmOut = ""
    $vmExit = 0
    $pVm = Start-Process -FilePath $vssExe -ArgumentList @("run", $vmFile) -NoNewWindow -Wait -PassThru -RedirectStandardOutput "$tmpDir\$($c.name).vm.out" -RedirectStandardError "$tmpDir\$($c.name).vm.err"
    $vmExit = $pVm.ExitCode
    $vmOut = (Get-Content "$tmpDir\$($c.name).vm.out" -Raw)
    if ($vmOut) { $vmOut = $vmOut.Trim() } else { $vmOut = "" }

    # 2. Native Cranelift compile + MSVC link + execute
    & $vssExe compile-native $vssFile -o $objFile --force | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "compile-native failed for $($c.name)"
    }
    $linkCmd = "call `"$vcvars`" >nul && cl.exe /nologo /O2 /W3 `"$rtC`" `"$objFile`" /Fe:`"$exeFile`" >nul"
    cmd /c $linkCmd
    if ($LASTEXITCODE -ne 0) {
        throw "MSVC link failed for $($c.name)"
    }

    $pNat = Start-Process -FilePath $exeFile -NoNewWindow -Wait -PassThru -RedirectStandardOutput "$tmpDir\$($c.name).nat.out" -RedirectStandardError "$tmpDir\$($c.name).nat.err"
    $natExit = $pNat.ExitCode
    $natOut = (Get-Content "$tmpDir\$($c.name).nat.out" -Raw)
    if ($natOut) { $natOut = $natOut.Trim() } else { $natOut = "" }

    if ($c.expect_fail) {
        if ($vmExit -eq 0 -or $natExit -eq 0) {
            throw "Differential FAIL ($($c.name)): expected non-zero exit for div-by-zero, got vmExit=$vmExit natExit=$natExit"
        }
        Write-Host ("  [PASS] {0,-24} vmExit={1} natExit={2} (both trap on div-by-zero)" -f $c.name, $vmExit, $natExit)
    } else {
        if ($vmExit -ne 0 -or $natExit -ne 0) {
            throw "Differential FAIL ($($c.name)): vmExit=$vmExit natExit=$natExit"
        }
        if ($vmOut -ne $natOut) {
            throw "Differential MISMATCH ($($c.name)):`n  VM:     '$vmOut'`n  Native: '$natOut'"
        }
        Write-Host ("  [PASS] {0,-24} exit=0 output=[{1}]" -f $c.name, ($natOut -replace "`r?`n", ", "))
    }
    $passed++
}

# === Benchmark Baseline ===
Write-Host "`n=== M9 Baseline Benchmark (Loop + Branches + Calls) ==="
$benchVss = "$tmpDir\bench_workload.vss"
$benchVmVss = "$tmpDir\bench_workload.vm.vss"
$benchObj = "$tmpDir\bench_workload.obj"
$benchExe = "$tmpDir\bench_workload.exe"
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
    make i = 1
    make acc = 0
    during i at_most iters
        acc = acc + step_val(i)
        i = i + 1
    finish
    send acc
finish
say run_bench(200000)
"@
Set-Content -Path $benchVss -Value $benchSrc -Encoding ASCII
$benchVmSrc = (($benchSrc -replace '(?m)^profile systems\r?\n', '') -replace ':\s*(i64|f64|Bool)\b', '') -replace '\s*->\s*(i64|f64|Bool)\b', ''
Set-Content -Path $benchVmVss -Value $benchVmSrc -Encoding ASCII

$swCompile = [System.Diagnostics.Stopwatch]::StartNew()
& $vssExe compile-native $benchVss -o $benchObj --force | Out-Null
$swCompile.Stop()
$objBytes = (Get-Item $benchObj).Length

$linkBench = "call `"$vcvars`" >nul && cl.exe /nologo /O2 /W3 `"$rtC`" `"$benchObj`" /Fe:`"$benchExe`" >nul"
cmd /c $linkBench

$swNative = [System.Diagnostics.Stopwatch]::StartNew()
$natBenchOut = (& $benchExe | Out-String).Trim()
$swNative.Stop()

$swVm = [System.Diagnostics.Stopwatch]::StartNew()
$vmBenchOut = (& $vssExe run $benchVmVss | Out-String).Trim()
$swVm.Stop()

if ([double]$natBenchOut -ne [double]$vmBenchOut) {
    throw "Benchmark differential mismatch: VM=$vmBenchOut Native=$natBenchOut"
}

Write-Host ("  Workload output:    {0} (VM == Native)" -f $natBenchOut)
Write-Host ("  Compile time:       {0:N2} ms" -f $swCompile.Elapsed.TotalMilliseconds)
Write-Host ("  Object file size:   {0} bytes" -f $objBytes)
Write-Host ("  Native exec time:   {0:N2} ms" -f $swNative.Elapsed.TotalMilliseconds)
Write-Host ("  VM exec time:       {0:N2} ms" -f $swVm.Elapsed.TotalMilliseconds)

Remove-Item -Recurse -Force $tmpDir
Write-Host "`nALL $passed M9 DIFFERENTIAL TESTS AND BENCHMARK BASELINE PASSED."
