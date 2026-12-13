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
- `leave` (break) and `skip` (continue).

## 6. Tasks (Functions) & Closures
```vss
task add_nums needs a, b becomes 0
    send a + b
finish
```
- Variadic parameters: `task log_all needs prefix, gather rest` (`rest` is a list).
- Lexical closures capture outer variables by upvalue.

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
- `grab json` loads `packages/json.vss`, `.vss_modules/json.vss`, or `./json.vss` and binds its exported symbols under `json.*`.
