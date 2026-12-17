# M5 MIR Architecture & CFG Design

**Document Status:** Milestone M5 Architecture Specification  
**Modules Implemented:**
- `vss/include/systems/mir.h`, `vss/src/systems/mir.c`
- `vss/include/systems/mir_cfg.h`, `vss/src/systems/mir_cfg.c`
- `vss/include/systems/mir_builder.h`, `vss/src/systems/mir_builder.c`

---

## 1. Pipeline Integration

```
Source (.vss) -> Lexer -> Parser -> AST -> Type Checker (M4) -> MIR Lowering -> CFG Validate -> Ownership & Move Analysis -> Diagnostics
```

All MIR structures are owned by `VSS_MirProgram` / `VSS_MirFunction` and freed deterministically by `vss_mir_program_free()`, with zero global mutable state.

---

## 2. Typed MIR Representation

- **Functions (`VSS_MirFunction`):** One per `task` plus `__main__` for top-level statements, holding `locals[]`, `blocks[]`, `entry_bb`, `return_local`, and source `(line, col)`.
- **Locals (`VSS_MirLocal`):** `_0 .. _N` with `VSS_SysType *type`, `is_mutable`, `is_param`, `is_temp`, `scope_depth`, and declaration `(line, col)`.
- **Places & Projections (`VSS_MirPlace`):** Base `local` + projection chain (`FIELD`, `INDEX`) ready for M6 place-disjoint borrow checking.
- **Operands (`VSS_MirOperand`):** Explicit `COPY(place)`, `MOVE(place)`, or `CONST(type, value)` chosen by `vss_sys_type_is_copy(type)`.
- **Statements (`VSS_MirStmt`):** `ASSIGN(dest, rvalue)`, `STORAGE_LIVE(local)`, `STORAGE_DEAD(local)`, `DROP(place)`, `NOP`.
- **Terminators (`VSS_MirTerminator`):** `GOTO(target)`, `SWITCH_BOOL(cond, true_bb, false_bb)`, `CALL(callee, args, dest, next_bb)`, `RETURN(val)`, `UNREACHABLE`.

---

## 3. CFG Construction Examples

### Conditional (`when cond ... otherwise ... finish`)
```
bb0: [cond_tmp = ...] -> switchBool(cond_tmp) [yes: bb1, no: bb2]
bb1 (then): ... -> goto bb3
bb2 (else): ... -> goto bb3
bb3 (join): ...
```

### Loop (`during cond ... finish`)
```
bb0: ... -> goto bb1
bb1 (header): [cond_tmp = ...] -> switchBool(cond_tmp) [yes: bb2, no: bb3]
bb2 (body):   ... -> goto bb1   (back-edge; leave -> goto bb3, skip -> goto bb1)
bb3 (exit):   ...
```

---

## 4. Future M6–M10 Integration Points

1. **M6 Borrow Checking:** Add `VSS_MIR_RVAL_BORROW(view | edit, place)` and `VSS_MirProjection::DEREF`; reuse `VSS_MirCfg` RPO dataflow solver.
2. **M7 Lifetimes (NLL):** Compute liveness over `VSS_MirBasicBlock` statements and solve region constraints against `StorageLive`/`StorageDead`.
3. **M9/M10 Native Codegen:** Lower `VSS_MirFunction` basic blocks directly to Cranelift SSA IR.
