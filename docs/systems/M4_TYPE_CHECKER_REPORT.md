# M4 Type Checker Integration Report

**Document Status:** Milestone M4 Completion Report  
**Pipeline:** `Source (.vss) -> Lexer -> Parser -> AST -> Systems Type Checker -> Diagnostics -> Exit Code`

---

## 1. M2 Grammar -> AST -> Type Checker Mapping

| M2 Construct | AST Representation (`ast.h`) | Type Checker Behavior (`type_check.c`) |
|---|---|---|
| `profile systems` | Consumed cleanly at top of `vss_parse_program` | Detected by `vss_sys_source_has_systems_profile()` and gated in `cli.c` |
| `make` / `keep` `: Type` | `VSS_STMT_MAKE` / `VSS_STMT_KEEP` (`type_name`) | `vss_sys_resolve_type_name()` + `vss_sys_type_unify()`; local inference if omitted |
| `1` vs `1.0` | `VSS_EXPR_NUMBER` (`is_float_literal`) | `t_int_lit` (resolves `i64`) vs `t_float_lit` (resolves `f64`); no implicit int↔float |
| `Option[T]`, `Result[T, E]`, `Slice[T]` | Normalized type strings via `parse_type_annotation()` | `VSS_SYS_TYPE_GENERIC_APP` / `SLICE` with recursive nested generics & arity check (`E0245`) |
| `[T; N]` & `[a, b, c]` | `VSS_EXPR_LIST` + array type string | Homogeneous element unification + fixed length `[T; N]` |
| `(a, b)` & `(T1, T2)` | `VSS_EXPR_TUPLE` + tuple type string | Element-wise checking and unification (`VSS_SYS_TYPE_TUPLE`) |
| `expr as Type` | `VSS_EXPR_CAST` (`expr`, `target_type`) | `vss_sys_check_cast()` (`E0204` on invalid cast) |
| `task f(a: T1) -> R` / `needs ... sends ...` | `VSS_STMT_TASK` (`param_types`, `return_type`) | Registers `VSS_SYM_FN`, checks params in child scope, validates `send` (`E0207`) |
| `vss check-systems <file.vss>` | CLI command in `vss/src/cli.c` | Parses + type-checks only; never compiles bytecode or executes |

---

## 2. Subtle Type Correctness Rules Verified

- `i32 + u32` rejected (`E0203`), `"hi" + 1` rejected (`E0203`).
- `make f: f64 = 1` rejected (`E0201`), while `make f: f64 = 1.0` succeeds.
- `Option[Option[i32]] = Some(Some(5))` unifies `{integer}` through nested generic applications without premature `i64` defaulting.
- `make arr: [i32; 3] = [1, 2, 3]` and `make pair: (i32, Bool) = (7, yes)` unify literal placeholders inside composite literals.
