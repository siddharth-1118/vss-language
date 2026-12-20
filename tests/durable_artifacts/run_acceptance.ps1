$ErrorActionPreference = "Stop"

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$vssProd = Join-Path $root "vss\vss.exe"
$vssTest = Join-Path $root "vss\vss_durable_test.exe"
$sqliteExe = Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\sqlite3.exe"
$rfScript = Join-Path $root "examples\flagship\report_factory\report_factory.vss"

if (-not (Test-Path $vssProd)) { throw "Missing production binary: $vssProd" }
if (-not (Test-Path $vssTest)) { throw "Missing test-hook binary: $vssTest" }
if (-not (Test-Path $sqliteExe)) { throw "Missing sqlite3.exe at $sqliteExe" }

$tmpBase = Join-Path $env:TEMP "vss_durable_artifacts_acceptance"
if (Test-Path $tmpBase) { Remove-Item -Recurse -Force $tmpBase }
New-Item -ItemType Directory -Path $tmpBase | Out-Null

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
function Write-Utf8($path, $text) {
    [System.IO.File]::WriteAllText($path, $text, $utf8NoBom)
}

function Invoke-Sql($db, $sql) {
    $out = & $sqliteExe $db $sql 2>&1
    if ($LASTEXITCODE -ne 0) { throw "sqlite3 failed: $out" }
    return ($out -join "`n").Trim()
}

function Invoke-Vss($exe, $argArray) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $out = (& $exe @argArray 2>&1 | Out-String)
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prev
    return @{ code = $rc; output = $out }
}

function Start-And-Kill-ArtifactStage($exe, $scriptPath, $stateDir, $outDir, $stage, $itemId) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = "run `"$scriptPath`""
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.EnvironmentVariables["VSS_STATE_DIR"] = $stateDir
    $psi.EnvironmentVariables["VSS_OUTPUT_DIR"] = $outDir
    $psi.EnvironmentVariables["VSS_ARTIFACT_PAUSE_STAGE"] = $stage
    $psi.EnvironmentVariables["VSS_ARTIFACT_PAUSE_ITEM"] = "$itemId"

    $proc = [System.Diagnostics.Process]::Start($psi)
    $runId = $null
    $hitBreakpoint = $false
    $marker = "ARTIFACT_TEST_BREAKPOINT_${stage}_${itemId}"
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ([DateTime]::UtcNow -lt $deadline) {
        $line = $proc.StandardOutput.ReadLine()
        if ($null -eq $line) {
            if ($proc.HasExited) { break }
            Start-Sleep -Milliseconds 10
            continue
        }
        if ($line -match '^Run ID:\s*(\S+)') { $runId = $Matches[1] }
        if ($line -eq $marker) {
            $hitBreakpoint = $true
            $proc.Kill()
            $proc.WaitForExit()
            break
        }
    }
    if (-not $hitBreakpoint) {
        if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
        $err = $proc.StandardError.ReadToEnd()
        throw "Did not hit artifact breakpoint '$marker' (runId=$runId, err=$err)"
    }
    if (-not $runId) { throw "Did not capture Run ID before kill at $marker" }
    return $runId
}

# Write reusable fast 20-item durable artifact fixture
$fastScript = Join-Path $tmpBase "fast_reports.vss"
Write-Utf8 $fastScript @'
durable task fast_reports needs ids
    repeat each id in ids
        step "prep" -> rec
            send map ["id": id, "body": "<html><body><h1>Item " + id + "</h1><p>Val=" + (id * id) + "</p></body></html>"]
        finish
        step "pub"
            durable.output("reports/item_" + id + ".html", rec field "body")
        finish
        emit id, id * id
        checkpoint every 5 items
    finish
finish
fast_reports(range(1, 20))
'@

$passed = 0
function Pass($name) {
    $script:passed++
    Write-Host "  [PASS] $name"
}

try {
    # TEST 1: Clean generation of 10,000 HTML reports
    $s1 = Join-Path $tmpBase "t1_state"
    $o1 = Join-Path $tmpBase "t1_out"
    $env:VSS_STATE_DIR = $s1
    $env:VSS_OUTPUT_DIR = $o1
    $r1 = (& $vssProd run --json $rfScript | ConvertFrom-Json)
    if ($r1.status -ne "COMPLETED" -or $r1.committed_items -ne 10000 -or $r1.published_artifacts -ne 10000) {
        throw "TEST 1 unexpected run result: $($r1 | ConvertTo-Json -Compress)"
    }
    $v1 = (& $vssProd verify $r1.run_id --json | ConvertFrom-Json)
    if (-not $v1.fully_verified -or $v1.verified -ne 10000 -or $v1.missing -ne 0) {
        throw "TEST 1 verify failed: $($v1 | ConvertTo-Json -Compress)"
    }
    $cntFiles1 = (Get-ChildItem (Join-Path $o1 "reports\*.html")).Count
    if ($cntFiles1 -ne 10000) { throw "TEST 1 expected 10000 HTML files, found $cntFiles1" }
    Pass "TEST 1: Clean generation of 10,000 HTML reports"

    # TESTS 2-8: Interrupt at every publication boundary & resume cleanly
    $stages = @(
        @{ test = "TEST 2"; stage = "BEFORE_INTENT" },
        @{ test = "TEST 3"; stage = "AFTER_INTENT" },
        @{ test = "TEST 4"; stage = "DURING_TMP_WRITE" },
        @{ test = "TEST 5"; stage = "AFTER_TMP_COMPLETE" },
        @{ test = "TEST 6"; stage = "BEFORE_PUBLISH" },
        @{ test = "TEST 7"; stage = "AFTER_PUBLISH_BEFORE_DB" },
        @{ test = "TEST 8"; stage = "AFTER_DB_COMMIT" }
    )
    foreach ($st in $stages) {
        $sname = $st.stage
        $sx = Join-Path $tmpBase "state_$sname"
        $ox = Join-Path $tmpBase "out_$sname"
        $rid = Start-And-Kill-ArtifactStage $vssTest $fastScript $sx $ox $sname 7
        $env:VSS_STATE_DIR = $sx
        $env:VSS_OUTPUT_DIR = $ox
        $resumed = (& $vssProd resume $rid --json | ConvertFrom-Json)
        if ($resumed.status -ne "COMPLETED" -or $resumed.committed_items -ne 20) {
            throw "$($st.test) ($sname) resume failed: $($resumed | ConvertTo-Json -Compress)"
        }
        $ver = (& $vssProd verify $rid --json | ConvertFrom-Json)
        if (-not $ver.fully_verified -or $ver.verified -ne 20) {
            throw "$($st.test) ($sname) verify failed: $($ver | ConvertTo-Json -Compress)"
        }
        $leftTmp = Get-ChildItem -Path $ox -Recurse -Filter "*.vss_tmp*" -ErrorAction SilentlyContinue
        if ($leftTmp) {
            throw "$($st.test) ($sname) left temp files: $($leftTmp.FullName -join ', ')"
        }
        Pass "$($st.test): Terminate at $sname -> clean resume & verify"
    }

    # TEST 9: Resume from a valid completed output
    $env:VSS_STATE_DIR = Join-Path $tmpBase "state_AFTER_DB_COMMIT"
    $env:VSS_OUTPUT_DIR = Join-Path $tmpBase "out_AFTER_DB_COMMIT"
    $rid9 = (& $vssProd history --json | ConvertFrom-Json)[0].run_id
    $res9 = (& $vssProd resume $rid9 --json | ConvertFrom-Json)
    if ($res9.status -ne "COMPLETED" -or -not $res9.already_completed -or $res9.reused_artifacts -ne 20) {
        throw "TEST 9 expected idempotent reuse, got: $($res9 | ConvertTo-Json -Compress)"
    }
    Pass "TEST 9: Resume from valid completed output"

    # TEST 10: Delete one managed generated report -> verify detects missing, plan shows repairable, resume repairs
    $s10 = Join-Path $tmpBase "t10_state"
    $o10 = Join-Path $tmpBase "t10_out"
    $env:VSS_STATE_DIR = $s10
    $env:VSS_OUTPUT_DIR = $o10
    $r10 = (& $vssProd run --json $fastScript | ConvertFrom-Json)
    $delFile = Join-Path $o10 "reports\item_10.html"
    Remove-Item -Force $delFile
    $v10 = (& $vssProd verify $r10.run_id --json | ConvertFrom-Json)
    if ($v10.fully_verified -or $v10.missing -ne 1) { throw "TEST 10 verify expected missing=1: $($v10 | ConvertTo-Json -Compress)" }
    $p10 = (& $vssProd recovery-plan $r10.run_id --json | ConvertFrom-Json)
    if ($p10.repairable_artifacts -ne 1) { throw "TEST 10 plan expected repairable=1: $($p10 | ConvertTo-Json -Compress)" }
    $res10 = (& $vssProd resume $r10.run_id --json | ConvertFrom-Json)
    if (-not (Test-Path $delFile)) { throw "TEST 10 missing file was not repaired" }
    $v10b = (& $vssProd verify $r10.run_id --json | ConvertFrom-Json)
    if (-not $v10b.fully_verified) { throw "TEST 10 post-repair verify failed" }
    Pass "TEST 10: Deleted managed report detected and repaired on resume"

    # TEST 11: Truncate one managed generated report -> verify flags mismatch, resume does not silently overwrite
    $truncFile = Join-Path $o10 "reports\item_11.html"
    Set-Content -Path $truncFile -Value "<html>trunc" -NoNewline
    $v11 = (& $vssProd verify $r10.run_id --json | ConvertFrom-Json)
    if ($v11.fully_verified -or $v11.modified_or_conflict -ne 1) { throw "TEST 11 expected conflict=1: $($v11 | ConvertTo-Json -Compress)" }
    $res11 = Invoke-Vss $vssProd @("resume", $r10.run_id)
    if ($res11.code -eq 0 -or $res11.output -notmatch "R1005|conflict") { throw "TEST 11 resume should reject truncated artifact without silent overwrite" }
    Pass "TEST 11: Truncated report detected by verify and not silently overwritten"

    # TEST 12: Externally modify one final report -> preserved & rejected
    $s12 = Join-Path $tmpBase "t12_state"
    $o12 = Join-Path $tmpBase "t12_out"
    $env:VSS_STATE_DIR = $s12
    $env:VSS_OUTPUT_DIR = $o12
    $r12 = (& $vssProd run --json $fastScript | ConvertFrom-Json)
    $modFile = Join-Path $o12 "reports\item_5.html"
    $userMarker = "USER_CUSTOM_EDIT_DO_NOT_OVERWRITE"
    Set-Content -Path $modFile -Value $userMarker -NoNewline
    $res12 = Invoke-Vss $vssProd @("resume", $r12.run_id)
    if ($res12.code -eq 0) { throw "TEST 12 expected failure on external edit" }
    if ((Get-Content -Raw $modFile) -ne $userMarker) { throw "TEST 12 user edit was overwritten!" }
    Pass "TEST 12: Externally modified report preserved & rejected"

    # TEST 13: Conflicting existing unowned destination file
    $s13 = Join-Path $tmpBase "t13_state"
    $o13 = Join-Path $tmpBase "t13_out"
    New-Item -ItemType Directory -Path (Join-Path $o13 "reports") -Force | Out-Null
    $unowned = Join-Path $o13 "reports\item_1.html"
    Set-Content -Path $unowned -Value "PREEXISTING_USER_FILE" -NoNewline
    $env:VSS_STATE_DIR = $s13
    $env:VSS_OUTPUT_DIR = $o13
    $res13 = Invoke-Vss $vssProd @("run", $fastScript)
    if ($res13.code -eq 0 -or $res13.output -notmatch "R1007|conflict|unowned") {
        throw "TEST 13 expected conflict rejection, got code=$($res13.code) out=$($res13.output)"
    }
    if ((Get-Content -Raw $unowned) -ne "PREEXISTING_USER_FILE") { throw "TEST 13 unowned file overwritten!" }
    Pass "TEST 13: Conflicting existing unowned destination file rejected"

    # TEST 14: Output directory unavailable (path is a regular file)
    $s14 = Join-Path $tmpBase "t14_state"
    $o14 = Join-Path $tmpBase "t14_blocking_file"
    Set-Content -Path $o14 -Value "not a dir"
    $env:VSS_STATE_DIR = $s14
    $env:VSS_OUTPUT_DIR = $o14
    $res14 = Invoke-Vss $vssProd @("run", $fastScript)
    if ($res14.code -eq 0) { throw "TEST 14 expected failure when output dir is a file" }
    Pass "TEST 14: Unavailable output directory fails cleanly"

    # TEST 15: Simulate failed write (VSS_ARTIFACT_FAIL_WRITE_ITEM)
    $s15 = Join-Path $tmpBase "t15_state"
    $o15 = Join-Path $tmpBase "t15_out"
    $env:VSS_STATE_DIR = $s15
    $env:VSS_OUTPUT_DIR = $o15
    $env:VSS_ARTIFACT_FAIL_WRITE_ITEM = "3"
    $res15 = Invoke-Vss $vssTest @("run", $fastScript)
    $env:VSS_ARTIFACT_FAIL_WRITE_ITEM = $null
    if ($res15.code -eq 0) { throw "TEST 15 expected failure on simulated write failure" }
    Pass "TEST 15: Simulated write failure aborts cleanly"

    # TEST 16: Simulate failed SQLite commit (VSS_ARTIFACT_FAIL_COMMIT_ITEM)
    $s16 = Join-Path $tmpBase "t16_state"
    $o16 = Join-Path $tmpBase "t16_out"
    $env:VSS_STATE_DIR = $s16
    $env:VSS_OUTPUT_DIR = $o16
    $env:VSS_ARTIFACT_FAIL_COMMIT_ITEM = "3"
    $res16 = Invoke-Vss $vssTest @("run", $fastScript)
    $env:VSS_ARTIFACT_FAIL_COMMIT_ITEM = $null
    if ($res16.code -eq 0) { throw "TEST 16 expected failure on simulated DB commit failure" }
    Pass "TEST 16: Simulated SQLite commit failure aborts cleanly"

    # TEST 17: Simultaneous resume operations
    $s17 = Join-Path $tmpBase "t17_state"
    $o17 = Join-Path $tmpBase "t17_out"
    $rid17 = Start-And-Kill-ArtifactStage $vssTest $fastScript $s17 $o17 "AFTER_DB_COMMIT" 7
    $psi17 = New-Object System.Diagnostics.ProcessStartInfo
    $psi17.FileName = $vssTest
    $psi17.Arguments = "resume $rid17"
    $psi17.UseShellExecute = $false
    $psi17.RedirectStandardOutput = $true
    $psi17.RedirectStandardError = $true
    $psi17.CreateNoWindow = $true
    $psi17.EnvironmentVariables["VSS_STATE_DIR"] = $s17
    $psi17.EnvironmentVariables["VSS_OUTPUT_DIR"] = $o17
    $psi17.EnvironmentVariables["VSS_ARTIFACT_PAUSE_STAGE"] = "BEFORE_PUBLISH"
    $psi17.EnvironmentVariables["VSS_ARTIFACT_PAUSE_ITEM"] = "12"
    $p17 = [System.Diagnostics.Process]::Start($psi17)
    $ready17 = $false
    for ($k = 0; $k -lt 300; $k++) {
        $ln = $p17.StandardOutput.ReadLine()
        if ($ln -eq "ARTIFACT_TEST_BREAKPOINT_BEFORE_PUBLISH_12") { $ready17 = $true; break }
        if ($p17.HasExited) { break }
        Start-Sleep -Milliseconds 10
    }
    if (-not $ready17) { $p17.Kill(); throw "TEST 17 worker 1 did not reach pause" }
    $env:VSS_STATE_DIR = $s17
    $env:VSS_OUTPUT_DIR = $o17
    $res17 = Invoke-Vss $vssProd @("resume", $rid17)
    $p17.Kill(); $p17.WaitForExit()
    if ($res17.code -eq 0) { throw "TEST 17 simultaneous second resume should be rejected" }
    Pass "TEST 17: Simultaneous resume rejected via OS lock"

    # TEST 18: Path outside managed output directory rejected (R1008)
    $s18 = Join-Path $tmpBase "t18_state"
    $o18 = Join-Path $tmpBase "t18_out"
    $escScript = Join-Path $tmpBase "escape_path.vss"
    Write-Utf8 $escScript @'
durable task esc_job needs ids
    repeat each id in ids
        durable.output("../escape.txt", "bad")
        emit id, id
        checkpoint every 1 items
    finish
finish
esc_job(range(1, 2))
'@
    $env:VSS_STATE_DIR = $s18
    $env:VSS_OUTPUT_DIR = $o18
    $res18 = Invoke-Vss $vssProd @("run", $escScript)
    if ($res18.code -eq 0 -or (Test-Path (Join-Path $tmpBase "escape.txt"))) {
        throw "TEST 18 path traversal was not blocked!"
    }
    Pass "TEST 18: Path traversal outside managed output directory rejected"

    # TEST 19: Change report template after interruption -> rejected
    $s19 = Join-Path $tmpBase "t19_state"
    $o19 = Join-Path $tmpBase "t19_out"
    $mutScript = Join-Path $tmpBase "mut_template.vss"
    Copy-Item $fastScript $mutScript
    $rid19 = Start-And-Kill-ArtifactStage $vssTest $mutScript $s19 $o19 "AFTER_DB_COMMIT" 5
    Write-Utf8 $mutScript ((Get-Content -Raw $mutScript) -replace 'Val=', 'ModifiedVal=')
    $env:VSS_STATE_DIR = $s19
    $env:VSS_OUTPUT_DIR = $o19
    $res19 = Invoke-Vss $vssProd @("resume", $rid19)
    if ($res19.code -eq 0) { throw "TEST 19 expected rejection when source template changed" }
    Pass "TEST 19: Changed template after interruption rejected"

    # TEST 20: Change input data after interruption -> rejected
    $s20 = Join-Path $tmpBase "t20_state"
    $o20 = Join-Path $tmpBase "t20_out"
    $inpScript = Join-Path $tmpBase "mut_input.vss"
    Copy-Item $fastScript $inpScript
    $rid20 = Start-And-Kill-ArtifactStage $vssTest $inpScript $s20 $o20 "AFTER_DB_COMMIT" 5
    Write-Utf8 $inpScript ((Get-Content -Raw $inpScript) -replace 'range\(1, 20\)', 'range(1, 25)')
    $env:VSS_STATE_DIR = $s20
    $env:VSS_OUTPUT_DIR = $o20
    $res20 = Invoke-Vss $vssProd @("resume", $rid20)
    if ($res20.code -eq 0) { throw "TEST 20 expected rejection when input changed" }
    Pass "TEST 20: Changed input data after interruption rejected"

    # TEST 21: Unicode filenames
    $s21 = Join-Path $tmpBase "t21_state"
    $o21 = Join-Path $tmpBase "t21_out"
    $uniScript = Join-Path $tmpBase "unicode_out.vss"
    Write-Utf8 $uniScript @'
durable task uni_job needs ids
    repeat each id in ids
        durable.output("reports/raport_élèvé_" + id + ".html", "<p>ok</p>")
        emit id, id
        checkpoint every 1 items
    finish
finish
uni_job(range(1, 3))
'@
    $env:VSS_STATE_DIR = $s21
    $env:VSS_OUTPUT_DIR = $o21
    $r21 = (& $vssProd run --json $uniScript | ConvertFrom-Json)
    $v21 = (& $vssProd verify $r21.run_id --json | ConvertFrom-Json)
    if (-not $v21.fully_verified -or $v21.verified -ne 3) { throw "TEST 21 Unicode verify failed" }
    Pass "TEST 21: Unicode filenames published and verified"

    # TEST 22: Empty files
    $s22 = Join-Path $tmpBase "t22_state"
    $o22 = Join-Path $tmpBase "t22_out"
    $empScript = Join-Path $tmpBase "empty_out.vss"
    Write-Utf8 $empScript @'
durable task emp_job needs ids
    repeat each id in ids
        durable.output("reports/empty_" + id + ".txt", "")
        emit id, id
        checkpoint every 1 items
    finish
finish
emp_job(range(1, 2))
'@
    $env:VSS_STATE_DIR = $s22
    $env:VSS_OUTPUT_DIR = $o22
    $r22 = (& $vssProd run --json $empScript | ConvertFrom-Json)
    $v22 = (& $vssProd verify $r22.run_id --json | ConvertFrom-Json)
    if (-not $v22.fully_verified -or (Get-Item (Join-Path $o22 "reports\empty_1.txt")).Length -ne 0) {
        throw "TEST 22 empty file verify failed"
    }
    Pass "TEST 22: Empty files published and verified"

    # TEST 23: Large output file (256 KB deterministic payload)
    $s23 = Join-Path $tmpBase "t23_state"
    $o23 = Join-Path $tmpBase "t23_out"
    $bigScript = Join-Path $tmpBase "big_out.vss"
    $chunk256 = "A" * 4096
    Write-Utf8 $bigScript (@"
task make_big needs dummy
    make blk becomes "$chunk256"
    make b becomes blk + blk + blk + blk + blk + blk + blk + blk
    b becomes b + b + b + b + b + b + b + b
    send b
finish
durable task big_job needs ids
    repeat each id in ids
        make payload becomes make_big(id)
        durable.output("reports/big_" + id + ".txt", payload)
        emit id, id
        checkpoint every 1 items
    finish
finish
big_job(range(1, 2))
"@)
    $env:VSS_STATE_DIR = $s23
    $env:VSS_OUTPUT_DIR = $o23
    $r23 = (& $vssProd run --json $bigScript | ConvertFrom-Json)
    $v23 = (& $vssProd verify $r23.run_id --json | ConvertFrom-Json)
    if (-not $v23.fully_verified -or (Get-Item (Join-Path $o23 "reports\big_1.txt")).Length -ne 262144) {
        throw "TEST 23 large output verify failed"
    }
    Pass "TEST 23: Large output file (256 KB) published and verified"

    # TEST 24: Resume a completed job repeatedly
    for ($i = 0; $i -lt 3; $i++) {
        $rr = (& $vssProd resume $r23.run_id --json | ConvertFrom-Json)
        if ($rr.status -ne "COMPLETED" -or -not $rr.already_completed -or $rr.reused_artifacts -ne 2) {
            throw "TEST 24 repeated resume #$i was not idempotent"
        }
    }
    Pass "TEST 24: Repeatedly resuming completed job is idempotent"

    # TEST 25 & 26: Unrelated files and unknown .tmp files remain untouched
    $s25 = Join-Path $tmpBase "t25_state"
    $o25 = Join-Path $tmpBase "t25_out"
    New-Item -ItemType Directory -Path (Join-Path $o25 "reports") -Force | Out-Null
    $unrelated = Join-Path $o25 "notes.txt"
    $unknownTmp = Join-Path $o25 "reports\user_draft.tmp"
    Set-Content -Path $unrelated -Value "KEEP_ME" -NoNewline
    Set-Content -Path $unknownTmp -Value "USER_TMP" -NoNewline
    $env:VSS_STATE_DIR = $s25
    $env:VSS_OUTPUT_DIR = $o25
    $r25 = (& $vssProd run --json $fastScript | ConvertFrom-Json)
    if ((Get-Content -Raw $unrelated) -ne "KEEP_ME") { throw "TEST 25 unrelated file modified!" }
    Pass "TEST 25: Unrelated files in parent directory untouched"
    if ((Get-Content -Raw $unknownTmp) -ne "USER_TMP") { throw "TEST 26 unknown tmp file deleted!" }
    Pass "TEST 26: Unknown temporary files left untouched"

    # TEST 27: Stable step output reuse
    $s27 = Join-Path $tmpBase "t27_state"
    $o27 = Join-Path $tmpBase "t27_out"
    $rid27 = Start-And-Kill-ArtifactStage $vssTest $fastScript $s27 $o27 "AFTER_DB_COMMIT" 5
    $env:VSS_STATE_DIR = $s27
    $env:VSS_OUTPUT_DIR = $o27
    $p27 = (& $vssProd recovery-plan $rid27 --json | ConvertFrom-Json)
    if ($p27.reusable_steps -lt 9 -or $p27.reusable_artifacts -lt 5) {
        throw "TEST 27 expected reusable steps/artifacts, got: $($p27 | ConvertTo-Json -Compress)"
    }
    $res27 = (& $vssProd resume $rid27 --json | ConvertFrom-Json)
    if ($res27.reused_steps -lt 9) {
        throw "TEST 27 expected reused_steps >= 9 on resume, got $($res27.reused_steps)"
    }
    Pass "TEST 27: Stable step outputs reused on resume ($($res27.reused_steps) steps reused)"

    # TEST 28: Reject unsupported external effects before execution (R1001)
    $s28 = Join-Path $tmpBase "t28_state"
    $o28 = Join-Path $tmpBase "t28_out"
    $extScript = Join-Path $tmpBase "ext_eff.vss"
    Write-Utf8 $extScript @'
durable task bad_ext needs ids
    repeat each id in ids
        send_email("a@b.com", "hi", "body")
        emit id, id
        checkpoint every 1 items
    finish
finish
bad_ext(range(1, 2))
'@
    $env:VSS_STATE_DIR = $s28
    $env:VSS_OUTPUT_DIR = $o28
    $res28 = Invoke-Vss $vssProd @("run", $extScript)
    if ($res28.code -eq 0 -or $res28.output -notmatch "R1001") {
        throw "TEST 28 expected R1001 diagnostic, got: $($res28.output)"
    }
    Pass "TEST 28: Unsupported external effect rejected with R1001 before execution"

    # TEST 29: Controlled retry & exhausted retry behavior
    $s29 = Join-Path $tmpBase "t29_state"
    $o29 = Join-Path $tmpBase "t29_out"
    $retryOk = Join-Path $tmpBase "retry_ok.vss"
    $retryFail = Join-Path $tmpBase "retry_fail.vss"
    Write-Utf8 $retryOk @'
durable task rok needs ids
    repeat each id in ids
        retry 3 times delay 5
            make ok becomes __durable_test_fail_once(2)
            emit id, id
        finish
        checkpoint every 1 items
    finish
finish
rok(range(1, 1))
'@
    Write-Utf8 $retryFail @'
durable task rfail needs ids
    repeat each id in ids
        retry 2 times delay 5
            make ok becomes __durable_test_fail_once(5)
            emit id, id
        finish
        checkpoint every 1 items
    finish
finish
rfail(range(1, 1))
'@
    $env:VSS_STATE_DIR = $s29
    $env:VSS_OUTPUT_DIR = $o29
    $r29ok = (& $vssProd run --json $retryOk | ConvertFrom-Json)
    if ($r29ok.status -ne "COMPLETED") { throw "TEST 29 retry_ok failed" }
    $r29fail = Invoke-Vss $vssProd @("run", $retryFail)
    if ($r29fail.code -eq 0 -or $r29fail.output -notmatch "Retry policy exhausted") {
        throw "TEST 29 expected retry exhaustion error, got: $($r29fail.output)"
    }
    Pass "TEST 29: Controlled retry recovery and exhaustion verified"

    # TEST 30: Phase 17 v1 SQLite fixture schema migration to v2 + Phase 17 script compatibility
    $s30 = Join-Path $tmpBase "t30_state"
    New-Item -ItemType Directory -Path $s30 -Force | Out-Null
    $db30 = Join-Path $s30 "durable.sqlite"
    Invoke-Sql $db30 @"
CREATE TABLE schema_metadata (key TEXT PRIMARY KEY, value TEXT NOT NULL);
INSERT INTO schema_metadata VALUES ('checkpoint_format_version', '1');
CREATE TABLE runs (
    run_id TEXT PRIMARY KEY,
    job_name TEXT NOT NULL,
    source_path TEXT NOT NULL,
    source_identity TEXT NOT NULL,
    dependency_identity TEXT NOT NULL,
    runtime_compatibility_version TEXT NOT NULL,
    checkpoint_format_version INTEGER NOT NULL,
    input_identity TEXT NOT NULL,
    input_start INTEGER NOT NULL,
    input_end INTEGER NOT NULL,
    batch_size INTEGER NOT NULL,
    next_item INTEGER NOT NULL,
    total_items INTEGER NOT NULL,
    committed_items INTEGER NOT NULL,
    status TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    completed_at INTEGER,
    last_error TEXT
);
CREATE TABLE results (
    run_id TEXT NOT NULL,
    item_id INTEGER NOT NULL,
    result_type TEXT NOT NULL,
    serialized_result TEXT NOT NULL,
    PRIMARY KEY (run_id, item_id)
);
INSERT INTO runs VALUES ('phase17-legacy-run', 'compute_squares', 'squares.vss', 'abc', 'def', 'vss-durable-1', 1, 'range:1..5', 1, 5, 100, 6, 5, 5, 'COMPLETED', 1700000000, 1700000001, 1700000001, NULL);
INSERT INTO results VALUES ('phase17-legacy-run', 1, 'i64', '1'), ('phase17-legacy-run', 2, 'i64', '4'), ('phase17-legacy-run', 3, 'i64', '9'), ('phase17-legacy-run', 4, 'i64', '16'), ('phase17-legacy-run', 5, 'i64', '25');
"@ | Out-Null
    $env:VSS_STATE_DIR = $s30
    $insp30 = (& $vssProd inspect phase17-legacy-run --json | ConvertFrom-Json)
    if ($insp30.run_id -ne "phase17-legacy-run" -or $insp30.committed_items -ne 5) {
        throw "TEST 30 legacy run not preserved after v1->v2 migration"
    }
    if (-not (Test-Path (Join-Path $s30 "durable.sqlite.v1.bak"))) {
        throw "TEST 30 expected v1 backup file durable.sqlite.v1.bak"
    }
    $sv30 = Invoke-Sql $db30 "SELECT value FROM schema_metadata WHERE key='checkpoint_format_version';"
    if ($sv30 -ne "2") { throw "TEST 30 expected migrated schema_version=2, got $sv30" }
    $sq30 = (& $vssProd run --json (Join-Path $root "examples\durable\squares.vss") | ConvertFrom-Json)
    if ($sq30.status -ne "COMPLETED" -or $sq30.committed_items -ne 10000) {
        throw "TEST 30 Phase 17 squares.vss failed on v2 schema"
    }
    Pass "TEST 30: Phase 17 v1->v2 schema migration & compatibility verified"

    Write-Host ""
    Write-Host "ALL $passed / 30 FILE RECOVERY ACCEPTANCE TESTS PASSED!"
} finally {
    $env:VSS_STATE_DIR = $null
    $env:VSS_OUTPUT_DIR = $null
    $env:VSS_ARTIFACT_PAUSE_STAGE = $null
    $env:VSS_ARTIFACT_PAUSE_ITEM = $null
    $env:VSS_ARTIFACT_FAIL_WRITE_ITEM = $null
    $env:VSS_ARTIFACT_FAIL_COMMIT_ITEM = $null
    if (Test-Path $tmpBase) { Remove-Item -Recurse -Force $tmpBase -ErrorAction SilentlyContinue }
}
