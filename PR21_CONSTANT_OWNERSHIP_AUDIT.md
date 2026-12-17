# PR #21 — Compiler Constant Ownership Audit

**Repository:** `siddharth-1118/vss-language`  
**Branch:** `feat/runtime-memory-lifecycle`  
**Base SHA:** `3bf684f58996fa5a324f9ec26df5c60e99869636`

---

## 1. Callers of `vss_chunk_add_constant()`

Every call site in the entire codebase was audited:

1. **`vss/src/cli.c:170-172` (`vss_deserialize_function`):**
   ```c
   VSS_Value val = vss_deserialize_value(in);
   vss_chunk_add_constant(&func->chunk, val);
   vss_value_release(val);
   ```
   Already releases the caller's temporary reference after `vss_chunk_add_constant()`.

2. **`vss/src/compiler.c:127-131` (`make_constant`):**
   ```c
   static int make_constant(VSS_Value value, int line) {
       (void)line;
       int constant = vss_chunk_add_constant(current_chunk(), value);
       return constant;
   }
   ```
   **Defect found:** `make_constant()` did NOT call `vss_value_release(value);`.
   - For `vss_value_new_string(...)` callers (35+ sites in `compiler.c`), `vss_value_new_string` returned `ref_count == 1`, `vss_chunk_add_constant` retained it to `ref_count == 2` (or `0` retains on dedup hit), and neither `make_constant()` nor the caller ever released the initial reference. When `vss_chunk_free()` later ran `vss_value_release(chunk->constants[i])`, `ref_count` dropped from `2` to `1`, leaking every compiled string constant.
   - For `vss_value_new_function(compiled_func)` callers (`compiler.c:726, 750, 799, 825`), `compiled_func` had `ref_count == 1`, `vss_value_new_function` did not increment `ref_count`, `vss_chunk_add_constant` incremented it to `2`, and those 4 callers manually called `vss_function_release(...)` (`732, 756, 800, 826`).

---

## 2. Ownership Table (Before vs. After Fix)

| Operation | Initial Owner | Ownership Transfer (Before) | Ownership Transfer (After) | Final Release |
|---|---|---|---|---|
| Constant creation (`vss_value_new_string` / `compiler_end`) | Caller (`ref_count = 1`) | Retained by chunk (`ref_count = 2`); caller leaks string ref (except 4 manual function releases) | Borrowed by `make_constant()` (`ref_count = 2` in chunk, then caller ref released -> `ref_count = 1`) | Chunk owns `ref_count = 1` |
| Constant insertion (`vss_chunk_add_constant`) | Chunk + Caller | Inserts & retains (`+1`), or dedup hit (`+0`, caller ref leaked) | Inserts & retains (`+1`), or dedup hit (`+0`); `make_constant()` always releases caller ref | Chunk owns unique entry (`ref_count = 1`) |
| Compilation failure | Compiler (`current_chunk`) | `vss_function_release(main_func)` drops `ref_count` from `2` -> `1` (leak) | `vss_function_release(main_func)` drops `ref_count` from `1` -> `0` (freed) | `vss_chunk_free()` |
| Chunk destruction (`vss_chunk_free`) | Chunk | Releases `1` ref (leaks if `ref_count == 2`) | Releases `1` ref (`ref_count` `1` -> `0`) | Freed |
| Function destruction (`vss_function_release`) | Caller / Chunk | Calls `vss_chunk_free(&func->chunk)` | Calls `vss_chunk_free(&func->chunk)` cleanly | Freed |
