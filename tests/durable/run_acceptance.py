#!/usr/bin/env python3
"""Portable cross-platform VSS durable acceptance & stress test runner (Windows, Linux, macOS)."""

import argparse
import json
import os
import queue
import random
import re
import shutil
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

INT_RE = re.compile(r"^-?[0-9]+$")


def kill_worker_confirmed(proc, pause_at, timeout_sec=30):
    """Verify worker is still running, send OS-level termination, wait, and confirm."""
    if proc.poll() is not None:
        raise RuntimeError(
            f"Worker PID {proc.pid} exited prematurely (rc={proc.returncode}) before OS termination at item {pause_at}"
        )
    if os.name == "nt":
        proc.kill()
        method = "TerminateProcess"
    else:
        os.kill(proc.pid, signal.SIGKILL)
        method = "SIGKILL"
    try:
        rc = proc.wait(timeout=timeout_sec)
    except subprocess.TimeoutExpired as exc:
        raise RuntimeError(f"Timed out waiting for worker PID {proc.pid} to exit after {method}") from exc
    if rc == 0:
        raise RuntimeError(f"Worker PID {proc.pid} exited with rc=0 after {method}; forced termination not confirmed")
    return {"pid": proc.pid, "method": method, "exit_code": rc}


def invoke_sql(db_path, query):
    conn = sqlite3.connect(db_path)
    try:
        cur = conn.execute(query)
        rows = cur.fetchall()
        conn.commit()
        return rows
    finally:
        conn.close()


def exec_sql(db_path, stmt):
    conn = sqlite3.connect(db_path)
    try:
        conn.execute(stmt)
        conn.commit()
    finally:
        conn.close()


def run_vss(exe, args, state_dir, cwd=None, expect_fail=False, extra_env=None, timeout_sec=180):
    env = os.environ.copy()
    env["VSS_STATE_DIR"] = state_dir
    env.pop("VSS_SQLITE_LIB", None)
    if extra_env:
        for k, v in extra_env.items():
            if v is None:
                env.pop(k, None)
            else:
                env[k] = v
    res = subprocess.run(
        [exe] + args,
        cwd=cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=timeout_sec,
    )
    if not expect_fail and res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {exe} {' '.join(args)}\n{res.stdout}")
    return res.returncode, res.stdout


def start_and_kill_at(exe, args, state_dir, pause_at, cwd=None, timeout_sec=120):
    """Launch worker, require breakpoint marker before exit, then OS-kill and return confirmation."""
    env = os.environ.copy()
    env["VSS_STATE_DIR"] = state_dir
    env.pop("VSS_SQLITE_LIB", None)
    env["VSS_DURABLE_PAUSE_AT_ITEM"] = str(pause_at)
    proc = subprocess.Popen(
        [exe] + args,
        cwd=cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    q = queue.Queue()

    def reader():
        assert proc.stdout is not None
        for line in proc.stdout:
            q.put(line)
        q.put(None)

    t = threading.Thread(target=reader, daemon=True)
    t.start()

    run_id = args[1] if (len(args) >= 2 and args[0] == "resume") else None
    marker = f"DURABLE_TEST_BREAKPOINT_AT_{pause_at}"
    marker_seen = False
    deadline = time.monotonic() + timeout_sec

    try:
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=10)
                raise RuntimeError(f"Timed out after {timeout_sec}s waiting for breakpoint {marker} (PID {proc.pid})")
            try:
                line = q.get(timeout=min(1.0, rem))
            except queue.Empty:
                if proc.poll() is not None and not marker_seen:
                    raise RuntimeError(
                        f"Worker PID {proc.pid} exited with rc={proc.returncode} before reaching breakpoint {marker}"
                    )
                continue
            if line is None:
                break
            if line.startswith("Run ID:"):
                parts = line.split(":", 1)
                if len(parts) == 2:
                    run_id = parts[1].strip()
            if marker in line:
                marker_seen = True
                term_info = kill_worker_confirmed(proc, pause_at)
                if not run_id:
                    raise RuntimeError(f"Breakpoint {marker} reached, but Run ID was not captured")
                term_info["run_id"] = run_id
                term_info["pause_at_item"] = pause_at
                return term_info

        proc.wait(timeout=10)
        raise RuntimeError(
            f"Worker PID {proc.pid} exited normally (rc={proc.returncode}) without reaching breakpoint {marker}"
        )
    finally:
        if proc.stdout:
            try:
                proc.stdout.close()
            except OSError:
                pass


def verify_results_independently(db_path, run_id, expected_total):
    """Independently verify every row, uniqueness, bounds, and completion state in SQLite."""
    conn = sqlite3.connect(db_path)
    try:
        run_row = conn.execute(
            "SELECT status, total_items, committed_items FROM runs WHERE run_id = ?",
            (run_id,),
        ).fetchone()
        if not run_row:
            raise RuntimeError(f"Run record '{run_id}' missing from runs table")
        status, total_items, committed_items = run_row
        if status != "COMPLETED":
            raise RuntimeError(f"Expected persisted status='COMPLETED', got {status!r}")
        if total_items != expected_total or committed_items != expected_total:
            raise RuntimeError(
                f"runs table counts mismatch: total_items={total_items}, committed_items={committed_items}, expected={expected_total}"
            )

        agg = conn.execute(
            "SELECT COUNT(*), COUNT(DISTINCT item_id), MIN(item_id), MAX(item_id) FROM results WHERE run_id = ?",
            (run_id,),
        ).fetchone()
        total_rows, distinct_ids, min_id, max_id = agg
        if total_rows != expected_total:
            raise RuntimeError(f"Total row count mismatch: {total_rows} != {expected_total}")
        if distinct_ids != expected_total:
            raise RuntimeError(f"COUNT(DISTINCT item_id) mismatch: {distinct_ids} != {expected_total}")
        if expected_total > 0 and (min_id != 1 or max_id != expected_total):
            raise RuntimeError(f"ID bounds mismatch: min={min_id}, max={max_id}, expected 1..{expected_total}")

        dup_row = conn.execute(
            "SELECT item_id, COUNT(*) FROM results WHERE run_id = ? GROUP BY item_id HAVING COUNT(*) > 1 LIMIT 1",
            (run_id,),
        ).fetchone()
        if dup_row:
            raise RuntimeError(f"Duplicate item_id detected: {dup_row}")

        cur = conn.execute("SELECT item_id, serialized_result FROM results WHERE run_id = ?", (run_id,))
        expected_sum = 0
        actual_count = 0
        malformed = 0
        incorrect = 0
        out_of_range = 0
        for item_id, serialized_result in cur:
            actual_count += 1
            if not isinstance(item_id, int) or item_id < 1 or item_id > expected_total:
                out_of_range += 1
                continue
            if not isinstance(serialized_result, str) or not INT_RE.match(serialized_result.strip()):
                malformed += 1
                continue
            val = int(serialized_result.strip())
            ref = item_id * item_id
            if val != ref:
                incorrect += 1
            expected_sum += 1

        if actual_count != expected_total or out_of_range != 0 or malformed != 0 or incorrect != 0:
            raise RuntimeError(
                f"Independent verification failed: count={actual_count}, out_of_range={out_of_range}, malformed={malformed}, incorrect={incorrect}"
            )
        return {
            "total_rows": total_rows,
            "distinct_ids": distinct_ids,
            "min_id": min_id,
            "max_id": max_id,
            "missing_ids": 0,
            "unexpected_ids": out_of_range,
            "duplicate_ids": 0,
            "malformed_results": malformed,
            "incorrect_results": incorrect,
            "persisted_status": status,
            "persisted_committed_items": committed_items,
        }
    finally:
        conn.close()


def main():
    parser = argparse.ArgumentParser(description="VSS Portable Durable Acceptance Suite")
    parser.add_argument("--root", default=os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
    parser.add_argument("--vss-prod", default=None)
    parser.add_argument("--vss-test", default=None)
    parser.add_argument("--inject-fail", default=os.environ.get("VSS_ACCEPTANCE_SELF_TEST_FAIL", ""))
    parser.add_argument("--stress-10k", action="store_true", help="Run 10,000-record / 10-kill portable stress test")
    parser.add_argument("--stress-1m", action="store_true", help="Run 1,000,000-record / 100-kill portable stress test")
    parser.add_argument("--evidence-json", default=None, help="Optional path to write machine-readable benchmark JSON")
    args = parser.parse_args()

    root = os.path.abspath(args.root)
    ext = ".exe" if os.name == "nt" else ""
    vss_prod = os.path.abspath(args.vss_prod or os.path.join(root, "vss", f"vss{ext}"))
    vss_test = os.path.abspath(args.vss_test or os.path.join(root, "vss", f"vss_durable_test{ext}"))

    if not os.path.exists(vss_prod):
        raise SystemExit(f"Production binary not found: {vss_prod}")
    if not os.path.exists(vss_test):
        raise SystemExit(f"Durable test binary not found: {vss_test}")

    tmp_base = tempfile.mkdtemp(prefix="vss_dur_py_")
    discovered = 20
    executed = 0
    passed = 0
    failed = 0
    skipped = 0
    blocked = 0
    state = {}

    def run_scenario(sid, name, fn):
        nonlocal executed, passed, failed
        executed += 1
        try:
            if args.inject_fail == sid:
                raise RuntimeError(f"Injected harness self-test failure for {sid}")
            fn()
            passed += 1
            print(f"  [PASS] {sid} : {name}")
        except Exception as exc:
            failed += 1
            print(f"  [FAIL] {sid} : {name} -> {exc}")

    try:
        squares_vss = os.path.join(root, "examples", "durable", "squares.vss")
        hello_vss = os.path.join(root, "examples", "durable", "hello_durable.vss")
        batch_vss = os.path.join(root, "examples", "durable", "batch_processing.vss")
        recov_vss = os.path.join(root, "examples", "durable", "recovery_demo.vss")

        def d01():
            s1 = os.path.join(tmp_base, "t1")
            _, out = run_vss(vss_prod, ["run", "--json", squares_vss], s1)
            res = json.loads(out)
            if res["committed_items"] != 10000 or res["total_items"] != 10000:
                raise RuntimeError(f"count mismatch: {res}")
            db1 = os.path.join(s1, "durable.sqlite")
            verify_results_independently(db1, res["run_id"], 10000)
            state["s1"] = s1
            state["db1"] = db1
            state["rid1"] = res["run_id"]

        def d02():
            s2 = os.path.join(tmp_base, "t2")
            term = start_and_kill_at(vss_test, ["run", squares_vss], s2, 7350)
            rid = term["run_id"]
            db2 = os.path.join(s2, "durable.sqlite")
            row = invoke_sql(db2, f"SELECT COUNT(*), MIN(item_id), MAX(item_id) FROM results WHERE run_id='{rid}';")[0]
            if row != (7300, 1, 7300):
                raise RuntimeError(f"expected (7300, 1, 7300), got {row}")
            _, insp_out = run_vss(vss_prod, ["inspect", rid, "--json"], s2)
            insp = json.loads(insp_out)
            if insp["next_item"] != 7301:
                raise RuntimeError(f"expected next_item 7301, got {insp['next_item']}")
            _, res_out = run_vss(vss_prod, ["resume", rid, "--json"], s2)
            if json.loads(res_out)["committed_items"] != 10000:
                raise RuntimeError("resume failed")
            verify_results_independently(db2, rid, 10000)

        def d03():
            s3 = os.path.join(tmp_base, "t3")
            rid = start_and_kill_at(vss_test, ["run", squares_vss], s3, 50)["run_id"]
            db3 = os.path.join(s3, "durable.sqlite")
            if invoke_sql(db3, f"SELECT COUNT(*) FROM results WHERE run_id='{rid}';")[0][0] != 0:
                raise RuntimeError("partial rows survived")
            _, out = run_vss(vss_prod, ["resume", rid, "--json"], s3)
            if json.loads(out)["committed_items"] != 10000:
                raise RuntimeError("resume failed")
            verify_results_independently(db3, rid, 10000)

        def d04():
            s4 = os.path.join(tmp_base, "t4")
            rid = start_and_kill_at(vss_test, ["run", squares_vss], s4, 105)["run_id"]
            db4 = os.path.join(s4, "durable.sqlite")
            if invoke_sql(db4, f"SELECT COUNT(*) FROM results WHERE run_id='{rid}';")[0][0] != 100:
                raise RuntimeError("expected 100")
            run_vss(vss_prod, ["resume", rid, "--json"], s4)
            verify_results_independently(db4, rid, 10000)

        def d05():
            s5 = os.path.join(tmp_base, "t5")
            rid = start_and_kill_at(vss_test, ["run", squares_vss], s5, 199)["run_id"]
            db5 = os.path.join(s5, "durable.sqlite")
            if invoke_sql(db5, f"SELECT COUNT(*) FROM results WHERE run_id='{rid}';")[0][0] != 100:
                raise RuntimeError("expected 100")

        def d06():
            if "rid1" not in state:
                raise RuntimeError("Prerequisite D01 missing")
            _, out = run_vss(vss_prod, ["resume", state["rid1"], "--json"], state["s1"])
            if not json.loads(out).get("already_completed"):
                raise RuntimeError("already_completed not set")
            verify_results_independently(state["db1"], state["rid1"], 10000)

        def d07():
            if "rid1" not in state:
                raise RuntimeError("Prerequisite D01 missing")
            _, out = run_vss(vss_prod, ["resume", state["rid1"], "--json"], state["s1"])
            if not json.loads(out).get("already_completed"):
                raise RuntimeError("already_completed not set")
            verify_results_independently(state["db1"], state["rid1"], 10000)

        def d08():
            s8 = os.path.join(tmp_base, "t8")
            for sz in [0, 1, 99, 100, 101, 10037]:
                f8 = os.path.join(tmp_base, f"b_{sz}.vss")
                with open(f8, "w", encoding="ascii") as f:
                    f.write(f"durable task bjob needs ids\n    repeat each id in ids\n        emit id, id * 2\n        checkpoint every 100 items\n    finish\nfinish\nbjob(range(1, {sz}))\n")
                _, out = run_vss(vss_prod, ["run", "--json", f8], s8)
                if json.loads(out)["committed_items"] != sz:
                    raise RuntimeError(f"boundary {sz} failed")

        def d09():
            s9 = os.path.join(tmp_base, "t9")
            f9 = os.path.join(tmp_base, "mod_src.vss")
            with open(f9, "w", encoding="ascii") as f:
                f.write("durable task j9 needs ids\n    repeat each id in ids\n        emit id, id * id\n        checkpoint every 50 items\n    finish\nfinish\nj9(range(1, 500))\n")
            rid = start_and_kill_at(vss_test, ["run", f9], s9, 75)["run_id"]
            with open(f9, "w", encoding="ascii") as f:
                f.write("durable task j9 needs ids\n    repeat each id in ids\n        emit id, id * id + 1\n        checkpoint every 50 items\n    finish\nfinish\nj9(range(1, 500))\n")
            rc, _ = run_vss(vss_prod, ["resume", rid], s9, expect_fail=True)
            if rc == 0:
                raise RuntimeError("should reject changed source")

        def d10():
            s10 = os.path.join(tmp_base, "t10")
            dep_dir = os.path.join(tmp_base, "dep_proj")
            os.makedirs(dep_dir, exist_ok=True)
            dep_file = os.path.join(dep_dir, "helper_dep.vss")
            job_file = os.path.join(dep_dir, "job10.vss")
            with open(dep_file, "w", encoding="ascii") as f:
                f.write("task h needs x\n    send x\nfinish\n")
            with open(job_file, "w", encoding="ascii") as f:
                f.write("grab helper_dep\ndurable task j10 needs ids\n    repeat each id in ids\n        emit id, id * 2\n        checkpoint every 50 items\n    finish\nfinish\nj10(range(1, 300))\n")
            rid = start_and_kill_at(vss_test, ["run", job_file], s10, 75, cwd=dep_dir)["run_id"]
            with open(dep_file, "w", encoding="ascii") as f:
                f.write("task h needs x\n    send x + 1\nfinish\n")
            rc, _ = run_vss(vss_prod, ["resume", rid], s10, cwd=dep_dir, expect_fail=True)
            if rc == 0:
                raise RuntimeError("should reject changed dependency")

        def d11():
            s11 = os.path.join(tmp_base, "t11")
            f11 = os.path.join(tmp_base, "in_chg.vss")
            with open(f11, "w", encoding="ascii") as f:
                f.write("durable task j11 needs ids\n    repeat each id in ids\n        emit id, id\n        checkpoint every 50 items\n    finish\nfinish\nj11(range(1, 300))\n")
            rid = start_and_kill_at(vss_test, ["run", f11], s11, 75)["run_id"]
            with open(f11, "w", encoding="ascii") as f:
                f.write("durable task j11 needs ids\n    repeat each id in ids\n        emit id, id\n        checkpoint every 50 items\n    finish\nfinish\nj11(range(1, 400))\n")
            rc, _ = run_vss(vss_prod, ["resume", rid], s11, expect_fail=True)
            if rc == 0:
                raise RuntimeError("should reject changed input")

        def d12():
            s12 = os.path.join(tmp_base, "t12")
            f12 = os.path.join(tmp_base, "conc.vss")
            with open(f12, "w", encoding="ascii") as f:
                f.write("durable task j12 needs ids\n    repeat each id in ids\n        emit id, id\n        checkpoint every 100 items\n    finish\nfinish\nj12(range(1, 500))\n")
            rid = start_and_kill_at(vss_test, ["run", f12], s12, 150)["run_id"]
            env = os.environ.copy()
            env["VSS_STATE_DIR"] = s12
            env["VSS_DURABLE_PAUSE_AT_ITEM"] = "250"
            p12 = subprocess.Popen([vss_test, "resume", rid], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            assert p12.stdout is not None
            for line in p12.stdout:
                if "DURABLE_TEST_BREAKPOINT_AT_250" in line:
                    break
            rc, _ = run_vss(vss_prod, ["resume", rid], s12, expect_fail=True)
            kill_worker_confirmed(p12, 250)
            if rc == 0:
                raise RuntimeError("simultaneous second resume should have been rejected")

        def d13():
            s13 = os.path.join(tmp_base, "t13")
            rc, _ = run_vss(vss_prod, ["run", hello_vss], s13, expect_fail=True, extra_env={"VSS_SQLITE_LIB": "nonexistent_sqlite3_17.so"})
            if rc == 0:
                raise RuntimeError("should fail when explicit VSS_SQLITE_LIB override is invalid")

        def d14():
            bad_state = os.path.join(tmp_base, "not_a_dir_file")
            with open(bad_state, "w", encoding="ascii") as f:
                f.write("blocker")
            rc, _ = run_vss(vss_prod, ["run", hello_vss], bad_state, expect_fail=True)
            if rc == 0:
                raise RuntimeError("should fail on unwritable state path")

        def d15():
            s15 = os.path.join(tmp_base, "t15")
            rc, out = run_vss(vss_test, ["run", squares_vss], s15, expect_fail=True, extra_env={"VSS_DURABLE_FAIL_COMMIT_AT": "250"})
            if rc == 0:
                raise RuntimeError("injected commit failure should exit non-zero")
            rid = None
            for line in out.splitlines():
                if line.startswith("Run ID:"):
                    rid = line.split(":", 1)[1].strip()
                    break
            if not rid:
                raise RuntimeError("missing Run ID")
            db15 = os.path.join(s15, "durable.sqlite")
            if invoke_sql(db15, f"SELECT COUNT(*) FROM results WHERE run_id='{rid}';")[0][0] != 200:
                raise RuntimeError("progress falsely advanced")

        def d16():
            s16 = os.path.join(tmp_base, "t16")
            _, out = run_vss(vss_prod, ["run", "--json", hello_vss], s16)
            rid = json.loads(out)["run_id"]
            db16 = os.path.join(s16, "durable.sqlite")
            exec_sql(db16, f"UPDATE runs SET status='RUNNING', checkpoint_format_version=999 WHERE run_id='{rid}';")
            rc, _ = run_vss(vss_prod, ["resume", rid], s16, expect_fail=True)
            if rc == 0:
                raise RuntimeError("should reject incompatible checkpoint format")

        def d17():
            s17 = os.path.join(tmp_base, "t17")
            ext_cwd = os.path.join(tmp_base, "ext_cwd")
            os.makedirs(ext_cwd, exist_ok=True)
            rid = start_and_kill_at(vss_test, ["run", hello_vss], s17, 7, cwd=ext_cwd)["run_id"]
            _, out = run_vss(vss_prod, ["resume", rid, "--json"], s17, cwd=root)
            if json.loads(out)["committed_items"] != 20:
                raise RuntimeError("cross-directory resume failed")

        def d18():
            s18 = os.path.join(tmp_base, "t18")
            f18 = os.path.join(tmp_base, "ext_op.vss")
            with open(f18, "w", encoding="ascii") as f:
                f.write("durable task bad_ext needs ids\n    repeat each id in ids\n        send_email(id)\n        emit id, id\n        checkpoint every 10 items\n    finish\nfinish\nbad_ext(range(1, 50))\n")
            rc, out = run_vss(vss_prod, ["run", f18], s18, expect_fail=True)
            if rc == 0 or "R1001" not in out:
                raise RuntimeError(f"expected R1001 rejection, got: {out}")

        def d19():
            run_vss(vss_prod, ["run", os.path.join(root, "tests", "core_test.vss")], os.path.join(tmp_base, "t19"), cwd=root)

        def d20():
            s20 = os.path.join(tmp_base, "t20")
            _, out_a = run_vss(vss_prod, ["run", "--json", batch_vss], s20)
            _, out_b = run_vss(vss_prod, ["run", "--json", recov_vss], s20)
            if json.loads(out_a)["committed_items"] != 5000 or json.loads(out_b)["committed_items"] != 1000:
                raise RuntimeError("committed count mismatch")

        scenarios = [
            ("D01", "Clean 10,000-item run", d01),
            ("D02", "Kill at 7,350 -> 7,300 committed -> resume 7,301 -> 10,000", d02),
            ("D03", "Terminate before first checkpoint -> 0 partial -> resume to 10,000", d03),
            ("D04", "Terminate right after commit -> resume from 101", d04),
            ("D05", "Terminate during uncommitted batch -> no partial batch", d05),
            ("D06", "Resume completed job performs zero duplicate work", d06),
            ("D07", "Double-resume completed job remains idempotent", d07),
            ("D08", "Boundary sizes 0, 1, 99, 100, 101, 10037", d08),
            ("D09", "Changed source code rejected on resume", d09),
            ("D10", "Changed dependency rejected on resume", d10),
            ("D11", "Changed input identity rejected on resume", d11),
            ("D12", "Simultaneous second resume rejected via OS lock", d12),
            ("D13", "Real SQLite unavailable fails cleanly (no mock fallback)", d13),
            ("D14", "Unwritable state directory fails cleanly", d14),
            ("D15", "Commit failure does not advance progress", d15),
            ("D16", "Incompatible checkpoint format rejected cleanly", d16),
            ("D17", "Launch & resume across different working directories", d17),
            ("D18", "Unsupported external operation rejected with R1001", d18),
            ("D19", "Ordinary non-durable VSS program preserved", d19),
            ("D20", "General deterministic computations (batch_processing & recovery_demo)", d20),
        ]
        for sid, sname, sfn in scenarios:
            run_scenario(sid, sname, sfn)

        print("\nDurable Acceptance Summary:")
        print(f"  Discovered : {discovered}")
        print(f"  Executed   : {executed}")
        print(f"  Passed     : {passed}")
        print(f"  Failed     : {failed}")
        print(f"  Skipped    : {skipped}")
        print(f"  Blocked    : {blocked}")

        if (passed + failed + skipped + blocked) != executed or executed != discovered or failed > 0 or skipped > 0 or blocked > 0:
            raise SystemExit(1)

        if args.stress_10k or args.stress_1m:
            total_rec = 1000000 if args.stress_1m else 10000
            batch_sz = 5000 if args.stress_1m else 100
            kills_target = 100 if args.stress_1m else 10
            stress_dir = os.path.join(tmp_base, "stress")
            stress_vss = os.path.join(tmp_base, "stress_job.vss")
            with open(stress_vss, "w", encoding="ascii") as f:
                f.write(
                    f"durable task stress_sq needs ids\n"
                    f"    repeat each id in ids\n"
                    f"        emit id, id * id\n"
                    f"        checkpoint every {batch_sz} items\n"
                    f"    finish\nfinish\n"
                    f"stress_sq(range(1, {total_rec}))\n"
                )
            rng = random.Random(20261220)
            t0 = time.perf_counter()
            terminations = []

            pause_first = rng.randint(1, min(batch_sz * 2, total_rec - 1))
            term0 = start_and_kill_at(vss_test, ["run", stress_vss], stress_dir, pause_first)
            term0["kill_index"] = 1
            terminations.append(term0)
            rid = term0["run_id"]
            db_path = os.path.join(stress_dir, "durable.sqlite")

            while len(terminations) < kills_target:
                committed = invoke_sql(db_path, f"SELECT committed_items FROM runs WHERE run_id='{rid}';")[0][0]
                if committed >= total_rec:
                    raise RuntimeError(
                        f"Job completed prematurely at {len(terminations)}/{kills_target} kills (committed={committed})"
                    )
                rem = total_rec - committed
                if rem <= 1:
                    raise RuntimeError(
                        f"Insufficient remaining items ({rem}) to schedule {kills_target - len(terminations)} more forced kills"
                    )
                offset = rng.randint(1, max(1, min(batch_sz * 2, rem - 1)))
                next_pause = min(total_rec - 1, committed + offset)
                term = start_and_kill_at(vss_test, ["resume", rid], stress_dir, next_pause)
                term["kill_index"] = len(terminations) + 1
                terminations.append(term)

            if len(terminations) != kills_target:
                raise RuntimeError(f"Confirmed terminations {len(terminations)} != required {kills_target}")

            t_res0 = time.perf_counter()
            fin_rc, fin_out = run_vss(vss_prod, ["resume", rid, "--json"], stress_dir)
            t_res_ms = (time.perf_counter() - t_res0) * 1000.0
            total_sec = time.perf_counter() - t0
            fin = json.loads(fin_out)
            if fin_rc != 0 or fin.get("committed_items") != total_rec:
                raise RuntimeError(f"Final resume verification failed: rc={fin_rc}, json={fin}")

            ver = verify_results_independently(db_path, rid, total_rec)
            evidence = {
                "run_id": rid,
                "platform": sys.platform,
                "total_records": total_rec,
                "batch_size": batch_sz,
                "required_interruptions": kills_target,
                "confirmed_interruptions": len(terminations),
                "total_time_sec": round(total_sec, 3),
                "final_resume_ms": round(t_res_ms, 2),
                "final_worker_exit_code": fin_rc,
                "verification": ver,
                "terminations": terminations,
            }
            if args.evidence_json:
                os.makedirs(os.path.dirname(os.path.abspath(args.evidence_json)), exist_ok=True)
                with open(args.evidence_json, "w", encoding="utf-8") as ef:
                    json.dump(evidence, ef, indent=2)

            print(f"\n=== PORTABLE {total_rec}-RECORD / {len(terminations)}-CONFIRMED-INTERRUPTION STRESS TEST PASSED ===")
            print(
                f"Total records: {ver['total_rows']} | Distinct IDs: {ver['distinct_ids']} | Range: {ver['min_id']}..{ver['max_id']} | "
                f"Missing: {ver['missing_ids']} | Duplicates: {ver['duplicate_ids']} | Malformed: {ver['malformed_results']} | "
                f"Incorrect: {ver['incorrect_results']} | Persisted status: {ver['persisted_status']} | Committed: {ver['persisted_committed_items']} | "
                f"Confirmed kills: {len(terminations)}/{kills_target} | Total time: {total_sec:.2f} s | Final resume: {t_res_ms:.2f} ms"
            )

    finally:
        shutil.rmtree(tmp_base, ignore_errors=True)


if __name__ == "__main__":
    main()
