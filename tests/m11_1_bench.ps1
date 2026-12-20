# M11.1 Repeated Concurrency Benchmark (5 runs, median/min/max/stdev, opt_level=none)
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

$benchSrc = @"
profile systems
task cpu_work(iters: i64) -> i64
    make s: i64 = 0
    make i: i64 = 0
    during i below iters
        s = (s + i) % 100003
        i = i + 1
    finish
    send s
finish
task noop_worker(x: i64) -> i64
    send x
finish
task mutex_worker(sm: SyncShared[Mutex[i64]]) -> i64
    make m: view Mutex[i64] = sync_shared_inner(view sm)
    make i: i64 = 0
    during i below 5000
        make v: i64 = mutex_add(m, 1)
        i = i + 1
    finish
    send 1
finish
task chan_prod(sc: SyncShared[Channel[i64]]) -> i64
    make ch: view Channel[i64] = sync_shared_inner(view sc)
    make i: i64 = 0
    during i below 5000
        make ok: bool = channel_send(ch, i)
        i = i + 1
    finish
    send 1
finish
task bench_spawn_join(n: i64) -> i64
    make i: i64 = 0
    make acc: i64 = 0
    during i below n
        make h: JoinHandle[i64] = thread_spawn(noop_worker, i)
        acc = acc + thread_join(h)
        i = i + 1
    finish
    send acc
finish
task bench_mutex_4t() -> i64
    make sm: SyncShared[Mutex[i64]] = sync_shared_new(mutex_new(0))
    make h1: JoinHandle[i64] = thread_spawn(mutex_worker, sync_shared_clone(view sm))
    make h2: JoinHandle[i64] = thread_spawn(mutex_worker, sync_shared_clone(view sm))
    make h3: JoinHandle[i64] = thread_spawn(mutex_worker, sync_shared_clone(view sm))
    make h4: JoinHandle[i64] = thread_spawn(mutex_worker, sync_shared_clone(view sm))
    make r1: i64 = thread_join(h1)
    make r2: i64 = thread_join(h2)
    make r3: i64 = thread_join(h3)
    make r4: i64 = thread_join(h4)
    send mutex_get(sync_shared_inner(view sm))
finish
task bench_chan_5k() -> i64
    make sc: SyncShared[Channel[i64]] = sync_shared_new(channel_new_i64(64))
    make hp: JoinHandle[i64] = thread_spawn(chan_prod, sync_shared_clone(view sc))
    make ch: view Channel[i64] = sync_shared_inner(view sc)
    make i: i64 = 0
    make sum: i64 = 0
    during i below 5000
        sum = sum + channel_recv(ch)
        i = i + 1
    finish
    make pr: i64 = thread_join(hp)
    send sum
finish
task bench_arc_clone(n: i64) -> i64
    make s: SyncShared[i64] = sync_shared_new(42)
    make i: i64 = 0
    make acc: i64 = 0
    during i below n
        make c: SyncShared[i64] = sync_shared_clone(view s)
        acc = acc + sync_shared_get(view c)
        i = i + 1
    finish
    send acc
finish
task bench_seq_4x(iters: i64) -> i64
    send cpu_work(iters) + cpu_work(iters) + cpu_work(iters) + cpu_work(iters)
finish
task bench_par_4t(iters: i64) -> i64
    make h1: JoinHandle[i64] = thread_spawn(cpu_work, iters)
    make h2: JoinHandle[i64] = thread_spawn(cpu_work, iters)
    make h3: JoinHandle[i64] = thread_spawn(cpu_work, iters)
    make h4: JoinHandle[i64] = thread_spawn(cpu_work, iters)
    send thread_join(h1) + thread_join(h2) + thread_join(h3) + thread_join(h4)
finish
"@

$driverC = @"
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <windows.h>
#define main __vss_rt_unused_main
#include "vss_native_rt.c"
#undef main
extern int64_t bench_spawn_join(int64_t n);
extern int64_t bench_mutex_4t(void);
extern int64_t bench_chan_5k(void);
extern int64_t bench_arc_clone(int64_t n);
extern int64_t bench_seq_4x(int64_t iters);
extern int64_t bench_par_4t(int64_t iters);
static double now_ms(void) {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
int main(void) {
    for (int r = 0; r < 5; r++) {
        double t0 = now_ms(); int64_t sj = bench_spawn_join(200); double t1 = now_ms();
        double t2 = now_ms(); int64_t mx = bench_mutex_4t(); double t3 = now_ms();
        double t4 = now_ms(); int64_t ch = bench_chan_5k(); double t5 = now_ms();
        double t6 = now_ms(); int64_t ac = bench_arc_clone(50000); double t7 = now_ms();
        double t8 = now_ms(); int64_t sq = bench_seq_4x(2000000); double t9 = now_ms();
        double t10 = now_ms(); int64_t pr = bench_par_4t(2000000); double t11 = now_ms();
        assert(sj == 19900 && mx == 20000 && ch == 12497500 && ac == 2100000 && sq == pr);
        printf("RUN %d %.3f %.3f %.3f %.3f %.3f %.3f\n", r, t1-t0, t3-t2, t5-t4, t7-t6, t9-t8, t11-t10);
    }
    return 0;
}
"@

Set-Content -Path "$root\m11_1_bench_mod.vss" -Value $benchSrc -Encoding ASCII
Set-Content -Path "$root\m11_1_bench_drv.c" -Value $driverC -Encoding ASCII
& "$root\vss\vss.exe" compile-native "$root\m11_1_bench_mod.vss" -o "$root\m11_1_bench_mod.obj" --force | Out-Null
. "$PSScriptRoot\find_vcvars.ps1"
$vcvars = Get-VssVcVars64
$vcPrefix = if ($vcvars) { "call `"$vcvars`" >nul && " } else { "" }
$linkCmd = "${vcPrefix}cl.exe /nologo /O2 /Itests /Fe:`"$root\m11_1_bench_drv.exe`" `"$root\m11_1_bench_drv.c`" `"$root\m11_1_bench_mod.obj`" >nul"
cmd /c $linkCmd
if ($LASTEXITCODE -ne 0) { throw "cl.exe failed" }

$lines = & "$root\m11_1_bench_drv.exe"
$sj=@(); $mx=@(); $ch=@(); $ac=@(); $sq=@(); $pr=@()
foreach ($ln in $lines) {
    $parts = $ln -split '\s+'
    $sj += [double]$parts[1]; $mx += [double]$parts[2]; $ch += [double]$parts[3]
    $ac += [double]$parts[4]; $sq += [double]$parts[5]; $pr += [double]$parts[6]
}

Write-Host "=== M11.1 Repeated Concurrency Benchmark (5 runs, opt_level=none) ==="
foreach ($row in @(
    @("spawn_join(200)", $sj),
    @("mutex_4t(20k)", $mx),
    @("channel_5k(5k)", $ch),
    @("arc_clone(50k)", $ac),
    @("seq_4x(8M)", $sq),
    @("par_4t(8M)", $pr)
)) {
    $st = Get-Stats $row[1]
    Write-Host ("  {0,-18} median={1:N2} ms (min={2:N2}, max={3:N2}, stdev={4:N2})" -f $row[0], $st.Median, $st.Min, $st.Max, $st.Stdev)
}

Remove-Item -Force -ErrorAction SilentlyContinue "$root\m11_1_bench_*"
