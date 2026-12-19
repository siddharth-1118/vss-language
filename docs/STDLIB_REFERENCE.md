# VSS Standard Library Reference

Import any standard module using `grab <module>`.

---

## Core & System
- **File Statements:** `exists <path>`, `read <path>`, `write <data> into <path>`, `add <data> into <path>`, `erase <path>`.
- **Binary File Builtins:** `__read_bytes(path)`, `__write_bytes(path, buffer)`, `__file_list(dir)`.
- **System Builtins:** `__system_args()`, `__system_env(name)`, `__system_exit(code)`, `__system_platform()`, `__system_run(cmd)`.
- **Time:** `__time_now()`, `__time_ms()` (high-resolution monotonic ms), `__time_sleep(seconds)`, `__time_format(ts, fmt)`.
- **GC:** `__gc_collect()` (runs cycle-detecting collector and returns freed container count).
- **Generators & Coroutines (`coroutine task` / `async task`):** `gen.next()`, `gen.is_done()`, `gen.result()`, `gen.close()`, `gen.collect()`, `gen.take(n)`, `await gen`, `async_gather(list)`. Supports `repeat each` and list/map comprehensions.

## `json`
- `json.parse(str)` -> list/map/value.
- `json.stringify(val)` -> JSON string.
- `json.read(path)` / `json.write(path, val)`.

## `math`, `string`, & `regex`
- `math.sin`, `math.cos`, `math.tan`, `math.sqrt`, `math.log`, `math.ceil`, `math.floor`, `math.pow`.
- `string.length`, `string.lower`, `string.upper`, `string.trim`, `string.substring`, `string.find`, `string.replace`, `string.split`, `string.join`.
- `regex.is_valid(pattern, flags="")`, `regex.is_match(pattern, text, flags="")`, `regex.match_start(pattern, text, flags="")`, `regex.full_match(pattern, text, flags="")`, `regex.search(pattern, text, flags="")` (returns `empty` or `{"match", "start", "end", "groups"}`).
- `regex.find_all(pattern, text, flags="")`, `regex.find_all_matches(pattern, text, flags="")`, `regex.replace(pattern, text, replacement, flags="")`, `regex.replace_all(...)`, `regex.split(...)`, `regex.escape(text)`. Supports flags `"i"` (ignore case), `"m"` (multiline), `"s"` (dotall), capture groups `(...)`, `(?:...)`, `\d`/`\w`/`\s`/`\b`, quantifiers `*`, `+`, `?`, `{n,m}` (greedy & lazy), and `$0`/`$&`/`$1`..`$31` backreferences.
- **Direct Value Methods:** Strings (`s.trim().upper()`, `s.split(",")`, `s.contains("x")`, `s.slice(0, 4)`), lists (`lst.push(v)`, `lst.sort()`, `lst.map(fn)`, `lst.filter(fn)`, `lst.reduce(init, fn)`, `lst.join(", ")`), maps (`m.keys()`, `m.values()`, `m.entries()`, `m.has(k)`, `m.get(k, fallback)`, `m.merge(other)`), and buffers (`buf.length()`, `buf.to_hex()`, `buf.slice(0, n)`) support direct method calls without importing extra modules.

## `buffer`
- `buffer.allocate(bytes)` / `buffer.from_text(str)` / `buffer.to_text(buf)` / `buffer.length(buf)`
- `buffer.read_u8`, `buffer.write_u8`, `buffer.read_u32`, `buffer.write_u32`, `buffer.read_f64`, `buffer.write_f64`, `buffer.slice`.

## `net` (Native TCP Sockets)
- `net.listen(port, backlog=64)` -> server socket handle (use `port=0` for an ephemeral OS-assigned port).
- `net.accept(server_sock)` -> client socket handle (or `-1`).
- `net.connect(host, port)` -> client socket handle.
- `net.send_data(sock, str_or_buffer)` -> bytes sent.
- `net.recv_data(sock, max_bytes=8192)` -> received string (`""` on EOF).
- `net.set_timeout(sock, timeout_ms)` -> `yes`/`no` (`SO_RCVTIMEO` + `SO_SNDTIMEO`).
- `net.local_port(sock)` -> bound local TCP port number (useful with `net.listen(0)`).
- `net.close(sock)`.

## `http` (Native HTTP/1.1 Client)
- `http.request(method, url, headers?, body?, options?)` -> `{ "status", "ok", "body", "headers", "url" }`.
  - Uses native TCP sockets for `http://` (zero subprocesses, zero temp files, supports `Content-Length`, `Transfer-Encoding: chunked`, `1xx` interim responses, CRLF header validation, and automatic redirects) and a shell-free pipe subprocess (`curl`) for `https://`.
  - `options` map supports `"timeout_ms"` (default `30000`), `"follow_redirects"` (default `yes`), and `"max_redirects"` (default `5`).
- `http.get(url, headers?, options?)`, `http.head(url, headers?, options?)`, `http.delete(url, headers?, options?)` (`http.del` alias).
- `http.post(url, body?, headers?, options?)`, `http.put_request(url, body?, headers?, options?)`, `http.patch(url, body?, headers?, options?)`, `http.post_json(url, data, headers?, options?)` (maps/lists auto-serialize to JSON).
- `http.url_encode(str)`, `http.url_decode(str)`, `http.build_query(params_map)`, `http.parse_url(url)`.

## `thread` (OS Worker Threads & Synchronized Channels)
- `thread.spawn(source_code, arg="")` -> thread handle (runs an isolated VM on a new OS thread; `THREAD_ARG` holds `arg`).
- `thread.join(handle)` -> `yes`/`no`.
- `thread.channel_create()` -> channel ID (mutex-synchronized).
- `thread.channel_send(ch_id, msg)` -> `yes`.
- `thread.channel_recv(ch_id)` -> string or `empty`.
- `thread.channel_count(ch_id)` -> number.
- `thread.channel_close(ch_id)` -> `yes`.

## `ffi` (Dynamic C ABI)
- `ffi.open_lib(path)` / `ffi.lookup(lib, sym)` / `ffi.close_lib(lib)`.
- `ffi.invoke(fn, ret_type="int", ...args)` (integer/pointer args).
- `ffi.invoke_typed(fn, ret_type, arg_types, args_list)` (supports `"int"`, `"double"`, `"string"`, `"pointer"` up to 6 args).

## `database` (SQLite Dynamic Loader)
- `database.open(filepath)` / `database.execute(db, sql)` / `database.query(db, sql)` / `database.close(db)`.

## `pqc` & `crypto` (Post-Quantum Cryptography — No RSA / No ECC)
- `crypto.sha3_256(text)`, `crypto.sha3_512(text)`, `crypto.random_hex(byte_count)` (OS CSPRNG).
- `pqc.kem_keygen()` / `pqc.kem_encaps(pk_hex)` / `pqc.kem_decaps(ct_hex, sk_hex)` (**FIPS 203 ML-KEM-768**).
- `pqc.sign_keygen()` / `pqc.sign(msg, sk_hex)` / `pqc.verify(msg, sig_hex, pk_hex)` (Stateless Hash-Based PQ Signatures: FORS + WOTS+ Hypertree over SHAKE256).
- `pqc.encrypt(key_hex, pt, aad="")` / `pqc.decrypt(key_hex, nonce_hex, ct_hex, tag_hex, aad="")` (SHAKE256-CTR + HMAC-SHA3-256 AEAD).

## Additional Packages (`packages/`)
`cli`, `crypto` (`md5`, `sha256`), `csv`, `yaml`, `filepath`, `fmt`, `flags`, `http`, `ipc`, `process`, `stats`, `tensor`, `autograd`, `dataframe`, `html`, `ui`, `web`.
