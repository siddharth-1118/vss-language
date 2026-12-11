# M3 Architecture: VSS Systems Static Type-System Prototype

**Document Status:** Milestone M3 Implementation Architecture  
**Modules Implemented:**
- `vss/include/systems/type.h`, `vss/src/systems/type.c`
- `vss/include/systems/type_diag.h`, `vss/src/systems/type_diag.c`
- `vss/include/systems/type_env.h`, `vss/src/systems/type_env.c`
- `vss/include/systems/type_check.h`, `vss/src/systems/type_check.c`
- Profile-gated CLI entry: `vss check-systems <file.vss>` in `vss/src/cli.c`

---

## 1. Subsystem Design & Isolation

The M3 type-system prototype is completely decoupled from `vss/src/semantic.c` and `vss/src/compiler.c`:
- **Zero Global Mutable State:** All state lives inside an explicit `VSS_SysTypeChecker` context (`VSS_TypeArena` + `VSS_TypeEnv` + `VSS_TypeDiagList`), enabling independent, leak-free compilation units.
- **Arena Memory Management (`VSS_TypeArena`):** All `VSS_SysType` nodes, interned strings, field arrays, and tuple/fn parameter arrays are allocated inside 4 KiB arena blocks and freed in a single `vss_type_arena_free()` call. Singleton primitives (`t_unit`, `t_bool`, `t_i8`..`t_f64`, `t_text`, `t_int_lit`, `t_float_lit`, `t_error`) are pre-interned once per arena.
- **VSS Standard Preservation:** Existing `vss run`, `vss build`, `vss test`, and `semantic.c` paths are untouched.

---

## 2. AST Limitations Discovered & Smallest Compatible M4 Extensions

During M3 integration against `vss/include/ast.h` and `vss/src/parser.c`, the following existing AST limitations were observed:

| Construct | Current AST Limitation | Smallest Compatible M4 Extension |
|---|---|---|
| **Float vs. Int Literals** | `VSS_EXPR_NUMBER` stores `double` only; `1.0` and `1` are indistinguishable (`(double)(int64_t)1.0 == 1.0`). | Add `bool is_float_literal` to `VSS_Expr.as.number` set in `parser.c` when token contains `.` or `e`/`E`. |
| **Typed `task` Signatures** | `VSS_Stmt.as.task` stores `char **params` without parameter types or return type. | Add optional `char **param_types` and `char *return_type` to `VSS_Stmt.as.task`. |
| **Generic Type Annotations** | `parse_statement` for `make`/`keep`/`field` consumes only a single `VSS_TOKEN_IDENTIFIER` after `:`. | Add `parse_type_annotation()` in `parser.c` producing `char *` or `VSS_TypeExpr *` for `Option[T]`, `[T; N]`, `(T1, T2)`. |
| **`as` Casts & Tuples** | No `VSS_EXPR_CAST` or `VSS_EXPR_TUPLE` node in `ast.h`. | Add `VSS_EXPR_CAST` and `VSS_EXPR_TUPLE` variants to `VSS_ExprKind`. |
| **`profile systems` Header** | `profile` is not a statement token in `parser.c`. | Recognize `profile systems` / `profile standard` as an optional first statement in `parse_program()`. |

---

## 3. Unresolved M2 Questions — Impact on Type Representation

1. **`Text` Layout (24-byte vs. SSO):** Affects codegen/ABI size in M9–M10, **not** `VSS_SYS_TYPE_TEXT` identity in M3.
2. **Integer Overflow Behavior:** Runtime/codegen semantics (`trap` vs `wrapping`); does not alter M3 static type rules.
3. **Operator-Overloading Interfaces:** In M3, `+`, `-`, `*`, `/`, `%`, comparisons are restricted to built-in numeric/char/bool types; M4+ will generalize via `Add`/`Eq`/`Ord` interface dispatch.
4. **Cross-Profile Linking:** Deferred to M12 C-ABI boundary (`extern "C"`).
