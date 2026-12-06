# web

A self-contained HTTP/1.1 web framework for VSS with routing, cookies, JSON/HTML responses, and static file serving.

## Quick Start

```vss
grab web

web.get("/", { req ->
    send web.ok("<h1>Hello from VSS</h1>")
})

web.get("/api/hello", { req ->
    send web.json(map [ "message": "Hello, world!" ])
})

web.static_dir("/", "public")
web.serve(8080)
```

## Full-Stack Project Scaffold

Run `vss new MyWebsite` to generate a complete full-stack website with:
- **Backend**: `server.vss` using `web.get`, `web.post`, `web.static_dir`, and `web.serve`
- **Database**: `orm` + `app.db`
- **Authentication**: `auth.register`, `auth.login`, `auth.validate_session`, `auth.logout` with `HttpOnly` session cookies
- **Frontend**: `public/index.html`, `public/style.css`, `public/app.js`

## API Reference

- **Routing**: `web.get(path, handler)`, `web.post(path, handler)`, `web.put_route(path, handler)`, `web.delete(path, handler)`, `web.route(path, handler)`
- **Static Files**: `web.static_dir(url_prefix, fs_root)`, `web.static(root, uri)` (includes MIME types and `..` traversal protection)
- **Responses**: `web.ok(html)`, `web.html(status, html)`, `web.text(status, text)`, `web.json(data)`, `web.json_status(status, data)`, `web.redirect(location, status)`, `web.not_found(msg)`
- **Cookies**: `req field "cookies"` for incoming cookies; `web.set_cookie(res, name, value, opts)` for `Set-Cookie`
- **Server**: `web.serve(port, max_requests becomes 0)`
