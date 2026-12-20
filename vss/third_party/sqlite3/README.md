# Vendored SQLite Amalgamation

- **Version:** 3.47.2 (`3470200`)
- **Upstream Source:** `https://www.sqlite.org/2024/sqlite-amalgamation-3470200.zip`
- **Archive SHA-256:** `AA73D8748095808471DEAA8E6F34AA700E37F2F787F4425744F53FDD15A89C40`
- **License:** Public Domain (`https://www.sqlite.org/copyright.html`)
- **Files:** `sqlite3.c`, `sqlite3.h`, `sqlite3ext.h`

Compiled statically into native `vss` builds (`-DVSS_SQLITE_STATIC`) so durable execution requires no external DLLs or third-party installations. Override at runtime with `VSS_SQLITE_LIB` or at build time with `USE_SYSTEM_SQLITE=1`.
