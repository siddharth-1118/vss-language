# VSS Durable Execution Tutorial

## 1. Write a Durable Job
See [`examples/durable/squares.vss`](file:///e:/projects/vss-language/examples/durable/squares.vss):
```vss
durable task compute_squares needs ids
    repeat each id in ids
        emit id, id * id
        checkpoint every 100 items
    finish
finish

compute_squares(range(1, 10000))
```

## 2. Run, Inspect, and Resume
```sh
vss run examples/durable/squares.vss
vss history
vss inspect <run-id>
vss resume <run-id>
```
*(Note: Requires real SQLite shared library on the host; on Windows set `VSS_SQLITE_LIB` if `sqlite3.dll` is not on `PATH`.)*
