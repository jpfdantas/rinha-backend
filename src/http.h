#ifndef RINHA_HTTP_H
#define RINHA_HTTP_H

#include <stddef.h>

#include "src/buf.h"

constexpr size_t HTTP_MAX_HEADER_BYTES = 16384;
constexpr size_t HTTP_MAX_BODY_BYTES = 65536;

typedef enum {
    HTTP_PARSE_INCOMPLETE = 0,
    HTTP_PARSE_OK,
    HTTP_PARSE_ERROR,
} http_parse_status_t;

typedef enum {
    HTTP_QUERY_MISSING = 0,
    HTTP_QUERY_OK,
    HTTP_QUERY_INVALID,
} http_query_status_t;

typedef struct {
    const char *method;
    size_t method_len;
    const char *target;
    size_t target_len;
    const char *path;
    size_t path_len;
    const char *query;
    size_t query_len;
    bool keep_alive;
    size_t total_len;          // Bytes consumed from the raw read buffer.
    const char *body;          // Valid only when !body_is_decoded; otherwise points to decoded_body.
    size_t body_len;
    bool body_is_decoded;
    char decoded_body[HTTP_MAX_BODY_BYTES + 1];
    int error_status;          // Populated on HTTP_PARSE_ERROR.
} http_request_t;

// Parses one HTTP/1.x request from [data, data + len) without domain routing.
[[nodiscard]] http_parse_status_t http_parse_request(
    const char *data,
    size_t len,
    http_request_t *req
);

[[nodiscard]] bool http_url_decode(
    const char *src,
    size_t len,
    char *dst,
    size_t dst_cap,
    size_t *out_len
);

// Extracts and URL-decodes a query parameter (last occurrence wins).
// Rejects invalid percent-encoding, embedded NULs, and invalid UTF-8.
[[nodiscard]] http_query_status_t http_query_get_param(
    const char *query,
    size_t query_len,
    const char *name,
    char *dst,
    size_t dst_cap,
    size_t *out_len
);

[[nodiscard]] bool http_build_empty_response(
    buf_t *out,
    int status,
    const char *location,
    bool keep_alive
);

[[nodiscard]] bool http_build_response(
    buf_t *out,
    int status,
    const char *content_type,
    const char *body,
    size_t body_len,
    bool keep_alive
);

#endif
