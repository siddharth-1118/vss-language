# VSS Recovery Safety (`R1001`)

Before any durable run starts or resumes, `vss_durable_check_effects()` performs a conservative, transitive AST walk over the `durable task` and all reachable local `task` callees (with cycle detection):

| Effect Class | Meaning | Allowed in M1 Durable Task? |
|---|---|---|
| `PURE` | Deterministic arithmetic, comparisons, boolean logic, locals, `when`, `repeat`, `during`, `send`, safe pure builtins | **Yes** |
| `TRANSACTIONAL` | `emit` and `checkpoint` statements | **Yes** |
| `EXTERNAL` | Network, HTTP, filesystem writes, DB builtins, FFI, process/thread/socket/time/random, `say`, `grab` | **No** (`R1001`) |
| `UNKNOWN` | Indirect/dynamic calls, unresolved callees, unsupported AST nodes | **No** (`R1001`) |

Unsupported operations fail before execution with `R1001` so they cannot create unrecoverable side effects.
