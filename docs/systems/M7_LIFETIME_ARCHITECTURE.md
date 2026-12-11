# M7 Lifetime Analysis Architecture (NLL, Explicit `'a`, Drop-Check)

**Document Status:** Milestone M7 Architecture Specification  
**Modules Updated:**
- Lexer & Parser: `vss/include/token.h`, `vss/src/token.c`, `vss/src/lexer.c`, `vss/include/ast.h`, `vss/src/ast.c`, `vss/src/parser.c`
- Type System & Lifetimes: `vss/include/systems/type.h`, `vss/src/systems/type.c`, `vss/include/systems/type_check.h`, `vss/src/systems/type_check.c`
- MIR & Outlives Propagation: `vss/include/systems/mir.h`, `vss/src/systems/mir.c`, `vss/src/systems/mir_builder.c`
- NLL, Drop-Check & Dynamic Bitsets: `vss/include/systems/borrow.h`, `vss/src/systems/borrow.c`

---

## 1. Non-Lexical Lifetimes (NLL)

- `compute_nll_liveness()` runs a backward fixed-point liveness pass over `VSS_MirCfg` in reverse RPO order, recording exact post-statement (`stmt_live_after[bb][i]`) and post-terminator (`term_live_after[bb]`) live local bitsets.
- `transfer_borrow_block()` kills provenance at block entry (`live_in[bb]`) and immediately after each statement (`stmt_live_after[bb][i]`) and terminator (`term_live_after[bb]`).
- Borrows expire at their **last CFG use** rather than lexical `STORAGE_DEAD`, enabling same-block reuse, branch-sensitive expiration, loop-local borrows, and early owner `DROP`.

---

## 2. Explicit `'a` Lifetime Parameters & `where 'b: 'a`

- Lexer introduces `VSS_TOKEN_LIFETIME` (`'a`, `'b`, `'static`) without affecting any VSS Standard syntax.
- `task foo['a, 'b](...) -> ... where 'b: 'a` and `shape Holder['a]` declare named region IDs (`VSS_REGION_PARAM_BASE = 2+`, `'static = 1`).
- Undeclared lifetimes emit `E0322`. Return provenance violating outlives constraints emits `E0323`.
- Call sites (`VSS_MIR_TERM_CALL`) propagate argument provenance selectively to returned references based on matching or outliving region IDs, freeing unrelated borrowed arguments immediately.

---

## 3. Drop-Check Soundness (`dropck`), Reborrowing & Dynamic Bitsets

- `vss_sys_type_requires_dropck()` detects `shape` types that define `task drop(mine: edit Self)` (or contain dropck fields) AND contain references.
- Backward NLL liveness treats `STMT_DROP(place)` as a use **only** when `vss_sys_type_requires_dropck()` holds—preserving early NLL expiration for plain `view`/`edit` and trivial structs while keeping loans live until `DROP` for custom destructors.
- Multi-hop reborrows (`view *r1`, `edit *r1`) inherit parent provenance transitively and enforce `E0310`/`E0314` against parent/owner mutations while active.
- Fixed 64-loan bitmasks are replaced with dynamically sized `uint64_t` bitsets (`words_for_bits(loan_count)`), removing the per-function 64-borrow cap.
