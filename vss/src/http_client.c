#include "http_client.h"
#include "platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VSS_HTTP_DEFAULT_TIMEOUT_MS 30000
#define VSS_HTTP_DEFAULT_MAX_REDIRECTS 5
#define VSS_HTTP_MAX_RESPONSE_BYTES (64u * 1024u * 1024u)

static char *http_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (copy) memcpy(copy, s, len + 1);
    return copy;
}

static char *http_strndup(const char *s, size_t len) {
    char *copy = (char *)malloc(len + 1);
    if (copy) {
        if (len > 0) memcpy(copy, s, len);
        copy[len] = '\0';
    }
    return copy;
}

static int http_strcasecmp(const char *a, const char *b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int http_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb || ca == 0) return ca - cb;
    }
    return 0;
}

static bool http_strcasestr_contains(const char *haystack, const char *needle) {
    if (!haystack || !needle) return false;
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    size_t hlen = strlen(haystack);
    if (hlen < nlen) return false;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        if (http_strncasecmp(haystack + i, needle, nlen) == 0) return true;
    }
    return false;
}

static bool is_tchar(unsigned char c) {
    if (isalnum(c)) return true;
    switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'':
        case '*': case '+': case '-': case '.': case '^': case '_':
        case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

static void set_err(char **out_error_msg, const char *msg) {
    if (out_error_msg && !*out_error_msg) {
        *out_error_msg = http_strdup(msg);
    }
}

bool vss_http_validate_method(const char *method, char **out_error_msg) {
    if (!method || method[0] == '\0') {
        set_err(out_error_msg, "HTTP method cannot be empty.");
        return false;
    }
    size_t len = strlen(method);
    if (len > 32) {
        set_err(out_error_msg, "HTTP method is too long.");
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!is_tchar((unsigned char)method[i])) {
            set_err(out_error_msg, "HTTP method contains invalid characters.");
            return false;
        }
    }
    return true;
}

bool vss_http_validate_header(const char *name, const char *value, char **out_error_msg) {
    if (!name || name[0] == '\0') {
        set_err(out_error_msg, "HTTP header name cannot be empty.");
        return false;
    }
    for (size_t i = 0; name[i] != '\0'; i++) {
        if (!is_tchar((unsigned char)name[i])) {
            set_err(out_error_msg, "HTTP header name contains invalid characters.");
            return false;
        }
    }
    if (!value) return true;
    for (size_t i = 0; value[i] != '\0'; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c == '\r' || c == '\n' || c == 0x7f || (c < 0x20 && c != '\t')) {
            set_err(out_error_msg, "HTTP header value contains forbidden control characters.");
            return false;
        }
    }
    return true;
}

void vss_http_parsed_url_free(VssParsedUrl *u) {
    if (!u) return;
    free(u->scheme);
    free(u->host);
    free(u->path_and_query);
    memset(u, 0, sizeof(*u));
}

bool vss_http_parse_url(const char *url, VssParsedUrl *out, char **out_error_msg) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!url || url[0] == '\0') {
        set_err(out_error_msg, "HTTP URL cannot be empty.");
        return false;
    }
    for (size_t i = 0; url[i] != '\0'; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7f) {
            set_err(out_error_msg, "HTTP URL contains whitespace or control characters.");
            return false;
        }
    }

    const char *sep = strstr(url, "://");
    if (!sep || sep == url) {
        set_err(out_error_msg, "HTTP URL must include http:// or https:// scheme.");
        return false;
    }
    size_t scheme_len = (size_t)(sep - url);
    char *scheme = http_strndup(url, scheme_len);
    if (!scheme) {
        set_err(out_error_msg, "Out of memory parsing URL.");
        return false;
    }
    for (size_t i = 0; i < scheme_len; i++) {
        scheme[i] = (char)tolower((unsigned char)scheme[i]);
    }
    if (strcmp(scheme, "http") != 0 && strcmp(scheme, "https") != 0) {
        free(scheme);
        set_err(out_error_msg, "Unsupported URL scheme (expected http or https).");
        return false;
    }

    const char *auth_start = sep + 3;
    const char *auth_end = auth_start;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') {
        auth_end++;
    }
    if (auth_end == auth_start) {
        free(scheme);
        set_err(out_error_msg, "HTTP URL is missing a host.");
        return false;
    }

    const char *host_start = auth_start;
    const char *host_end = auth_end;
    int port = (strcmp(scheme, "https") == 0) ? 443 : 80;

    if (*auth_start == '[') {
        const char *close_brk = (const char *)memchr(auth_start, ']', (size_t)(auth_end - auth_start));
        if (!close_brk || close_brk == auth_start + 1) {
            free(scheme);
            set_err(out_error_msg, "Malformed IPv6 host in URL.");
            return false;
        }
        host_start = auth_start + 1;
        host_end = close_brk;
        if (close_brk + 1 < auth_end) {
            if (close_brk[1] != ':') {
                free(scheme);
                set_err(out_error_msg, "Unexpected characters after IPv6 host.");
                return false;
            }
            const char *pstr = close_brk + 2;
            if (pstr == auth_end) {
                free(scheme);
                set_err(out_error_msg, "Empty port in URL.");
                return false;
            }
            long pv = 0;
            for (const char *p = pstr; p < auth_end; p++) {
                if (!isdigit((unsigned char)*p)) {
                    free(scheme);
                    set_err(out_error_msg, "Invalid port in URL.");
                    return false;
                }
                pv = pv * 10 + (*p - '0');
                if (pv > 65535) {
                    free(scheme);
                    set_err(out_error_msg, "Port out of range in URL.");
                    return false;
                }
            }
            if (pv <= 0) {
                free(scheme);
                set_err(out_error_msg, "Port out of range in URL.");
                return false;
            }
            port = (int)pv;
        }
    } else {
        const char *colon = (const char *)memchr(auth_start, ':', (size_t)(auth_end - auth_start));
        if (colon) {
            if (colon == auth_start || colon + 1 == auth_end) {
                free(scheme);
                set_err(out_error_msg, "Invalid host:port in URL.");
                return false;
            }
            host_end = colon;
            long pv = 0;
            for (const char *p = colon + 1; p < auth_end; p++) {
                if (!isdigit((unsigned char)*p)) {
                    free(scheme);
                    set_err(out_error_msg, "Invalid port in URL.");
                    return false;
                }
                pv = pv * 10 + (*p - '0');
                if (pv > 65535) {
                    free(scheme);
                    set_err(out_error_msg, "Port out of range in URL.");
                    return false;
                }
            }
            if (pv <= 0) {
                free(scheme);
                set_err(out_error_msg, "Port out of range in URL.");
                return false;
            }
            port = (int)pv;
        }
    }

    char *host = http_strndup(host_start, (size_t)(host_end - host_start));
    const char *frag = strchr(auth_end, '#');
    size_t tail_len = frag ? (size_t)(frag - auth_end) : strlen(auth_end);
    char *path_and_query = NULL;
    if (tail_len == 0) {
        path_and_query = http_strdup("/");
    } else if (*auth_end == '?') {
        path_and_query = (char *)malloc(tail_len + 2);
        if (path_and_query) {
            path_and_query[0] = '/';
            memcpy(path_and_query + 1, auth_end, tail_len);
            path_and_query[tail_len + 1] = '\0';
        }
    } else {
        path_and_query = http_strndup(auth_end, tail_len);
    }

    if (!host || !path_and_query) {
        free(scheme);
        free(host);
        free(path_and_query);
        set_err(out_error_msg, "Out of memory parsing URL.");
        return false;
    }

    out->scheme = scheme;
    out->host = host;
    out->port = port;
    out->path_and_query = path_and_query;
    return true;
}

static bool is_unreserved_uri(unsigned char c) {
    return isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
}

char *vss_http_url_encode(const char *input) {
    if (!input) return http_strdup("");
    size_t len = strlen(input);
    size_t cap = len * 3 + 1;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)input[i];
        if (is_unreserved_uri(c)) {
            out[pos++] = (char)c;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[(c >> 4) & 0x0F];
            out[pos++] = hex[c & 0x0F];
        }
    }
    out[pos] = '\0';
    return out;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

char *vss_http_url_decode(const char *input) {
    if (!input) return http_strdup("");
    size_t len = strlen(input);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        if (input[i] == '%' && i + 2 < len) {
            int hi = hex_val(input[i + 1]);
            int lo = hex_val(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                char decoded = (char)((hi << 4) | lo);
                if (decoded != '\0') out[pos++] = decoded;
                i += 2;
                continue;
            }
        }
        out[pos++] = input[i];
    }
    out[pos] = '\0';
    return out;
}

char *vss_http_resolve_redirect_url(const char *current_url, const char *location) {
    if (!location || location[0] == '\0') return NULL;
    if (http_strncasecmp(location, "http://", 7) == 0 ||
        http_strncasecmp(location, "https://", 8) == 0) {
        return http_strdup(location);
    }
    VssParsedUrl base;
    if (!vss_http_parse_url(current_url, &base, NULL)) {
        return NULL;
    }

    char *resolved = NULL;
    bool default_port = ((strcmp(base.scheme, "http") == 0 && base.port == 80) ||
                         (strcmp(base.scheme, "https") == 0 && base.port == 443));
    bool is_ipv6 = (strchr(base.host, ':') != NULL);
    char authority[512];
    if (default_port) {
        if (is_ipv6) snprintf(authority, sizeof(authority), "[%s]", base.host);
        else snprintf(authority, sizeof(authority), "%s", base.host);
    } else {
        if (is_ipv6) snprintf(authority, sizeof(authority), "[%s]:%d", base.host, base.port);
        else snprintf(authority, sizeof(authority), "%s:%d", base.host, base.port);
    }

    if (strncmp(location, "//", 2) == 0) {
        size_t need = strlen(base.scheme) + 1 + strlen(location) + 1;
        resolved = (char *)malloc(need);
        if (resolved) snprintf(resolved, need, "%s:%s", base.scheme, location);
    } else if (location[0] == '/') {
        size_t need = strlen(base.scheme) + 3 + strlen(authority) + strlen(location) + 1;
        resolved = (char *)malloc(need);
        if (resolved) snprintf(resolved, need, "%s://%s%s", base.scheme, authority, location);
    } else if (location[0] == '?') {
        const char *q = strchr(base.path_and_query, '?');
        size_t path_len = q ? (size_t)(q - base.path_and_query) : strlen(base.path_and_query);
        size_t need = strlen(base.scheme) + 3 + strlen(authority) + path_len + strlen(location) + 1;
        resolved = (char *)malloc(need);
        if (resolved) {
            snprintf(resolved, need, "%s://%s%.*s%s",
                     base.scheme, authority, (int)path_len, base.path_and_query, location);
        }
    } else {
        const char *q = strchr(base.path_and_query, '?');
        size_t path_len = q ? (size_t)(q - base.path_and_query) : strlen(base.path_and_query);
        const char *last_slash = NULL;
        for (size_t i = 0; i < path_len; i++) {
            if (base.path_and_query[i] == '/') last_slash = base.path_and_query + i;
        }
        size_t dir_len = last_slash ? (size_t)(last_slash - base.path_and_query + 1) : 1;
        size_t need = strlen(base.scheme) + 3 + strlen(authority) + dir_len + strlen(location) + 1;
        resolved = (char *)malloc(need);
        if (resolved) {
            snprintf(resolved, need, "%s://%s%.*s%s",
                     base.scheme, authority, (int)dir_len, base.path_and_query, location);
        }
    }

    vss_http_parsed_url_free(&base);
    return resolved;
}

void vss_http_response_free(VssHttpResponse *res) {
    if (!res) return;
    free(res->body);
    for (size_t i = 0; i < res->header_count; i++) {
        free(res->headers[i].key);
        free(res->headers[i].value);
    }
    free(res->headers);
    free(res->final_url);
    memset(res, 0, sizeof(*res));
}

static bool find_header_end(const char *buf, size_t len, size_t start,
                            size_t *out_hdr_end, size_t *out_sep_len) {
    for (size_t i = start; i + 1 < len; i++) {
        if (buf[i] == '\r' && i + 3 < len &&
            buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            *out_hdr_end = i;
            *out_sep_len = 4;
            return true;
        }
        if (buf[i] == '\n' && buf[i + 1] == '\n') {
            *out_hdr_end = i;
            *out_sep_len = 2;
            return true;
        }
    }
    return false;
}

static bool decode_chunked_body(const char *src, size_t src_len,
                                char **out_body, size_t *out_len,
                                bool *out_complete, char **out_error_msg) {
    *out_body = NULL;
    *out_len = 0;
    *out_complete = false;

    size_t cap = 256;
    size_t len = 0;
    char *dst = (char *)malloc(cap);
    if (!dst) {
        set_err(out_error_msg, "Out of memory decoding chunked HTTP body.");
        return false;
    }

    size_t pos = 0;
    for (;;) {
        if (pos >= src_len) {
            free(dst);
            set_err(out_error_msg, "Truncated chunked HTTP response.");
            return false;
        }
        size_t line_start = pos;
        size_t line_end = pos;
        while (line_end < src_len && src[line_end] != '\n') line_end++;
        if (line_end >= src_len) {
            free(dst);
            set_err(out_error_msg, "Truncated chunk size line in HTTP response.");
            return false;
        }
        size_t trimmed_end = line_end;
        if (trimmed_end > line_start && src[trimmed_end - 1] == '\r') trimmed_end--;

        size_t hex_end = line_start;
        while (hex_end < trimmed_end && src[hex_end] != ';' &&
               !isspace((unsigned char)src[hex_end])) {
            hex_end++;
        }
        if (hex_end == line_start) {
            free(dst);
            set_err(out_error_msg, "Invalid empty chunk size in HTTP response.");
            return false;
        }

        size_t chunk_size = 0;
        for (size_t i = line_start; i < hex_end; i++) {
            int hv = hex_val(src[i]);
            if (hv < 0) {
                free(dst);
                set_err(out_error_msg, "Invalid hex chunk size in HTTP response.");
                return false;
            }
            if (chunk_size > (VSS_HTTP_MAX_RESPONSE_BYTES - (size_t)hv) / 16u) {
                free(dst);
                set_err(out_error_msg, "Chunk size exceeds maximum HTTP response limit.");
                return false;
            }
            chunk_size = chunk_size * 16u + (size_t)hv;
        }
        pos = line_end + 1;

        if (chunk_size == 0) {
            /* Consume optional trailers through blank line */
            bool saw_blank = false;
            while (pos < src_len) {
                size_t line_beg = pos;
                size_t t_end = pos;
                while (t_end < src_len && src[t_end] != '\n') t_end++;
                size_t t_trim = (t_end > line_beg && src[t_end - 1] == '\r') ? (t_end - 1) : t_end;
                if (t_end >= src_len) break;
                pos = t_end + 1;
                if (t_trim == line_beg) {
                    saw_blank = true;
                    break;
                }
            }
            *out_complete = saw_blank;
            break;
        }

        if (chunk_size > src_len - pos) {
            free(dst);
            set_err(out_error_msg, "Truncated chunk payload in HTTP response.");
            return false;
        }
        if (len + chunk_size + 1 > cap) {
            size_t next_cap = cap;
            while (next_cap < len + chunk_size + 1) next_cap *= 2;
            char *nd = (char *)realloc(dst, next_cap);
            if (!nd) {
                free(dst);
                set_err(out_error_msg, "Out of memory decoding chunked HTTP body.");
                return false;
            }
            dst = nd;
            cap = next_cap;
        }
        memcpy(dst + len, src + pos, chunk_size);
        len += chunk_size;
        pos += chunk_size;

        if (pos < src_len && src[pos] == '\r') pos++;
        if (pos < src_len && src[pos] == '\n') pos++;
    }

    dst[len] = '\0';
    *out_body = dst;
    *out_len = len;
    return true;
}

bool vss_http_parse_response(const char *raw, size_t raw_len, bool is_head,
                             VssHttpResponse *out, char **out_error_msg) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!raw || raw_len == 0) {
        set_err(out_error_msg, "Empty HTTP response.");
        return false;
    }

    size_t block_start = 0;
    size_t hdr_end = 0;
    size_t sep_len = 0;
    int status_code = 0;

    for (;;) {
        if (!find_header_end(raw, raw_len, block_start, &hdr_end, &sep_len)) {
            set_err(out_error_msg, "Malformed HTTP response: missing header terminator.");
            return false;
        }

        const char *line_end = (const char *)memchr(raw + block_start, '\n', hdr_end - block_start);
        size_t sl_len = line_end ? (size_t)(line_end - (raw + block_start)) : (hdr_end - block_start);
        if (sl_len > 0 && raw[block_start + sl_len - 1] == '\r') sl_len--;
        char *status_line = http_strndup(raw + block_start, sl_len);
        if (!status_line) {
            set_err(out_error_msg, "Out of memory parsing HTTP status line.");
            return false;
        }

        status_code = 0;
        if (http_strncasecmp(status_line, "HTTP/", 5) != 0) {
            free(status_line);
            set_err(out_error_msg, "Malformed HTTP status line.");
            return false;
        }
        const char *sp = strchr(status_line, ' ');
        if (!sp) {
            free(status_line);
            set_err(out_error_msg, "Malformed HTTP status line (missing status code).");
            return false;
        }
        while (*sp == ' ') sp++;
        if (!isdigit((unsigned char)sp[0]) || !isdigit((unsigned char)sp[1]) || !isdigit((unsigned char)sp[2])) {
            free(status_line);
            set_err(out_error_msg, "Invalid HTTP status code.");
            return false;
        }
        status_code = (sp[0] - '0') * 100 + (sp[1] - '0') * 10 + (sp[2] - '0');
        free(status_line);

        if (status_code >= 100 && status_code < 200) {
            block_start = hdr_end + sep_len;
            continue;
        }
        break;
    }

    out->status_code = status_code;

    bool has_cl = false;
    size_t content_length = 0;
    bool is_chunked = false;

    const char *cur = raw + block_start;
    const char *end = raw + hdr_end;
    const char *first_nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
    cur = first_nl ? (first_nl + 1) : end;

    size_t hdr_cap = 0;
    while (cur < end) {
        const char *nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
        const char *line_stop = nl ? nl : end;
        size_t llen = (size_t)(line_stop - cur);
        if (llen > 0 && cur[llen - 1] == '\r') llen--;
        if (llen > 0) {
            const char *colon = (const char *)memchr(cur, ':', llen);
            if (colon && colon > cur) {
                size_t klen = (size_t)(colon - cur);
                while (klen > 0 && isspace((unsigned char)cur[klen - 1])) klen--;
                const char *vstart = colon + 1;
                const char *vend = cur + llen;
                while (vstart < vend && (*vstart == ' ' || *vstart == '\t')) vstart++;
                while (vend > vstart && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;

                char *key = http_strndup(cur, klen);
                char *val = http_strndup(vstart, (size_t)(vend - vstart));
                if (!key || !val) {
                    free(key);
                    free(val);
                    vss_http_response_free(out);
                    set_err(out_error_msg, "Out of memory storing HTTP headers.");
                    return false;
                }

                if (out->header_count >= hdr_cap) {
                    size_t next_cap = (hdr_cap == 0) ? 8 : hdr_cap * 2;
                    VssHttpHeader *nh = (VssHttpHeader *)realloc(
                        out->headers, sizeof(VssHttpHeader) * next_cap);
                    if (!nh) {
                        free(key);
                        free(val);
                        vss_http_response_free(out);
                        set_err(out_error_msg, "Out of memory storing HTTP headers.");
                        return false;
                    }
                    out->headers = nh;
                    hdr_cap = next_cap;
                }
                out->headers[out->header_count].key = key;
                out->headers[out->header_count].value = val;
                out->header_count++;

                if (http_strcasecmp(key, "Content-Length") == 0 && val[0] != '\0') {
                    bool ok_digits = true;
                    size_t cl = 0;
                    for (size_t i = 0; val[i] != '\0'; i++) {
                        if (!isdigit((unsigned char)val[i])) { ok_digits = false; break; }
                        if (cl > (VSS_HTTP_MAX_RESPONSE_BYTES - (size_t)(val[i] - '0')) / 10u) {
                            ok_digits = false;
                            break;
                        }
                        cl = cl * 10u + (size_t)(val[i] - '0');
                    }
                    if (ok_digits) {
                        has_cl = true;
                        content_length = cl;
                    }
                } else if (http_strcasecmp(key, "Transfer-Encoding") == 0) {
                    if (http_strcasestr_contains(val, "chunked")) {
                        is_chunked = true;
                    }
                }
            }
        }
        cur = nl ? (nl + 1) : end;
    }

    size_t body_off = hdr_end + sep_len;
    size_t avail = (body_off <= raw_len) ? (raw_len - body_off) : 0;

    if (is_head || status_code == 204 || status_code == 304) {
        out->body = http_strdup("");
        out->body_len = 0;
        return out->body != NULL;
    }

    if (is_chunked) {
        bool complete = false;
        if (!decode_chunked_body(raw + body_off, avail, &out->body, &out->body_len,
                                 &complete, out_error_msg)) {
            vss_http_response_free(out);
            return false;
        }
        return true;
    }

    if (has_cl) {
        if (avail < content_length) {
            vss_http_response_free(out);
            set_err(out_error_msg, "Truncated HTTP response body.");
            return false;
        }
        out->body = http_strndup(raw + body_off, content_length);
        out->body_len = content_length;
        if (!out->body) {
            vss_http_response_free(out);
            set_err(out_error_msg, "Out of memory copying HTTP response body.");
            return false;
        }
        return true;
    }

    out->body = http_strndup(raw + body_off, avail);
    out->body_len = avail;
    if (!out->body) {
        vss_http_response_free(out);
        set_err(out_error_msg, "Out of memory copying HTTP response body.");
        return false;
    }
    return true;
}

static bool has_header_ci(const VssHttpHeader *headers, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (http_strcasecmp(headers[i].key, name) == 0) return true;
    }
    return false;
}

static const char *find_header_ci(const VssHttpHeader *headers, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (http_strcasecmp(headers[i].key, name) == 0) return headers[i].value;
    }
    return NULL;
}

static bool buf_append(char **buf, size_t *len, size_t *cap, const char *data, size_t dlen) {
    if (*len + dlen + 1 > *cap) {
        size_t next = (*cap == 0) ? 512 : *cap;
        while (next < *len + dlen + 1) next *= 2;
        char *nb = (char *)realloc(*buf, next);
        if (!nb) return false;
        *buf = nb;
        *cap = next;
    }
    if (dlen > 0) memcpy(*buf + *len, data, dlen);
    *len += dlen;
    (*buf)[*len] = '\0';
    return true;
}

static bool buf_append_str(char **buf, size_t *len, size_t *cap, const char *s) {
    return buf_append(buf, len, cap, s, strlen(s));
}

static bool raw_response_complete(const char *raw, size_t len, bool is_head) {
    size_t block_start = 0;
    size_t hdr_end = 0;
    size_t sep_len = 0;
    int status_code = 0;

    for (;;) {
        if (!find_header_end(raw, len, block_start, &hdr_end, &sep_len)) return false;
        const char *sp = (const char *)memchr(raw + block_start, ' ', hdr_end - block_start);
        status_code = 0;
        if (sp) {
            while (sp < raw + hdr_end && *sp == ' ') sp++;
            if (sp + 3 <= raw + hdr_end &&
                isdigit((unsigned char)sp[0]) && isdigit((unsigned char)sp[1]) && isdigit((unsigned char)sp[2])) {
                status_code = (sp[0] - '0') * 100 + (sp[1] - '0') * 10 + (sp[2] - '0');
            }
        }
        if (status_code >= 100 && status_code < 200) {
            block_start = hdr_end + sep_len;
            continue;
        }
        break;
    }

    if (is_head || status_code == 204 || status_code == 304) return true;

    bool has_cl = false;
    size_t cl = 0;
    bool is_chunked = false;

    const char *cur = raw + block_start;
    const char *end = raw + hdr_end;
    const char *first_nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
    cur = first_nl ? (first_nl + 1) : end;
    while (cur < end) {
        const char *nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
        const char *stop = nl ? nl : end;
        size_t llen = (size_t)(stop - cur);
        if (llen > 0 && cur[llen - 1] == '\r') llen--;
        const char *colon = (const char *)memchr(cur, ':', llen);
        if (colon && colon > cur) {
            size_t klen = (size_t)(colon - cur);
            const char *vs = colon + 1;
            const char *ve = cur + llen;
            while (vs < ve && (*vs == ' ' || *vs == '\t')) vs++;
            if (klen == 14 && http_strncasecmp(cur, "Content-Length", 14) == 0) {
                size_t parsed = 0;
                bool ok = (vs < ve);
                for (const char *p = vs; p < ve; p++) {
                    if (*p == ' ' || *p == '\t') continue;
                    if (!isdigit((unsigned char)*p)) { ok = false; break; }
                    parsed = parsed * 10u + (size_t)(*p - '0');
                }
                if (ok) { has_cl = true; cl = parsed; }
            } else if (klen == 17 && http_strncasecmp(cur, "Transfer-Encoding", 17) == 0) {
                for (const char *p = vs; p + 7 <= ve; p++) {
                    if (http_strncasecmp(p, "chunked", 7) == 0) {
                        is_chunked = true;
                        break;
                    }
                }
            }
        }
        cur = nl ? (nl + 1) : end;
    }

    size_t body_off = hdr_end + sep_len;
    size_t avail = len - body_off;
    if (is_chunked) {
        char *tmp = NULL;
        size_t tmp_len = 0;
        bool complete = false;
        bool ok = decode_chunked_body(raw + body_off, avail, &tmp, &tmp_len, &complete, NULL);
        free(tmp);
        return ok && complete;
    }
    if (has_cl) {
        return avail >= cl;
    }
    return false;
}

static bool http_execute_native_once(const char *method,
                                     const VssParsedUrl *parsed,
                                     const VssHttpHeader *headers,
                                     size_t header_count,
                                     const char *body,
                                     size_t body_len,
                                     int timeout_ms,
                                     VssHttpResponse *out,
                                     char **out_error_msg) {
    vss_network_init();
    VSS_Socket sock = vss_socket_connect_timeout(parsed->host, parsed->port, timeout_ms);
    if (sock == VSS_INVALID_SOCKET) {
        char msg[320];
        snprintf(msg, sizeof(msg), "Failed to connect to %s:%d.", parsed->host, parsed->port);
        set_err(out_error_msg, msg);
        return false;
    }
    vss_socket_set_timeout(sock, timeout_ms);

    char *req = NULL;
    size_t req_len = 0, req_cap = 0;
    bool ok = buf_append_str(&req, &req_len, &req_cap, method) &&
              buf_append_str(&req, &req_len, &req_cap, " ") &&
              buf_append_str(&req, &req_len, &req_cap, parsed->path_and_query) &&
              buf_append_str(&req, &req_len, &req_cap, " HTTP/1.1\r\n");

    if (ok && !has_header_ci(headers, header_count, "Host")) {
        char host_hdr[512];
        bool is_ipv6 = (strchr(parsed->host, ':') != NULL);
        if (parsed->port == 80) {
            if (is_ipv6) snprintf(host_hdr, sizeof(host_hdr), "Host: [%s]\r\n", parsed->host);
            else snprintf(host_hdr, sizeof(host_hdr), "Host: %s\r\n", parsed->host);
        } else {
            if (is_ipv6) snprintf(host_hdr, sizeof(host_hdr), "Host: [%s]:%d\r\n", parsed->host, parsed->port);
            else snprintf(host_hdr, sizeof(host_hdr), "Host: %s:%d\r\n", parsed->host, parsed->port);
        }
        ok = buf_append_str(&req, &req_len, &req_cap, host_hdr);
    }
    if (ok && !has_header_ci(headers, header_count, "User-Agent")) {
        ok = buf_append_str(&req, &req_len, &req_cap, "User-Agent: VSS-HTTP/1.0\r\n");
    }
    if (ok && !has_header_ci(headers, header_count, "Accept")) {
        ok = buf_append_str(&req, &req_len, &req_cap, "Accept: */*\r\n");
    }
    if (ok && !has_header_ci(headers, header_count, "Connection")) {
        ok = buf_append_str(&req, &req_len, &req_cap, "Connection: close\r\n");
    }

    for (size_t i = 0; ok && i < header_count; i++) {
        if (http_strcasecmp(headers[i].key, "Content-Length") == 0) continue;
        ok = buf_append_str(&req, &req_len, &req_cap, headers[i].key) &&
             buf_append_str(&req, &req_len, &req_cap, ": ") &&
             buf_append_str(&req, &req_len, &req_cap, headers[i].value ? headers[i].value : "") &&
             buf_append_str(&req, &req_len, &req_cap, "\r\n");
    }

    bool need_cl = (body_len > 0) ||
                   (http_strcasecmp(method, "POST") == 0) ||
                   (http_strcasecmp(method, "PUT") == 0) ||
                   (http_strcasecmp(method, "PATCH") == 0);
    if (ok && need_cl) {
        char cl_hdr[64];
        snprintf(cl_hdr, sizeof(cl_hdr), "Content-Length: %zu\r\n", body_len);
        ok = buf_append_str(&req, &req_len, &req_cap, cl_hdr);
    }
    if (ok) {
        ok = buf_append_str(&req, &req_len, &req_cap, "\r\n");
    }
    if (ok && body && body_len > 0) {
        ok = buf_append(&req, &req_len, &req_cap, body, body_len);
    }
    if (!ok) {
        free(req);
        vss_socket_close(sock);
        set_err(out_error_msg, "Out of memory building HTTP request.");
        return false;
    }

    size_t sent_total = 0;
    while (sent_total < req_len) {
        int chunk = (req_len - sent_total > 65536u) ? 65536 : (int)(req_len - sent_total);
        int sent = vss_socket_send(sock, req + sent_total, chunk);
        if (sent <= 0) {
            free(req);
            vss_socket_close(sock);
            set_err(out_error_msg, "Failed sending HTTP request over socket.");
            return false;
        }
        sent_total += (size_t)sent;
    }
    free(req);

    bool is_head = (http_strcasecmp(method, "HEAD") == 0);
    size_t resp_cap = 8192;
    size_t resp_len = 0;
    char *resp_buf = (char *)malloc(resp_cap);
    if (!resp_buf) {
        vss_socket_close(sock);
        set_err(out_error_msg, "Out of memory reading HTTP response.");
        return false;
    }

    bool recv_err = false;
    for (;;) {
        if (resp_len + 8192 + 1 > resp_cap) {
            if (resp_cap >= VSS_HTTP_MAX_RESPONSE_BYTES) {
                free(resp_buf);
                vss_socket_close(sock);
                set_err(out_error_msg, "HTTP response exceeded maximum size limit.");
                return false;
            }
            size_t next_cap = resp_cap * 2;
            char *nb = (char *)realloc(resp_buf, next_cap);
            if (!nb) {
                free(resp_buf);
                vss_socket_close(sock);
                set_err(out_error_msg, "Out of memory reading HTTP response.");
                return false;
            }
            resp_buf = nb;
            resp_cap = next_cap;
        }
        int n = vss_socket_recv(sock, resp_buf + resp_len, 8192);
        if (n < 0) {
            recv_err = true;
            break;
        }
        if (n == 0) {
            break;
        }
        resp_len += (size_t)n;
        resp_buf[resp_len] = '\0';
        if (raw_response_complete(resp_buf, resp_len, is_head)) {
            break;
        }
    }
    vss_socket_close(sock);

    if (resp_len == 0 || (recv_err && !raw_response_complete(resp_buf, resp_len, is_head))) {
        free(resp_buf);
        set_err(out_error_msg, "HTTP request timed out or connection closed prematurely.");
        return false;
    }

    bool parsed_ok = vss_http_parse_response(resp_buf, resp_len, is_head, out, out_error_msg);
    free(resp_buf);
    return parsed_ok;
}

static bool http_execute_https_once(const char *method,
                                    const char *url,
                                    const VssHttpHeader *headers,
                                    size_t header_count,
                                    const char *body,
                                    size_t body_len,
                                    int timeout_ms,
                                    VssHttpResponse *out,
                                    char **out_error_msg) {
    /* Safe argv-vector curl invocation (no shell, no temp files, no buffer limits). */
    size_t max_argv = 16 + header_count * 2 + 4;
    const char **argv = (const char **)calloc(max_argv, sizeof(char *));
    char **owned = (char **)calloc(header_count + 2, sizeof(char *));
    if (!argv || !owned) {
        free(argv);
        free(owned);
        set_err(out_error_msg, "Out of memory preparing HTTPS request.");
        return false;
    }

    int timeout_sec = (timeout_ms + 999) / 1000;
    if (timeout_sec <= 0) timeout_sec = 1;
    char timeout_buf[32];
    snprintf(timeout_buf, sizeof(timeout_buf), "%d", timeout_sec);

    size_t argc = 0;
    size_t owned_count = 0;
    argv[argc++] = "curl";
    argv[argc++] = "-sS";
    argv[argc++] = "-i";
    argv[argc++] = "--max-time";
    argv[argc++] = timeout_buf;
    argv[argc++] = "-X";
    argv[argc++] = method;

    for (size_t i = 0; i < header_count; i++) {
        const char *val = headers[i].value ? headers[i].value : "";
        size_t hlen = strlen(headers[i].key) + 2 + strlen(val) + 1;
        char *hstr = (char *)malloc(hlen);
        if (!hstr) {
            for (size_t k = 0; k < owned_count; k++) free(owned[k]);
            free(owned);
            free(argv);
            set_err(out_error_msg, "Out of memory preparing HTTPS headers.");
            return false;
        }
        snprintf(hstr, hlen, "%s: %s", headers[i].key, val);
        owned[owned_count++] = hstr;
        argv[argc++] = "-H";
        argv[argc++] = hstr;
    }

    if (body && body_len > 0) {
        argv[argc++] = "--data-binary";
        argv[argc++] = "@-";
    }
    argv[argc++] = "--";
    argv[argc++] = url;
    argv[argc] = NULL;

    char *raw = NULL;
    size_t raw_len = 0;
    int exit_code = -1;
    bool exec_ok = vss_exec_argv_capture(argv, body, body_len, &raw, &raw_len, &exit_code);

    for (size_t k = 0; k < owned_count; k++) free(owned[k]);
    free(owned);
    free(argv);

    if (!exec_ok) {
        free(raw);
        set_err(out_error_msg, "Failed to invoke curl subprocess for HTTPS request.");
        return false;
    }
    if (exit_code != 0 || raw_len == 0) {
        free(raw);
        char msg[128];
        snprintf(msg, sizeof(msg), "HTTPS request failed (curl exit code %d).", exit_code);
        set_err(out_error_msg, msg);
        return false;
    }

    bool is_head = (http_strcasecmp(method, "HEAD") == 0);
    bool parsed_ok = vss_http_parse_response(raw, raw_len, is_head, out, out_error_msg);
    free(raw);
    return parsed_ok;
}

bool vss_http_request(const char *method,
                      const char *url,
                      const VssHttpHeader *headers,
                      size_t header_count,
                      const char *body,
                      size_t body_len,
                      const VssHttpOptions *options,
                      VssHttpResponse *out,
                      char **out_error_msg) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (out_error_msg) *out_error_msg = NULL;

    if (!vss_http_validate_method(method, out_error_msg)) return false;
    for (size_t i = 0; i < header_count; i++) {
        if (!vss_http_validate_header(headers[i].key, headers[i].value, out_error_msg)) {
            return false;
        }
    }

    int timeout_ms = (options && options->timeout_ms > 0) ? options->timeout_ms : VSS_HTTP_DEFAULT_TIMEOUT_MS;
    bool follow_redirects = options ? options->follow_redirects : true;
    int max_redirects = options ? options->max_redirects : VSS_HTTP_DEFAULT_MAX_REDIRECTS;
    if (max_redirects < 0) max_redirects = 0;
    if (max_redirects > 20) max_redirects = 20;

    char *cur_url = http_strdup(url);
    char *cur_method = http_strdup(method);
    const char *cur_body = body;
    size_t cur_body_len = body_len;

    /* Copy caller headers so we can strip Host/Content-Type on redirect if needed. */
    VssHttpHeader *cur_headers = NULL;
    size_t cur_header_count = header_count;
    if (header_count > 0) {
        cur_headers = (VssHttpHeader *)calloc(header_count, sizeof(VssHttpHeader));
        if (!cur_headers) {
            free(cur_url);
            free(cur_method);
            set_err(out_error_msg, "Out of memory.");
            return false;
        }
        for (size_t i = 0; i < header_count; i++) {
            cur_headers[i].key = http_strdup(headers[i].key);
            cur_headers[i].value = http_strdup(headers[i].value ? headers[i].value : "");
        }
    }

    bool ok = false;
    for (int hop = 0; hop <= max_redirects; hop++) {
        VssParsedUrl parsed;
        if (!vss_http_parse_url(cur_url, &parsed, out_error_msg)) {
            ok = false;
            break;
        }

        VssHttpResponse resp;
        memset(&resp, 0, sizeof(resp));
        if (strcmp(parsed.scheme, "http") == 0) {
            ok = http_execute_native_once(cur_method, &parsed, cur_headers, cur_header_count,
                                          cur_body, cur_body_len, timeout_ms, &resp, out_error_msg);
        } else {
            ok = http_execute_https_once(cur_method, cur_url, cur_headers, cur_header_count,
                                         cur_body, cur_body_len, timeout_ms, &resp, out_error_msg);
        }
        vss_http_parsed_url_free(&parsed);
        if (!ok) {
            vss_http_response_free(&resp);
            break;
        }

        bool is_redirect = follow_redirects &&
            (resp.status_code == 301 || resp.status_code == 302 ||
             resp.status_code == 303 || resp.status_code == 307 || resp.status_code == 308);
        const char *loc = is_redirect ? find_header_ci(resp.headers, resp.header_count, "Location") : NULL;
        if (is_redirect && loc && loc[0] != '\0') {
            if (hop == max_redirects) {
                vss_http_response_free(&resp);
                set_err(out_error_msg, "Exceeded maximum HTTP redirect limit.");
                ok = false;
                break;
            }
            char *next_url = vss_http_resolve_redirect_url(cur_url, loc);
            if (!next_url) {
                vss_http_response_free(&resp);
                set_err(out_error_msg, "Invalid redirect Location URL.");
                ok = false;
                break;
            }
            bool drop_body = false;
            if (resp.status_code == 303 && http_strcasecmp(cur_method, "HEAD") != 0) {
                drop_body = true;
            } else if ((resp.status_code == 301 || resp.status_code == 302) &&
                       http_strcasecmp(cur_method, "POST") == 0) {
                drop_body = true;
            }
            if (drop_body) {
                free(cur_method);
                cur_method = http_strdup("GET");
                cur_body = NULL;
                cur_body_len = 0;
            }
            /* Strip Host (and Content-Type if body dropped) on redirect */
            size_t write_idx = 0;
            for (size_t i = 0; i < cur_header_count; i++) {
                bool drop_hdr = (http_strcasecmp(cur_headers[i].key, "Host") == 0) ||
                                (drop_body && http_strcasecmp(cur_headers[i].key, "Content-Type") == 0);
                if (drop_hdr) {
                    free(cur_headers[i].key);
                    free(cur_headers[i].value);
                } else {
                    cur_headers[write_idx++] = cur_headers[i];
                }
            }
            cur_header_count = write_idx;

            free(cur_url);
            cur_url = next_url;
            vss_http_response_free(&resp);
            continue;
        }

        resp.final_url = http_strdup(cur_url);
        *out = resp;
        ok = true;
        break;
    }

    for (size_t i = 0; i < cur_header_count; i++) {
        free(cur_headers[i].key);
        free(cur_headers[i].value);
    }
    free(cur_headers);
    free(cur_url);
    free(cur_method);
    return ok;
}
