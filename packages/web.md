# web

A first-class HTTP package for VSS.

## Quick start

```vss
grab web

web.route("/", { req ->
    send web.ok("<h1>Hello from VSS</h1>")
})

web.serve(8080)
```

## Concepts

- `web.request` / `web.response` are explicit records.
- `web.route(path, handler)` registers a handler.
- `web.serve(port)` runs the server loop.
- `web.ok`, `web.text`, and `web.not_found` are response helpers.
- `web.static(root, uri)` serves files from a directory.

## Notes for the runtime

The package is written in VSS and is meant to be backed by a native
HTTP binding in the final runtime. The current implementation provides
the interface, routing, and response helpers so apps can be written
and tested before the native socket layer is complete.

This package is intentionally expressive so VSS stays the best language
for scripts, CLI tools, and servers.
