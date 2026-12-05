# VSS Server (Flagship Application 1)

Concurrent HTTP/1.1 server written in VSS using `net` (native TCP sockets), `thread` (OS worker threads + synchronized logging channel), `json`, and `string`.

## Features
- Configurable `port`, `max_requests`, and `app_name` via `config.json`.
- Routes: `GET /`, `GET /health`, `GET /api/info`, `POST /api/echo`, and JSON `404` / `400` error responses.
- Per-request OS worker threads with error isolation (`attempt ... rescue`).

## Run
```sh
vss run examples/flagship/vss_server/server.vss
```
