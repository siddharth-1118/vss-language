#!/usr/bin/env python3
"""End-to-end verification of VSS LSP server, REPL error recovery, and CLI test runner."""

import json
import os
import subprocess
import sys
import tempfile


def send_lsp(proc, obj):
    body = json.dumps(obj).encode("utf-8")
    header = f"Content-Length: {len(body)}\r\n\r\n".encode("ascii")
    proc.stdin.write(header + body)
    proc.stdin.flush()


def decode_lsp_stream(raw: bytes):
    msgs = []
    idx = 0
    while idx < len(raw):
        hdr_end = raw.find(b"\r\n\r\n", idx)
        if hdr_end == -1:
            break
        hdr = raw[idx:hdr_end].decode("ascii")
        clen = 0
        for line in hdr.split("\r\n"):
            if line.lower().startswith("content-length:"):
                clen = int(line.split(":", 1)[1].strip())
        start = hdr_end + 4
        msgs.append(json.loads(raw[start : start + clen].decode("utf-8")))
        idx = start + clen
    return msgs


def test_repl_recovery_and_commands(vss_bin: str):
    with tempfile.TemporaryDirectory() as tmpdir:
        lib_path = os.path.join(tmpdir, "helper.vss").replace("\\", "/")
        with open(lib_path, "w", encoding="utf-8") as f:
            f.write("task triple needs n\n    send n * 3\nfinish\n")

        repl_script = "\n".join([
            "1 / 0",
            "10 % 0",
            "make x becomes 10",
            "x * 5",
            "10 / (x - 10)",
            "undefined_symbol",
            "keep PI becomes 3.14",
            "PI becomes 9",
            ".vars",
            f".load {lib_path}",
            "triple(7)",
            "shape Point",
            "    field x",
            "    field y",
            "finish",
            "make pt becomes Point { x: 2, y: 5 }",
            "pt.x + pt.y",
            ".clear",
            ".vars",
            ".exit",
        ]) + "\n"

        res = subprocess.run([vss_bin, "repl"], input=repl_script, text=True, capture_output=True)
        assert res.returncode == 0, (res.returncode, res.stdout, res.stderr)
        assert res.stderr.count("Division by zero") >= 2, res.stderr
        assert "Modulo by zero" in res.stderr, res.stderr
        assert "Undefined variable 'undefined_symbol'" in res.stderr, res.stderr
        assert "Cannot reassign to 'PI'" in res.stderr, res.stderr
        assert "50" in res.stdout, res.stdout
        assert "[const] PI = 3.14" in res.stdout, res.stdout
        assert "21" in res.stdout, res.stdout
        assert "7" in res.stdout, res.stdout
        assert "Session cleared" in res.stdout, res.stdout
        assert "(no user variables defined)" in res.stdout, res.stdout
    print("[PASS] REPL error recovery, .vars, .load, shape multiline, .clear")


def test_lsp_protocol(vss_bin: str):
    uri = r"file:///C:\projects\demo\app.vss"
    bad_syntax = 'make a becomes 10\nsay "ok"\nwhen a above\nfinish\n'
    bad_semantic = 'make a becomes 10\nsay "ok"\nmake b: number becomes "oops"\n'
    good_doc = "\n".join([
        "keep PI becomes 3.14",
        "task sum_vals needs a, b",
        "    send a + b",
        "finish",
        "object Box",
        "    field width",
        "    task area needs",
        "        send mine.width * mine.width",
        "    finish",
        "finish",
        "choices Color",
        "    Red",
        "    Green",
        "finish",
        "make res becomes sum_vals(2, 3)",
        "",
    ])

    lsp = subprocess.Popen(
        [vss_bin, "lsp"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )

    send_lsp(lsp, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
    send_lsp(lsp, {"jsonrpc": "2.0", "method": "initialized", "params": {}})
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didOpen",
        "params": {"textDocument": {"uri": uri, "languageId": "vss", "version": 1, "text": bad_syntax}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didChange",
        "params": {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": bad_semantic}]},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didChange",
        "params": {"textDocument": {"uri": uri, "version": 3}, "contentChanges": [{"text": good_doc}]},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": "sym-req",
        "method": "textDocument/documentSymbol",
        "params": {"textDocument": {"uri": uri}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": 2,
        "method": "textDocument/hover",
        "params": {"textDocument": {"uri": uri}, "position": {"line": 14, "character": 18}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": 3,
        "method": "textDocument/hover",
        "params": {"textDocument": {"uri": uri}, "position": {"line": 0, "character": 1}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": 4,
        "method": "textDocument/definition",
        "params": {"textDocument": {"uri": uri}, "position": {"line": 14, "character": 18}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": 5,
        "method": "textDocument/completion",
        "params": {"textDocument": {"uri": uri}, "position": {"line": 14, "character": 0}},
    })
    send_lsp(lsp, {"jsonrpc": "2.0", "id": 6, "method": "custom/unknown", "params": {}})
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didClose",
        "params": {"textDocument": {"uri": uri}},
    })
    send_lsp(lsp, {"jsonrpc": "2.0", "id": 7, "method": "shutdown", "params": {}})
    send_lsp(lsp, {"jsonrpc": "2.0", "method": "exit"})
    lsp.stdin.close()

    stdout = lsp.stdout.read()
    stderr = lsp.stderr.read()
    rc = lsp.wait()
    assert rc == 0, (rc, stderr)
    assert stderr == b"", f"Unexpected LSP stderr: {stderr!r}"

    msgs = decode_lsp_stream(stdout)
    assert len(msgs) == 12, (len(msgs), msgs)

    init_caps = msgs[0]["result"]["capabilities"]
    assert init_caps["hoverProvider"] is True
    assert init_caps["definitionProvider"] is True
    assert init_caps["documentSymbolProvider"] is True

    # Syntax diagnostic on line 2 (0-based)
    syn_diags = msgs[1]["params"]["diagnostics"]
    assert len(syn_diags) >= 1, msgs[1]
    assert syn_diags[0]["range"]["start"]["line"] >= 2, syn_diags[0]
    assert msgs[1]["params"]["uri"] == uri

    # Semantic diagnostic on line 2 (0-based)
    sem_diags = msgs[2]["params"]["diagnostics"]
    assert len(sem_diags) == 1, msgs[2]
    assert sem_diags[0]["range"]["start"]["line"] == 2, sem_diags[0]
    assert "Type mismatch" in sem_diags[0]["message"], sem_diags[0]

    # Clean document clears diagnostics
    assert msgs[3]["params"]["diagnostics"] == [], msgs[3]

    # String ID & documentSymbol hierarchy
    assert msgs[4]["id"] == "sym-req", msgs[4]
    syms = msgs[4]["result"]
    assert [s["name"] for s in syms] == ["PI", "sum_vals", "Box", "Color", "res"], syms
    assert [c["name"] for c in syms[2]["children"]] == ["width", "area"], syms[2]
    assert [c["name"] for c in syms[3]["children"]] == ["Red", "Green"], syms[3]

    # Hover on user task 'sum_vals' and keyword 'keep'
    assert "task sum_vals(a, b)" in msgs[5]["result"]["contents"]["value"], msgs[5]
    assert "immutable constant" in msgs[6]["result"]["contents"]["value"], msgs[6]

    # Definition of 'sum_vals' jumps to line 1 (0-based)
    assert msgs[7]["result"]["uri"] == uri, msgs[7]
    assert msgs[7]["result"]["range"]["start"]["line"] == 1, msgs[7]

    # Completion includes document symbols + keywords + builtins
    labels = {item["label"] for item in msgs[8]["result"]}
    assert {"PI", "sum_vals", "Box", "Color", "res", "async_gather", "portion"}.issubset(labels)

    # Unknown method returns MethodNotFound (-32601)
    assert msgs[9]["error"]["code"] == -32601, msgs[9]

    # didClose clears diagnostics, shutdown returns null
    assert msgs[10]["params"]["diagnostics"] == [], msgs[10]
    assert msgs[11]["id"] == 7 and msgs[11]["result"] is None, msgs[11]
    print("[PASS] LSP JSON-RPC protocol (diagnostics, documentSymbol, hover, definition, completion)")


def test_cli_test_runner(vss_bin: str):
    with tempfile.TemporaryDirectory() as tmpdir:
        p1 = os.path.join(tmpdir, "alpha_test.vss")
        p2 = os.path.join(tmpdir, "beta_test.vss")
        p3 = os.path.join(tmpdir, "fail_test.vss")
        with open(p1, "w", encoding="utf-8") as f:
            f.write('say "alpha ok"\n')
        with open(p2, "w", encoding="utf-8") as f:
            f.write('say "beta ok"\n')

        r_all = subprocess.run([vss_bin, "test", tmpdir], text=True, capture_output=True)
        assert r_all.returncode == 0, (r_all.returncode, r_all.stdout, r_all.stderr)
        assert "Results: 2 passed, 0 failed" in r_all.stdout, r_all.stdout

        r_filt = subprocess.run([vss_bin, "test", tmpdir, "--filter", "alpha"], text=True, capture_output=True)
        assert r_filt.returncode == 0, (r_filt.returncode, r_filt.stdout, r_filt.stderr)
        assert "Results: 1 passed, 0 failed" in r_filt.stdout, r_filt.stdout

        r_filt_eq = subprocess.run([vss_bin, "test", tmpdir, "--filter=beta"], text=True, capture_output=True)
        assert r_filt_eq.returncode == 0, (r_filt_eq.returncode, r_filt_eq.stdout, r_filt_eq.stderr)
        assert "Results: 1 passed, 0 failed" in r_filt_eq.stdout, r_filt_eq.stdout

        r_single = subprocess.run([vss_bin, "test", p1], text=True, capture_output=True)
        assert r_single.returncode == 0, (r_single.returncode, r_single.stdout, r_single.stderr)
        assert "Results: 1 passed, 0 failed" in r_single.stdout, r_single.stdout

        with open(p3, "w", encoding="utf-8") as f:
            f.write('raise "intentional failure"\n')
        r_fail = subprocess.run([vss_bin, "test", tmpdir], text=True, capture_output=True)
        assert r_fail.returncode != 0, (r_fail.returncode, r_fail.stdout, r_fail.stderr)
        assert "Results: 2 passed, 1 failed" in r_fail.stdout, r_fail.stdout
    print("[PASS] vss test runner (directory discovery, --filter, single-file, non-zero fail exit)")


def test_lsp_systems_and_multidiag(vss_bin: str):
    uri = "file:///tmp/systems_and_grab.vss"
    multi_sem = 'make a: number becomes "x"\nmake b: boolean becomes 42\n'
    sys_bad = "profile systems\ntask add_nums(a: i64, b: i64) -> i64\n    send yes\nfinish\n"
    grab_doc = 'grab "v1/cfg" as cfg1\nmake val becomes 1\n'

    lsp = subprocess.Popen(
        [vss_bin, "lsp"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    send_lsp(lsp, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
    send_lsp(lsp, {"jsonrpc": "2.0", "method": "initialized", "params": {}})
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didOpen",
        "params": {"textDocument": {"uri": uri, "languageId": "vss", "version": 1, "text": multi_sem}},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didChange",
        "params": {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": sys_bad}]},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "method": "textDocument/didChange",
        "params": {"textDocument": {"uri": uri, "version": 3}, "contentChanges": [{"text": grab_doc}]},
    })
    send_lsp(lsp, {
        "jsonrpc": "2.0",
        "id": 2,
        "method": "textDocument/documentSymbol",
        "params": {"textDocument": {"uri": uri}},
    })
    send_lsp(lsp, {"jsonrpc": "2.0", "id": 3, "method": "shutdown", "params": {}})
    send_lsp(lsp, {"jsonrpc": "2.0", "method": "exit"})
    lsp.stdin.close()

    stdout = lsp.stdout.read()
    stderr = lsp.stderr.read()
    rc = lsp.wait()
    assert rc == 0, (rc, stderr)
    assert stderr == b"", f"Unexpected LSP stderr: {stderr!r}"

    msgs = decode_lsp_stream(stdout)
    assert len(msgs) == 6, (len(msgs), msgs)

    # Multi-diagnostic semantic reporting
    assert len(msgs[1]["params"]["diagnostics"]) == 2, msgs[1]

    # Systems profile diagnostics
    sys_diags = msgs[2]["params"]["diagnostics"]
    assert len(sys_diags) >= 1, msgs[2]
    assert "[E0" in sys_diags[0]["message"], sys_diags[0]

    # Clean document + grab alias symbol
    assert msgs[3]["params"]["diagnostics"] == [], msgs[3]
    syms = msgs[4]["result"]
    assert [s["name"] for s in syms] == ["cfg1", "val"], syms
    assert msgs[5]["result"] is None, msgs[5]
    print("[PASS] LSP multi-diagnostics, Systems profile diagnostics, and grab alias symbols")


def main():
    vss_bin = sys.argv[1] if len(sys.argv) > 1 else ("./vss/vss.exe" if os.name == "nt" else "./vss/vss")
    vss_bin = os.path.abspath(vss_bin)
    test_repl_recovery_and_commands(vss_bin)
    test_lsp_protocol(vss_bin)
    test_lsp_systems_and_multidiag(vss_bin)
    test_cli_test_runner(vss_bin)
    print("ALL_LSP_REPL_CLI_TESTS_PASSED")


if __name__ == "__main__":
    main()
