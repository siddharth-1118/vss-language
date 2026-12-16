# PR #20 — Stringification Performance & Correctness Audit

**Scope:** `vss_value_to_string()` / `vss_value_to_string_buf()` in `vss/src/value.c`.

## 1. Correctness & Cycle vs DAG Distinction
- `vss_value_to_string_buf()` maintains a stack-allocated ancestor array `const void *visited[64]` indexed by recursion `depth`.
- **Cycles:** When a `VSS_VAL_LIST` or `VSS_VAL_MAP` pointer already appears in `visited[0..depth-1]`, formatting short-circuits with `"[...]"` or `"map [ ... ]"`, preventing infinite recursion and stack overflow. Self-referential list `[cyc]` formats as `"[[...]]"`.
- **Shared DAG References:** Because `visited[depth]` is only active while descending into that node's subtree, repeated sibling references (`parent = [leaf, leaf]` where `leaf = [1, 2]`) format cleanly as `"[[1, 2], [1, 2]]"`, not `"[[1, 2], [...]]"`.
- **Depth Limit:** Nesting beyond `depth >= 64` terminates cleanly with `"[...]"`, `"map [ ... ]"`, or `"<...>"`.
- **SecretBuffer:** `SecretBuffer` always formats as `"<secret-buffer [REDACTED]>"`.
- **Allocation Failure:** `vss_strbuf_append_len()` checks `realloc` returning `NULL` and exits without dereferencing `NULL`.

## 2. Benchmark: Previous Two-Pass vs New Single-Pass `VssToStrBuf`
Measured on Windows x64 (MSVC `/O2`, `str_bench.c`):

| Workload | Old Time (ms) | Old Heap Allocs | New Time (ms) | Output Identical (`eq`) | Output Bytes |
| :--- | :---: | :---: | :---: | :---: | :---: |
| Nested list (depth 18) | `194.000` | `524,287` ($2^{19}-1$) | `0.000` (< 1 ms) | `1` (yes) | `38` |
| Flat list (5,000 numbers) | `97.000` | `10,001` | `1.000` | `1` (yes) | `28,890` |
| Map (1,000 entries) | `19.000` | `2,001` | `1.000` | `1` (yes) | `14,787` |

The previous two-pass algorithm (`strlen` pass + `strcat` pass) incurred $O(2^D)$ calls on nested containers of depth $D$ and $O(N^2)$ `strcat` scans on large flat containers. `VssToStrBuf` reduces both to $O(N)$ time and $O(\log N)$ geometric buffer reallocations.
