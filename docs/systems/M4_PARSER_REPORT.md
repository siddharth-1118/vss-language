# M4 Minimal Parser Extensions Report

**Document Status:** Milestone M4 Parser Changes  
**Files Modified:** `vss/include/token.h`, `vss/src/token.c`, `vss/src/lexer.c`, `vss/include/ast.h`, `vss/src/ast.c`, `vss/src/parser.c`

---

## 1. Summary of Minimal Parser & AST Changes

1. **Semicolon Token (`VSS_TOKEN_SEMICOLON`):** Added `;` to `lexer.c`/`token.h`/`token.c` for `[T; N]` array type annotations.
2. **Numeric Literal Distinction:** Added `bool is_float_literal` on `VSS_Expr` set in `parser.c` by inspecting the raw number token for `.` or `e`/`E` (excluding `0x`/`0b`/`0o`), leaving `expr->as.number` untouched for VSS Standard.
3. **Recursive Type Annotation Parser (`parse_type_annotation`):** Parses primitives, `Empty`, generic applications (`Option[i64]`, `Result[Text, Error]`, `Option[Option[i32]]`), arrays (`[i32; 5]`), and tuples (`(i32, Bool)`).
4. **Function Signatures (`VSS_STMT_TASK`):** Added `char **param_types` and `char *return_type` to `stmt->as.task`, supporting both `task f(a: T) -> R` and `task f needs a: T sends R`.
5. **Explicit Casts (`VSS_EXPR_CAST`):** Added `parse_cast()` between `parse_comparison()` and `parse_term()` using contextual `"as"`, and excluded `"as"` from space-separated call argument consumption in `parse_postfix()`.
6. **Tuple Expressions (`VSS_EXPR_TUPLE`):** Extended `VSS_TOKEN_LEFT_PAREN` in `parse_primary()` to emit `VSS_EXPR_TUPLE` when `,` follows the first expression (and `VSS_EXPR_EMPTY` for `()`).
7. **`profile systems` Header:** Consumed at the start of `vss_parse_program()` when `"profile"` is followed by `"systems"` or `"standard"`.
