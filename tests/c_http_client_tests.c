#include "http_client.h"
#include "platform.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_url_parsing(void) {
    VssParsedUrl u;
    char *err = NULL;

    assert(vss_http_parse_url("HTTP://Example.COM/api/v1?a=1&b=2#section", &u, &err));
    assert(err == NULL);
    assert(strcmp(u.scheme, "http") == 0);
    assert(strcmp(u.host, "Example.COM") == 0);
    assert(u.port == 80);
    assert(strcmp(u.path_and_query, "/api/v1?a=1&b=2") == 0);
    vss_http_parsed_url_free(&u);

    assert(vss_http_parse_url("https://[::1]:8443?x=1", &u, &err));
    assert(strcmp(u.scheme, "https") == 0);
    assert(strcmp(u.host, "::1") == 0);
    assert(u.port == 8443);
    assert(strcmp(u.path_and_query, "/?x=1") == 0);
    vss_http_parsed_url_free(&u);

    assert(!vss_http_parse_url("", &u, &err));
    free(err); err = NULL;
    assert(!vss_http_parse_url("ftp://example.com/file", &u, &err));
    free(err); err = NULL;
    assert(!vss_http_parse_url("http://example.com/bad path", &u, &err));
    free(err); err = NULL;
    assert(!vss_http_parse_url("http://example.com:99999/test", &u, &err));
    free(err); err = NULL;
    assert(!vss_http_parse_url("http://[::1/test", &u, &err));
    free(err); err = NULL;
}

static void test_validation_and_encoding(void) {
    char *err = NULL;
    assert(vss_http_validate_method("GET", &err));
    assert(vss_http_validate_method("PATCH", &err));
    assert(!vss_http_validate_method("GET /", &err));
    free(err); err = NULL;
    assert(!vss_http_validate_method("POST\r\n", &err));
    free(err); err = NULL;

    assert(vss_http_validate_header("X-Custom-Header", "hello world", &err));
    assert(!vss_http_validate_header("Bad Header", "val", &err));
    free(err); err = NULL;
    assert(!vss_http_validate_header("X-Test", "val\r\nInjected: yes", &err));
    free(err); err = NULL;

    char *enc = vss_http_url_encode("hello world! /?&=~_");
    assert(strcmp(enc, "hello%20world%21%20%2F%3F%26%3D~_") == 0);
    char *dec = vss_http_url_decode(enc);
    assert(strcmp(dec, "hello world! /?&=~_") == 0);
    free(enc);
    free(dec);

    char *r1 = vss_http_resolve_redirect_url("http://127.0.0.1:8080/a/b?x=1", "/next?y=2");
    assert(strcmp(r1, "http://127.0.0.1:8080/next?y=2") == 0);
    free(r1);
    char *r2 = vss_http_resolve_redirect_url("http://127.0.0.1:8080/a/b", "sub/c");
    assert(strcmp(r2, "http://127.0.0.1:8080/a/sub/c") == 0);
    free(r2);
    char *r3 = vss_http_resolve_redirect_url("https://example.com/a", "//cdn.example.com/x");
    assert(strcmp(r3, "https://cdn.example.com/x") == 0);
    free(r3);
}

static void test_response_parser(void) {
    VssHttpResponse res;
    char *err = NULL;

    const char *raw1 =
        "HTTP/1.1 100 Continue\r\n\r\n"
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain\r\n"
        "Content-Length: 5\r\n"
        "\r\n"
        "helloEXTRA";
    assert(vss_http_parse_response(raw1, strlen(raw1), false, &res, &err));
    assert(res.status_code == 200);
    assert(res.body_len == 5);
    assert(strcmp(res.body, "hello") == 0);
    assert(res.header_count == 2);
    vss_http_response_free(&res);

    const char *raw_chunked =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5;ext=1\r\nHello\r\n"
        "7\r\n world!\r\n"
        "0\r\nX-Trailer: done\r\n\r\n";
    assert(vss_http_parse_response(raw_chunked, strlen(raw_chunked), false, &res, &err));
    assert(res.status_code == 200);
    assert(res.body_len == 12);
    assert(strcmp(res.body, "Hello world!") == 0);
    vss_http_response_free(&res);

    const char *raw_head =
        "HTTP/1.1 200 OK\r\n"
        "Content-Length: 1024\r\n\r\n";
    assert(vss_http_parse_response(raw_head, strlen(raw_head), true, &res, &err));
    assert(res.status_code == 200);
    assert(res.body_len == 0);
    vss_http_response_free(&res);

    const char *raw_trunc =
        "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc";
    assert(!vss_http_parse_response(raw_trunc, strlen(raw_trunc), false, &res, &err));
    free(err); err = NULL;
}

typedef struct {
    VSS_Socket srv;
    int port;
} LoopbackServerCtx;

static void send_all(VSS_Socket cli, const char *s, size_t len) {
    size_t off = 0;
    while (off < len) {
        int n = vss_socket_send(cli, s + off, (int)(len - off));
        if (n <= 0) break;
        off += (size_t)n;
    }
}

static void server_thread_fn(void *arg) {
    LoopbackServerCtx *ctx = (LoopbackServerCtx *)arg;
    for (;;) {
        VSS_Socket cli = vss_socket_accept(ctx->srv);
        if (cli == VSS_INVALID_SOCKET) break;

        char req[32768];
        int total = 0;
        for (;;) {
            int n = vss_socket_recv(cli, req + total, (int)sizeof(req) - 1 - total);
            if (n <= 0) break;
            total += n;
            req[total] = '\0';
            char *sep = strstr(req, "\r\n\r\n");
            if (sep) {
                size_t hdr_bytes = (size_t)(sep - req + 4);
                size_t cl = 0;
                char *cl_hdr = strstr(req, "Content-Length:");
                if (cl_hdr && cl_hdr < sep) cl = (size_t)atoi(cl_hdr + 15);
                if ((size_t)total >= hdr_bytes + cl) break;
            }
            if (total >= (int)sizeof(req) - 1) break;
        }

        if (strncmp(req, "GET /quit ", 10) == 0) {
            const char *resp = "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nbye";
            send_all(cli, resp, strlen(resp));
            vss_socket_close(cli);
            break;
        } else if (strncmp(req, "GET /chunked ", 13) == 0) {
            const char *resp =
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                "6\r\nchunk1\r\n6\r\nchunk2\r\n0\r\n\r\n";
            send_all(cli, resp, strlen(resp));
        } else if (strncmp(req, "POST /redir302 ", 15) == 0) {
            const char *resp =
                "HTTP/1.1 302 Found\r\nLocation: /final?ok=1\r\nContent-Length: 0\r\n\r\n";
            send_all(cli, resp, strlen(resp));
        } else if (strncmp(req, "GET /final?ok=1 ", 16) == 0) {
            const char *resp =
                "HTTP/1.1 200 OK\r\nX-Final: yes\r\nContent-Length: 7\r\n\r\narrived";
            send_all(cli, resp, strlen(resp));
        } else if (strncmp(req, "POST /echo ", 11) == 0) {
            char *sep = strstr(req, "\r\n\r\n");
            const char *body = sep ? (sep + 4) : "";
            size_t blen = strlen(body);
            char hdr[128];
            snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", blen);
            send_all(cli, hdr, strlen(hdr));
            send_all(cli, body, blen);
        } else {
            const char *resp = "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found";
            send_all(cli, resp, strlen(resp));
        }
        vss_socket_close(cli);
    }
}

static void test_loopback_http(void) {
    assert(vss_network_init());
    VSS_Socket srv = vss_socket_create();
    assert(srv != VSS_INVALID_SOCKET);
    assert(vss_socket_bind(srv, 0));
    assert(vss_socket_listen(srv, 16));
    int port = vss_socket_local_port(srv);
    assert(port > 0);

    LoopbackServerCtx ctx = { srv, port };
    VSS_Thread th;
    assert(vss_thread_create(&th, server_thread_fn, &ctx));

    char url[256];
    VssHttpResponse res;
    char *err = NULL;

    /* 1. Chunked GET */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/chunked", port);
    assert(vss_http_request("GET", url, NULL, 0, NULL, 0, NULL, &res, &err));
    assert(res.status_code == 200);
    assert(strcmp(res.body, "chunk1chunk2") == 0);
    vss_http_response_free(&res);

    /* 2. 302 POST -> GET redirect */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/redir302", port);
    assert(vss_http_request("POST", url, NULL, 0, "abc", 3, NULL, &res, &err));
    assert(res.status_code == 200);
    assert(strcmp(res.body, "arrived") == 0);
    assert(strstr(res.final_url, "/final?ok=1") != NULL);
    vss_http_response_free(&res);

    /* 3. Large >10KB POST body (far larger than old 4KB curl buffer) */
    size_t big_len = 12000;
    char *big = (char *)malloc(big_len + 1);
    assert(big != NULL);
    memset(big, 'Z', big_len);
    big[big_len] = '\0';
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/echo", port);
    assert(vss_http_request("POST", url, NULL, 0, big, big_len, NULL, &res, &err));
    assert(res.status_code == 200);
    assert(res.body_len == big_len);
    assert(memcmp(res.body, big, big_len) == 0);
    free(big);
    vss_http_response_free(&res);

    /* 4. Shutdown server cleanly */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/quit", port);
    assert(vss_http_request("GET", url, NULL, 0, NULL, 0, NULL, &res, &err));
    assert(res.status_code == 200);
    vss_http_response_free(&res);

    assert(vss_thread_join(th));
    vss_socket_close(srv);
    vss_network_cleanup();
}

int main(void) {
    test_url_parsing();
    test_validation_and_encoding();
    test_response_parser();
    test_loopback_http();
    printf("PASS: All C HTTP client tests passed.\n");
    return 0;
}
