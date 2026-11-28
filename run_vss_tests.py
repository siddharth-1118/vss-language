from pathlib import Path
import os, shutil, subprocess, sys

project_root = Path.cwd()
tests_dir = project_root / "tests"
assert tests_dir.is_dir(), tests_dir

vss_exe = shutil.which("vss.exe")
if not vss_exe:
    vss_exe = shutil.which("vss")
assert vss_exe, "vss command not found"

vss = Path(vss_exe)
env = dict(os.environ)
env["PATH"] = str(project_root) + ";" + env.get("PATH", "")

def run_test(name):
    path = tests_dir / name
    r = subprocess.run(
        [str(vss), "run", str(path)],
        capture_output=True,
        text=True,
        env=env,
        timeout=30,
    )
    print(f"\n=== {name} ===")
    print(r.stdout, end="")
    print(r.stderr, end="")
    print("PROGRAM EXIT CODE:", r.returncode)
    return r.returncode

results = {}
for name in ["go_features_test.vss", "go_stdlib_test.vss", "packages_test.vss"]:
    results[name] = run_test(name)

print("\n=== SUMMARY ===")
for name, code in results.items():
    status = "PASS" if code == 0 else "FAIL"
    print(f"{name}: {status} (exit {code})")

failed = [name for name, code in results.items() if code != 0]
if failed:
    print("\nFAILED TESTS:", ", ".join(failed))
    sys.exit(1)
print("\nAll requested tests PASSED.")
