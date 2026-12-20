$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$vssProd = Join-Path $root "vss\vss.exe"
$vssTest = Join-Path $root "vss\vss_durable_test.exe"
$sqliteCli = (Get-Command sqlite3.exe -ErrorAction SilentlyContinue).Source
if (-not $sqliteCli) {
    $cand = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\sqlite3.exe"
    if (Test-Path $cand) { $sqliteCli = $cand }
}
if (-not $sqliteCli) { throw "sqlite3.exe not found for independent DB verification" }

$tmpBase = Join-Path ([System.IO.Path]::GetTempPath()) ("vss_dur_acc_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpBase | Out-Null

function Invoke-Sql($dbPath, $sql) {
    $out = & $sqliteCli $dbPath $sql 2>&1
    if ($LASTEXITCODE -ne 0) { throw "sqlite3.exe failed: $out" }
    return ($out | Out-String).Trim()
}

function Start-And-Kill-At($exe, $argsList, $stateDir, $pauseAt, $failCommitAt = $null) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($argsList -join " ")
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.EnvironmentVariables["VSS_STATE_DIR"] = $stateDir
    if ($env:VSS_SQLITE_LIB) { $psi.EnvironmentVariables["VSS_SQLITE_LIB"] = $env:VSS_SQLITE_LIB }
    if ($null -ne $pauseAt) { $psi.EnvironmentVariables["VSS_DURABLE_PAUSE_AT_ITEM"] = "$pauseAt" }
    if ($null -ne $failCommitAt) { $psi.EnvironmentVariables["VSS_DURABLE_FAIL_COMMIT_AT"] = "$failCommitAt" }

    $p = [System.Diagnostics.Process]::Start($psi)
    $runId = $null
    while (-not $p.StandardOutput.EndOfStream) {
        $line = $p.StandardOutput.ReadLine()
        if ($line -match '^Run ID:\s*(\S+)') { $runId = $Matches[1] }
        if ($null -ne $pauseAt -and $line -match "DURABLE_TEST_BREAKPOINT_AT_$pauseAt") {
            $p.Kill()
            $p.WaitForExit()
            return $runId
        }
    }
    $p.WaitForExit()
    return $runId
}

function Invoke-VssExpectFail($exe, $argArray) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $out = (& $exe @argArray 2>&1 | Out-String)
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prev
    return @{ code = $rc; output = $out }
}

$passed = 0
function Pass($name) {
    $script:passed++
    Write-Host "  [PASS] $name"
}

try {
    # TEST 1: Clean 10,000-item run
    $s1 = Join-Path $tmpBase "t1"
    $env:VSS_STATE_DIR = $s1
    $res1 = (& $vssProd run --json (Join-Path $root "examples\durable\squares.vss") | ConvertFrom-Json)
    if ($res1.committed_items -ne 10000 -or $res1.total_items -ne 10000) { throw "TEST 1 count mismatch" }
    $db1 = Join-Path $s1 "durable.sqlite"
    $bad1 = Invoke-Sql $db1 "SELECT COUNT(*) FROM results WHERE CAST(serialized_result AS INTEGER) != item_id * item_id;"
    if ($bad1 -ne "0") { throw "TEST 1 value mismatch: $bad1" }
    Pass "TEST 1: Clean 10,000-item run"

    # TEST 2: Kill after staging item 7,350 (batch 100) -> 7,300 survive, resume starts at 7,301
    $s2 = Join-Path $tmpBase "t2"
    $env:VSS_STATE_DIR = $s2
    $rid2 = Start-And-Kill-At $vssTest @("run", "`"$(Join-Path $root 'examples\durable\squares.vss')`"") $s2 7350
    $db2 = Join-Path $s2 "durable.sqlite"
    $cnt2 = Invoke-Sql $db2 "SELECT COUNT(*), MIN(item_id), MAX(item_id) FROM results WHERE run_id='$rid2';"
    if ($cnt2 -ne "7300|1|7300") { throw "TEST 2 post-kill expected 7300|1|7300, got $cnt2" }
    $insp2 = (& $vssProd inspect $rid2 --json | ConvertFrom-Json)
    if ($insp2.next_item -ne 7301) { throw "TEST 2 expected next_item 7301, got $($insp2.next_item)" }
    $res2 = (& $vssProd resume $rid2 --json | ConvertFrom-Json)
    if ($res2.committed_items -ne 10000) { throw "TEST 2 resume failed" }
    $bad2 = Invoke-Sql $db2 "SELECT COUNT(*) FROM results WHERE run_id='$rid2' AND CAST(serialized_result AS INTEGER) != item_id * item_id;"
    $tot2 = Invoke-Sql $db2 "SELECT COUNT(*) FROM results WHERE run_id='$rid2';"
    if ($bad2 -ne "0" -or $tot2 -ne "10000") { throw "TEST 2 final verification failed: tot=$tot2 bad=$bad2" }
    Pass "TEST 2: Kill at 7,350 -> 7,300 committed -> resume 7,301 -> 10,000"

    # TEST 3: Terminate before first checkpoint (at item 50)
    $s3 = Join-Path $tmpBase "t3"
    $env:VSS_STATE_DIR = $s3
    $rid3 = Start-And-Kill-At $vssTest @("run", "`"$(Join-Path $root 'examples\durable\squares.vss')`"") $s3 50
    $db3 = Join-Path $s3 "durable.sqlite"
    if ((Invoke-Sql $db3 "SELECT COUNT(*) FROM results WHERE run_id='$rid3';") -ne "0") { throw "TEST 3 partial rows survived" }
    $res3 = (& $vssProd resume $rid3 --json | ConvertFrom-Json)
    if ($res3.committed_items -ne 10000) { throw "TEST 3 resume failed" }
    Pass "TEST 3: Terminate before first checkpoint -> 0 partial -> resume to 10,000"

    # TEST 4: Terminate after first commit (at item 105)
    $s4 = Join-Path $tmpBase "t4"
    $env:VSS_STATE_DIR = $s4
    $rid4 = Start-And-Kill-At $vssTest @("run", "`"$(Join-Path $root 'examples\durable\squares.vss')`"") $s4 105
    $db4 = Join-Path $s4 "durable.sqlite"
    if ((Invoke-Sql $db4 "SELECT COUNT(*) FROM results WHERE run_id='$rid4';") -ne "100") { throw "TEST 4 expected 100" }
    (& $vssProd resume $rid4 --json | Out-Null)
    if ((Invoke-Sql $db4 "SELECT COUNT(*) FROM results WHERE run_id='$rid4';") -ne "10000") { throw "TEST 4 resume failed" }
    Pass "TEST 4: Terminate right after commit -> resume from 101"

    # TEST 5: Terminate during uncommitted batch (199)
    $s5 = Join-Path $tmpBase "t5"
    $env:VSS_STATE_DIR = $s5
    $rid5 = Start-And-Kill-At $vssTest @("run", "`"$(Join-Path $root 'examples\durable\squares.vss')`"") $s5 199
    $db5 = Join-Path $s5 "durable.sqlite"
    if ((Invoke-Sql $db5 "SELECT COUNT(*) FROM results WHERE run_id='$rid5';") -ne "100") { throw "TEST 5 expected 100" }
    Pass "TEST 5: Terminate during uncommitted batch -> no partial batch"

    # TEST 6 & 7: Resume completed job twice -> no duplicate work
    $env:VSS_STATE_DIR = $s1
    $r6a = (& $vssProd resume $res1.run_id --json | ConvertFrom-Json)
    $r6b = (& $vssProd resume $res1.run_id --json | ConvertFrom-Json)
    if (-not $r6a.already_completed -or -not $r6b.already_completed) { throw "TEST 6/7 already_completed not set" }
    if ((Invoke-Sql $db1 "SELECT COUNT(*) FROM results WHERE run_id='$($res1.run_id)';") -ne "10000") { throw "TEST 7 duplicate rows" }
    Pass "TEST 6 & 7: Completed job & double-resume idempotent"

    # TEST 8: Boundary sizes (0, 1, 99, 100, 101, 10037)
    $s8 = Join-Path $tmpBase "t8"
    $env:VSS_STATE_DIR = $s8
    foreach ($sz in @(0, 1, 99, 100, 101, 10037)) {
        $f8 = Join-Path $tmpBase "b_$sz.vss"
        $endIdx = $sz
        Set-Content $f8 "durable task bjob needs ids`n    repeat each id in ids`n        emit id, id * 2`n        checkpoint every 100 items`n    finish`nfinish`nbjob(range(1, $endIdx))" -Encoding ASCII
        $r8 = (& $vssProd run --json $f8 | ConvertFrom-Json)
        if ($r8.committed_items -ne $sz) { throw "TEST 8 boundary $sz failed: got $($r8.committed_items)" }
    }
    Pass "TEST 8: Boundary sizes 0, 1, 99, 100, 101, 10037"

    # TEST 9: Change source code after interruption -> safe rejection
    $s9 = Join-Path $tmpBase "t9"
    $f9 = Join-Path $tmpBase "mod_src.vss"
    Set-Content $f9 "durable task j9 needs ids`n    repeat each id in ids`n        emit id, id * id`n        checkpoint every 50 items`n    finish`nfinish`nj9(range(1, 500))" -Encoding ASCII
    $rid9 = Start-And-Kill-At $vssTest @("run", "`"$f9`"") $s9 75
    Set-Content $f9 "durable task j9 needs ids`n    repeat each id in ids`n        emit id, id * id + 1`n        checkpoint every 50 items`n    finish`nfinish`nj9(range(1, 500))" -Encoding ASCII
    $env:VSS_STATE_DIR = $s9
    $r9 = Invoke-VssExpectFail $vssProd @("resume", $rid9)
    if ($r9.code -eq 0) { throw "TEST 9 should have rejected changed source" }
    Pass "TEST 9: Changed source code rejected on resume"

    # TEST 10: Change imported dependency -> safe rejection
    $s10 = Join-Path $tmpBase "t10"
    $depDir = Join-Path $tmpBase "dep_proj"
    New-Item -ItemType Directory -Force -Path $depDir | Out-Null
    Set-Content (Join-Path $depDir "helper_dep.vss") "task h needs x`n    send x`nfinish" -Encoding ASCII
    $f10 = Join-Path $depDir "job10.vss"
    Set-Content $f10 "grab helper_dep`ndurable task j10 needs ids`n    repeat each id in ids`n        emit id, id * 2`n        checkpoint every 50 items`n    finish`nfinish`nj10(range(1, 300))" -Encoding ASCII
    Push-Location $depDir
    $rid10 = Start-And-Kill-At $vssTest @("run", "`"$f10`"") $s10 75
    Set-Content (Join-Path $depDir "helper_dep.vss") "task h needs x`n    send x + 1`nfinish" -Encoding ASCII
    $env:VSS_STATE_DIR = $s10
    $r10 = Invoke-VssExpectFail $vssProd @("resume", $rid10)
    Pop-Location
    if ($r10.code -eq 0) { throw "TEST 10 should have rejected changed dependency" }
    Pass "TEST 10: Changed dependency rejected on resume"

    # TEST 11: Change input range -> safe rejection
    $s11 = Join-Path $tmpBase "t11"
    $f11 = Join-Path $tmpBase "in_chg.vss"
    Set-Content $f11 "durable task j11 needs ids`n    repeat each id in ids`n        emit id, id`n        checkpoint every 50 items`n    finish`nfinish`nj11(range(1, 300))" -Encoding ASCII
    $rid11 = Start-And-Kill-At $vssTest @("run", "`"$f11`"") $s11 75
    Set-Content $f11 "durable task j11 needs ids`n    repeat each id in ids`n        emit id, id`n        checkpoint every 50 items`n    finish`nfinish`nj11(range(1, 400))" -Encoding ASCII
    $env:VSS_STATE_DIR = $s11
    $r11 = Invoke-VssExpectFail $vssProd @("resume", $rid11)
    if ($r11.code -eq 0) { throw "TEST 11 should have rejected changed input" }
    Pass "TEST 11: Changed input identity rejected on resume"

    # TEST 12: Two simultaneous resumes -> only one owns the run
    $s12 = Join-Path $tmpBase "t12"
    $f12 = Join-Path $tmpBase "conc.vss"
    Set-Content $f12 "durable task j12 needs ids`n    repeat each id in ids`n        emit id, id`n        checkpoint every 100 items`n    finish`nfinish`nj12(range(1, 500))" -Encoding ASCII
    $rid12 = Start-And-Kill-At $vssTest @("run", "`"$f12`"") $s12 150
    $psi12 = New-Object System.Diagnostics.ProcessStartInfo
    $psi12.FileName = $vssTest
    $psi12.Arguments = "resume $rid12"
    $psi12.UseShellExecute = $false
    $psi12.RedirectStandardOutput = $true
    $psi12.CreateNoWindow = $true
    $psi12.EnvironmentVariables["VSS_STATE_DIR"] = $s12
    if ($env:VSS_SQLITE_LIB) { $psi12.EnvironmentVariables["VSS_SQLITE_LIB"] = $env:VSS_SQLITE_LIB }
    $psi12.EnvironmentVariables["VSS_DURABLE_PAUSE_AT_ITEM"] = "250"
    $p12 = [System.Diagnostics.Process]::Start($psi12)
    while (-not $p12.StandardOutput.EndOfStream) {
        if ($p12.StandardOutput.ReadLine() -match "DURABLE_TEST_BREAKPOINT_AT_250") { break }
    }
    $env:VSS_STATE_DIR = $s12
    $r12b = Invoke-VssExpectFail $vssProd @("resume", $rid12)
    $p12.Kill(); $p12.WaitForExit()
    if ($r12b.code -eq 0) { throw "TEST 12 second simultaneous resume should have been rejected" }
    Pass "TEST 12: Simultaneous second resume rejected via OS lock"

    # TEST 13: Real SQLite unavailable -> clear failure, no mock fallback
    $savedSq = $env:VSS_SQLITE_LIB
    $env:VSS_SQLITE_LIB = "nonexistent_sqlite3_17.dll"
    $env:VSS_STATE_DIR = Join-Path $tmpBase "t13"
    $r13 = Invoke-VssExpectFail $vssProd @("run", (Join-Path $root "examples\durable\hello_durable.vss"))
    $env:VSS_SQLITE_LIB = $savedSq
    if ($r13.code -eq 0) { throw "TEST 13 should fail when real SQLite is unavailable" }
    Pass "TEST 13: Real SQLite unavailable fails cleanly (no mock fallback)"

    # TEST 14: Unwritable state path -> clear failure
    $badState = Join-Path $tmpBase "not_a_dir_file"
    Set-Content $badState "blocker" -Encoding ASCII
    $env:VSS_STATE_DIR = $badState
    $r14 = Invoke-VssExpectFail $vssProd @("run", (Join-Path $root "examples\durable\hello_durable.vss"))
    if ($r14.code -eq 0) { throw "TEST 14 should fail on unwritable state path" }
    Pass "TEST 14: Unwritable state directory fails cleanly"

    # TEST 15: Failure during commit -> no falsely advanced progress
    $s15 = Join-Path $tmpBase "t15"
    $psi15 = New-Object System.Diagnostics.ProcessStartInfo
    $psi15.FileName = $vssTest
    $psi15.Arguments = "run `"$(Join-Path $root 'examples\durable\squares.vss')`""
    $psi15.UseShellExecute = $false
    $psi15.RedirectStandardOutput = $true
    $psi15.RedirectStandardError = $true
    $psi15.CreateNoWindow = $true
    $psi15.EnvironmentVariables["VSS_STATE_DIR"] = $s15
    if ($env:VSS_SQLITE_LIB) { $psi15.EnvironmentVariables["VSS_SQLITE_LIB"] = $env:VSS_SQLITE_LIB }
    $psi15.EnvironmentVariables["VSS_DURABLE_FAIL_COMMIT_AT"] = "250"
    $p15 = [System.Diagnostics.Process]::Start($psi15)
    $p15Out = $p15.StandardOutput.ReadToEnd()
    $p15.WaitForExit()
    if ($p15.ExitCode -eq 0) { throw "TEST 15 injected commit failure should exit non-zero" }
    if ($p15Out -match 'Run ID:\s*(\S+)') { $rid15 = $Matches[1] } else { throw "TEST 15 missing Run ID" }
    $db15 = Join-Path $s15 "durable.sqlite"
    if ((Invoke-Sql $db15 "SELECT COUNT(*) FROM results WHERE run_id='$rid15';") -ne "200") { throw "TEST 15 progress falsely advanced" }
    Pass "TEST 15: Commit failure does not advance progress"

    # TEST 16: Damaged / incompatible state -> clear diagnostic
    $s16 = Join-Path $tmpBase "t16"
    $env:VSS_STATE_DIR = $s16
    $r16 = (& $vssProd run --json (Join-Path $root "examples\durable\hello_durable.vss") | ConvertFrom-Json)
    $db16 = Join-Path $s16 "durable.sqlite"
    Invoke-Sql $db16 "UPDATE runs SET status='RUNNING', checkpoint_format_version=999 WHERE run_id='$($r16.run_id)';" | Out-Null
    $r16res = Invoke-VssExpectFail $vssProd @("resume", $r16.run_id)
    if ($r16res.code -eq 0) { throw "TEST 16 should reject incompatible checkpoint version" }
    Pass "TEST 16: Incompatible checkpoint format rejected cleanly"

    # TEST 17: Execute from a different working directory
    $s17 = Join-Path $tmpBase "t17"
    $env:VSS_STATE_DIR = $s17
    $extCwd = Join-Path $tmpBase "ext_cwd"
    New-Item -ItemType Directory -Force -Path $extCwd | Out-Null
    Push-Location $extCwd
    $rid17 = Start-And-Kill-At $vssTest @("run", "`"$(Join-Path $root 'examples\durable\hello_durable.vss')`"") $s17 7
    Pop-Location
    Push-Location $root
    $r17 = (& $vssProd resume $rid17 --json | ConvertFrom-Json)
    Pop-Location
    if ($r17.committed_items -ne 20) { throw "TEST 17 cross-directory resume failed" }
    Pass "TEST 17: Launch & resume across different working directories"

    # TEST 18: Unsupported external operation -> rejected (R1001) before side effect
    $s18 = Join-Path $tmpBase "t18"
    $env:VSS_STATE_DIR = $s18
    $f18 = Join-Path $tmpBase "ext_op.vss"
    Set-Content $f18 "durable task bad_ext needs ids`n    repeat each id in ids`n        send_email(id)`n        emit id, id`n        checkpoint every 10 items`n    finish`nfinish`nbad_ext(range(1, 50))" -Encoding ASCII
    $r18 = Invoke-VssExpectFail $vssProd @("run", $f18)
    if ($r18.code -eq 0 -or $r18.output -notmatch "R1001") { throw "TEST 18 expected R1001 rejection, got: $($r18.output)" }
    Pass "TEST 18: Unsupported external operation rejected with R1001"

    # TEST 19: Ordinary non-durable VSS programs preserved
    $out19 = (& $vssProd run (Join-Path $root "tests\core_test.vss") 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) { throw "TEST 19 core_test.vss failed: $out19" }
    Pass "TEST 19: Ordinary non-durable VSS program preserved"

    # TEST 20: Multiple deterministic computations (batch_processing.vss & recovery_demo.vss)
    $s20 = Join-Path $tmpBase "t20"
    $env:VSS_STATE_DIR = $s20
    $r20a = (& $vssProd run --json (Join-Path $root "examples\durable\batch_processing.vss") | ConvertFrom-Json)
    $r20b = (& $vssProd run --json (Join-Path $root "examples\durable\recovery_demo.vss") | ConvertFrom-Json)
    if ($r20a.committed_items -ne 5000 -or $r20b.committed_items -ne 1000) { throw "TEST 20 failed" }
    Pass "TEST 20: General deterministic computations (batch_processing & recovery_demo)"

    Write-Host "`nALL $passed / 20 DURABLE ACCEPTANCE TESTS PASSED!"
} finally {
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpBase
}
