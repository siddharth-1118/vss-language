# Reproducing the 1,000,000-Record / 100-Interruption Benchmark

## Prerequisites (Windows x64)
1. Build both the production binary (`vss/vss.exe`) and the fault-injection test binary (`vss/vss_durable_test.exe` with `ENABLE_DURABLE_TEST_HOOKS=1`), or use the prebuilt binaries in `vss/`.
2. Have `sqlite3.exe` available on `PATH` (for independent post-run SQL verification).

## One-Command Reproduction
```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/stress_1m.ps1
```

Optional parameters:
```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/stress_1m.ps1 -Total 1000000 -BatchSize 5000 -Interruptions 100 -Seed 20261220
```

## Acceptance Test Suite (20 Scenarios)
```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/run_acceptance.ps1
```
