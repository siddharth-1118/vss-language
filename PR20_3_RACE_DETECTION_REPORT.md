# PR #20.3 — Race Detection & Concurrent Stress Report

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`)

---

## 1. Concurrent Stress Tests Added (`tests/c_gc_stress_tests.c`)

1. **`test_multithreaded_independent_gc` (4 OS threads x 100 iterations):**
   - Each thread creates self-referential lists, self-referential maps, and bound-native cycles (`vss_value_new_bound_native`), releases external handles, and calls `vss_gc_collect()` concurrently, asserting `collected >= 3` on every iteration.
2. **`test_multithreaded_independent_vm` (4 OS threads x 5 full VM runs each):**
   - Each thread serializes `vss_env_new` + `vss_register_builtins` + `vss_parse_program` + `vss_compile_program` under a mutex, then runs `vss_vm_run`, `vss_function_release`, `vss_env_release`, and `vss_gc_collect` **concurrently** without locking.
   - Each VM run executes higher-order list `.map(...)` callbacks, `.join(",")`, creates a self-referential list (`put c.push into c`) and self-referential map (`set m field "self" becomes m`), and asserts `freed >= 3` after `vss_env_release(env)`.

---

## 2. Local Execution Results

- **Windows MSVC (`/O2 /W3`):**
  - `test_multithreaded_independent_gc (4 threads x 100 cycles)`: **PASS**
  - `test_multithreaded_independent_vm (4 threads x 5 VM runs)`: **PASS**
- **Linux GCC 11.4.0 (`-std=c99 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror`, `ASAN_OPTIONS=detect_leaks=0`):**
  - `test_multithreaded_independent_gc (4 threads x 100 cycles)`: **PASS** (0 ASan/UBSan errors)
  - `test_multithreaded_independent_vm (4 threads x 5 VM runs)`: **PASS** (0 ASan/UBSan errors)

---

## 3. ThreadSanitizer (`-fsanitize=thread`) Status

- **WSL2 limitation:** Under WSL2 (`Ubuntu-22.04`), ThreadSanitizer (`-fsanitize=thread`) fails at process startup with `FATAL: ThreadSanitizer: unexpected memory mapping` due to WSL2 kernel ASLR layout. Per audit rules, WSL2 TSan failure is not counted as a race audit.
- **Native Linux GitHub Actions CI (`ubuntu-latest`, Run `49710133538`):** Built and executed `c_gc_tsan` (`clang -std=c99 -O1 -g -fsanitize=thread -Wall -Wextra -Werror -Iinclude ../tests/c_gc_stress_tests.c $CORE -o ../c_gc_tsan -lm -lpthread && ./c_gc_tsan`). **PASS** — zero data races or ThreadSanitizer warnings across `test_multithreaded_independent_gc` (4 threads x 100 cycles) and `test_multithreaded_independent_vm` (4 threads x 5 VM runs).
