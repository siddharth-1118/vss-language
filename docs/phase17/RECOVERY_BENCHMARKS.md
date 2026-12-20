# VSS Recovery Benchmarks & Stress Test Results

**Host:** Windows x64 (`cl.exe` 19.52.37032, Release), real SQLite (`sqlite3.dll` from Mosquitto)  
**Test Script:** [`tests/durable/stress_1m.ps1`](file:///e:/projects/vss-language/tests/durable/stress_1m.ps1)

## 1,000,000-Record / 100-Interruption Stress Test (Measured)

| Metric | Measured Value |
|---|---|
| **Workload** | `1,000,000` items (`id * id`), batch size `5,000` |
| **Random Seed** | `20261220` |
| **Forced Process Interruptions** | `100` (`TerminateProcess` via `Process.Kill()`) |
| **Total Committed Records** | `1,000,000` |
| **Distinct Committed Records** | `1,000,000` |
| **Missing Records** | `0` |
| **Duplicate Committed Results** | `0` |
| **Incorrect Values** | `0` |
| **Uninterrupted Durable Wall Time** | `6.30 s` (`158,643 rec/s`) |
| **100-Crash Stress Total Wall Time** | `14.49 s` |
| **Final Resume Latency** | `213.87 ms` |
| **Estimated Recomputed Uncommitted Items** | `253,606` |
| **Clean DB Size / Stress DB Size** | `89.11 MB` / `89.11 MB` |
