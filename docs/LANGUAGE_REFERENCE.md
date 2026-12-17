# VSS Language Reference

**Very Simple Syntax (VSS)** is a C99/C11-implemented bytecode-compiled language with a stack VM, automatic reference counting, cycle-detecting garbage collection, lexical closures, OOP, exceptions, contiguous buffers, C FFI, and isolated OS worker threads.

---

## 1. Comments & Output
- `note <text>` — single-line comment.
- `say <expr>` — prints value followed by a newline.

## 2. Variables & Constants
- `make <name> becomes <expr>` — mutable variable.
- `keep <name> becomes <expr>` — immutable constant (reassignment raises a runtime error).
- `<name> becomes <expr>` — assignment.

## 3. Data Types
- **Numbers:** IEEE-754 `double` (`42`, `3.14`, `0xff`, `0b1010`, `0o755`, `1.5e-2`, `1_000`).
- **Strings:** `"hello\n"` (supports `\n`, `\t`, `\r`, `\\`, `\"`, `\xHH`, `\uXXXX`).
- **Booleans:** `yes`, `no`.
- **Empty:** `empty` (null/none).
- **Lists:** `[1, 2, 3]`, `put <val> into <list>`, `<list> item <idx>` (supports negative indices), `<list> from <start> to <stop>` (inclusive) or `portion`.
- **Maps:** `map [ "key": val ]`, `<map> field "key"`, `set <map> field "key" becomes <val>`, or `<map>.key`.
- **Buffers:** Contiguous byte arrays (`buffer.allocate(n)`).

## 4. Operators
- **Arithmetic:** `+`, `-`, `*`, `/`, `%` (`+` also concatenates strings/numbers/booleans).
- **Comparison:** `above` (`>`), `below` (`<`), `at_least` (`>=`), `at_most` (`<=`), `same_as` (`==`), `not_same_as` (`!=`), `in` (membership).
- **Logical:** `and`, `or`, `not`.
- **Length:** `size of <list|map|string|buffer>`.

## 5. Control Flow
```vss
when score at_least 90
    say "A"
orwhen score at_least 80
    say "B"
otherwise
    say "C"
finish

during i below 10
    i becomes i + 1
finish

repeat 5 times
    say "hi"
finish

repeat each item in items
    say item
finish
```
- `repeat each` and list/map comprehensions support lists, strings, buffers, and lazy `Generator` instances (`coroutine task` + `yield`).
- `leave` (break) and `skip` (continue).

### Structural Pattern Matching (`match`)
`match` supports literals, wildcards (`_`), variable bindings, OR patterns (`a, b`), inclusive/exclusive ranges (`through` / `to`), type patterns (`x: number`, `:boolean`, `u: User`), list destructuring with `gather`, map destructuring, parenthesized runtime expressions `(expr)`, and `when` guard clauses:
```vss
match event
    case 200, 201 -> say "OK"
    case 10 through 20 -> say "In range"
    case [head, gather tail] when head above 0 -> say head
    case map ["type": "user", "name": name] -> say name
    case n: number -> say n
    otherwise -> say "Fallback"
finish
```

## 6. Tasks (Functions), Closures & Coroutines
```vss
task add_nums needs a, b becomes 0
    send a + b
finish

coroutine task count_up needs limit
    make i becomes 0
    during i below limit
        yield i
        i becomes i + 1
    finish
finish
```
- Variadic parameters: `task log_all needs prefix, gather rest` (`rest` is a list).
- Lexical closures capture outer variables by upvalue.
- Coroutines return a `Generator` supporting `next()`, `is_done()`, `result()`, `close()`, `collect()`, `take(n)`, `repeat each`, and `await`.

## 7. Objects, Inheritance & Interfaces
```vss
object Point
    field x
    field y
    task create needs px, py
        mine.x becomes px
        mine.y becomes py
    finish
    task sum
        send mine.x + mine.y
    finish
finish
```
- Inheritance: `object Child from Parent`, `parent.create(...)`.

## 8. Exceptions (`attempt` / `rescue` / `always` / `raise`)
```vss
attempt
    make x becomes 10 / 0
rescue ZeroDivisionError as err
    say "Zero division: " + err
rescue IndexError as err
    say "Index error: " + err
rescue err
    say "Other error: " + err
always
    say "Cleanup"
finish
```
- `rescue` clauses are optional when `always` (or `finally`) is present (`attempt ... always ... finish`), and multiple `rescue` clauses are evaluated in order.
- `always` / `finally` runs deterministically on normal exit, caught errors, uncaught errors, `send`, `leave`, and `skip`.
- Built-in error categories: `ZeroDivisionError`, `NameError`, `IOError`, `TypeError`, `IndexError`, `KeyError`, `ValueError`, `ImportError`, `Error`, `RuntimeError`, structured `errors.*` error maps, or custom `object` subclasses via `raise`.

## 9. Modules (`grab`)
- `grab json` loads `packages/json.vss`, `.vss_modules/json.vss`, or `./json.vss` and binds its exported symbols under `json.*` (and top-level convenience aliases).
- `grab "./sub/helper"` resolves relative to the importing file's directory (and supports directory entrypoints via `<module>/index.vss`).
- `grab "v1/config" as cfg1` binds the module exclusively under `cfg1.*` without polluting global scope, allowing multiple modules with the same basename or colliding export names to coexist cleanly.
- Loaded modules are deduplicated by canonical file path in a per-VM cache, with full import-chain circular dependency reporting and failure-safe cleanup when module initialization fails.

## 10. Built-in Value Methods
Strings, lists, maps, and buffers support first-class dot-method syntax (methods can also be stored and invoked as bound callables):
- **Strings:** `.length()`, `.is_empty()`, `.upper()`, `.lower()`, `.trim()`, `.trim_start()`, `.trim_end()`, `.split(sep?)`, `.replace(old, new)`, `.find(sub, start?)`, `.contains(sub)`, `.starts_with(prefix)`, `.ends_with(suffix)`, `.substring(start, end?)`, `.slice(start, end?)`, `.repeat(n)`, `.chars()`, `.pad_left(width, fill?)`, `.pad_right(width, fill?)`, `.to_number()` *(indices, `length()`, and `chars()` operate on UTF-8 bytes; `upper()`/`lower()` are ASCII-only)*.
- **Lists:** `.length()`, `.is_empty()`, `.push(val)`, `.pop()`, `.insert(idx, val)`, `.remove_at(idx)`, `.clear()`, `.contains(val)`, `.index_of(val)`, `.count(val)`, `.first()`, `.last()`, `.reverse()`, `.sort()`, `.slice(start, end?)`, `.join(sep?)`, `.copy()`, `.map(fn)`, `.filter(fn)`, `.reduce(init?, fn)`, `.any(fn)`, `.all(fn)`, `.each(fn)`.
- **Maps** *(resolved when key is not present in the map)*: `.length()`, `.is_empty()`, `.keys()`, `.values()`, `.entries()`, `.has(key)`, `.get(key, fallback?)`, `.set(key, val)`, `.remove(key)`, `.merge(other)`, `.clear()`, `.copy()`.
- **Buffers:** `.length()`, `.is_empty()`, `.is_secret()`, `.to_string()`, `.to_hex()`, `.slice(start, len?)`, `.get_u8(off)`, `.set_u8(off, v)`, `.get_u32(off)`, `.set_u32(off, v)`, `.get_f64(off)`, `.set_f64(off, v)` *(`u32`/`f64` use host endianness; `SecretBuffer` content-reading methods remain blocked)*.
