#ifndef VSS_HTTP_CLIENT_H
#define VSS_HTTP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *key;
    char *value;
} VssHttpHeader;

typedef struct {
    int status_code;
    char *body;
    size_t body_len;
    VssHttpHeader *headers;
    size_t header_count;
    char *final_url;
} VssHttpResponse;

typedef struct {
    char *scheme;
    char *host;
    int port;
    char *path_and_query;
} VssParsedUrl;

typedef struct {
    int timeout_ms;
    bool follow_redirects;
    int max_redirects;
} VssHttpOptions;

bool vss_http_parse_url(const char *url, VssParsedUrl *out, char **out_error_msg);
void vss_http_parsed_url_free(VssParsedUrl *u);

bool vss_http_validate_method(const char *method, char **out_error_msg);
bool vss_http_validate_header(const char *name, const char *value, char **out_error_msg);

char *vss_http_url_encode(const char *input);
char *vss_http_url_decode(const char *input);
char *vss_http_resolve_redirect_url(const char *current_url, const char *location);

bool vss_http_parse_response(const char *raw, size_t raw_len, bool is_head,
                             VssHttpResponse *out, char **out_error_msg);

bool vss_http_request(const char *method,
                      const char *url,
                      const VssHttpHeader *headers,
                      size_t header_count,
                      const char *body,
                      size_t body_len,
                      const VssHttpOptions *options,
                      VssHttpResponse *out,
                      char **out_error_msg);

void vss_http_response_free(VssHttpResponse *res);

#endif
