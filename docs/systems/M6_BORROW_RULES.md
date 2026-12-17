# M6 Borrow Rules, Place Overlap & Diagnostics

**Document Status:** Milestone M6 Rules Specification

---

## 1. Borrowing & Aliasing Rules

| Rule | Allowed | Rejected (Diagnostic) |
|---|---|---|
| **Multiple `view`** | `make a = view x; make b = view x` | — |
| **Exclusive `edit`** | Single `make r = edit x` | Second `edit` or `view` while `edit` active (`E0311`) |
| **Mutation through ref** | `*r = val` when `r: edit T` | `*r = val` when `r: view T` (`E0312`) |
| **Immutable owner** | `view c` on `keep c` | `edit c` on `keep c` (`E0310`) |
| **Owner access while borrowed** | Direct read of `x` during `view x` | Direct write/move of `x` during `view`/`edit` (`E0314`); direct read of `x` during `edit x` (`E0314`) |
| **Borrow of invalid owner** | Borrow of `INIT` local | Borrow of `UNINIT`/`MOVED`/`MAYBE_MOVED`/`DROPPED` (`E0313`) |
| **Drop while borrowed** | `DROP(x)` after all loans expire | `DROP(x)` while any loan overlaps `x` (`E0315`) |

---

## 2. Place-Overlap Rules (`vss_borrow_places_conflict`)

1. Different base locals (`a.local != b.local`) -> **Disjoint**.
2. Same base local, one has `proj_count == 0` -> **Conflict** (`x` overlaps `x.f` and `x[i]`).
3. `FIELD` vs `FIELD`: distinct field names (`p.x` vs `p.y`) -> **Disjoint**; identical field name (`p.x` vs `p.x`) -> **Conflict**.
4. `INDEX` vs `INDEX` on the same base -> **Conservatively Conflict** (dynamic array indices may alias at runtime).

---

## 3. M6 Diagnostic Catalog

| Code | Meaning |
|---|---|
| `E0310` | Cannot borrow immutable binding or non-place as `edit` |
| `E0311` | Conflicting active borrow (with original borrow and conflict locations) |
| `E0312` | Cannot mutate through immutable `view` reference |
| `E0313` | Cannot borrow uninitialized, moved, maybe-moved, or dropped value |
| `E0314` | Cannot read, mutate, or move owner while conflicting borrow is active |
| `E0315` | Cannot drop owner while borrowed |
| `E0320` | Borrowed value does not live long enough (scope escape / local return) |
| `E0321` | Ambiguous returned reference lifetime (multiple reference parameters) |
