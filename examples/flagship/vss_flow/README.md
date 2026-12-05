# VSS Flow (Flagship Application 2)

Streaming file processing and concurrent data transformation pipeline written in VSS.

## Features
- Line-by-line streaming file I/O (`filesystem.open_stream`, `read_line`, `write_stream`, `close_stream`) avoiding full-file memory allocation.
- CSV parsing, aggregation, and JSONL transformation.
- Concurrent 4-worker-thread sharded processing via `thread.spawn` and `thread.channel_*`.

## Run
```sh
vss run examples/flagship/vss_flow/flow.vss
```
