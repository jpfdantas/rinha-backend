#include "src/http.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "src/util.h"

[[nodiscard]] static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

[[nodiscard]] static bool starts_with_ci(const char *s, size_t len, const char *prefix) {
    size_t plen = strlen(prefix);
    if (len < plen) {
        return false;
    }
    return strncasecmp(s, prefix, plen) == 0;
}

[[nodiscard]] static bool equals_ci(const char *s, size_t len, const char *lit) {
    size_t llen = strlen(lit);
    return len == llen && strncasecmp(s, lit, llen) == 0;
}

[[nodiscard]] static const char *trim_ows_left(const char *s, size_t *len) {
    while (*len > 0 && (*s == ' ' || *s == '\t')) {
        s++;
        (*len)--;
    }
    return s;
}

static void trim_ows_right(const char *s, size_t *len) {
    while (*len > 0 && (s[*len - 1] == ' ' || s[*len - 1] == '\t')) {
        (*len)--;
    }
}

bool http_url_decode(
    const char *src,
    size_t len,
    char *dst,
    size_t dst_cap,
    size_t *out_len
) {
    if (src == nullptr || dst == nullptr || out_len == nullptr || dst_cap == 0) {
        return false;
    }
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        char decoded = src[i];
        if (decoded == '+') {
            decoded = ' ';
        } else if (decoded == '%') {
            if (i + 2 >= len) {
                return false;
            }
            int hi = hex_value(src[i + 1]);
            int lo = hex_value(src[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            unsigned char byte = (unsigned char)((hi << 4) | lo);
            if (byte == 0x00) {
                return false;
            }
            decoded = (char)byte;
            i += 2;
        } else if (decoded == '\0') {
            return false;
        }

        if (pos + 1 >= dst_cap) {
            return false;
        }
        dst[pos++] = decoded;
    }
    dst[pos] = '\0';
    *out_len = pos;
    return true;
}

http_query_status_t http_query_get_param(
    const char *query,
    size_t query_len,
    const char *name,
    char *dst,
    size_t dst_cap,
    size_t *out_len
) {
    if (name == nullptr || dst == nullptr || out_len == nullptr || dst_cap == 0) {
        return HTTP_QUERY_INVALID;
    }
    if (query == nullptr || query_len == 0) {
        return HTTP_QUERY_MISSING;
    }

    size_t name_len = strlen(name);
    http_query_status_t result = HTTP_QUERY_MISSING;
    size_t pos = 0;

    while (pos < query_len) {
        const char *amp = memchr(query + pos, '&', query_len - pos);
        size_t part_len = amp != nullptr ? (size_t)(amp - (query + pos)) : (query_len - pos);
        const char *part = query + pos;

        const char *eq = memchr(part, '=', part_len);
        if (eq != nullptr) {
            size_t key_len = (size_t)(eq - part);
            if (key_len == name_len && memcmp(part, name, name_len) == 0) {
                const char *val = eq + 1;
                size_t val_len = part_len - key_len - 1;
                if (!http_url_decode(val, val_len, dst, dst_cap, out_len)) {
                    return HTTP_QUERY_INVALID;
                }
                size_t chars = 0;
                if (!utf8_codepoint_len(dst, *out_len, &chars)) {
                    return HTTP_QUERY_INVALID;
                }
                result = HTTP_QUERY_OK;
            }
        }

        if (amp == nullptr) {
            break;
        }
        pos += part_len + 1;
    }
    return result;
}

[[nodiscard]] static bool parse_content_length(const char *s, size_t len, size_t *out) {
    if (len == 0) {
        return false;
    }
    size_t val = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        size_t digit = (size_t)(s[i] - '0');
        if (val > (HTTP_MAX_BODY_BYTES - digit) / 10) {
            return false;
        }
        val = val * 10 + digit;
    }
    *out = val;
    return true;
}

[[nodiscard]] static http_parse_status_t parse_chunked_body(
    const char *data,
    size_t len,
    size_t body_offset,
    http_request_t *req
) {
    size_t pos = body_offset;
    size_t out_len = 0;

    for (;;) {
        const char *line_start = data + pos;
        size_t rem = len - pos;
        const char *crlf = nullptr;
        for (size_t i = 0; i + 1 < rem; i++) {
            if (line_start[i] == '\r' && line_start[i + 1] == '\n') {
                crlf = line_start + i;
                break;
            }
        }
        if (crlf == nullptr) {
            if (rem > 1024) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            return HTTP_PARSE_INCOMPLETE;
        }

        size_t line_len = (size_t)(crlf - line_start);
        const char *semi = memchr(line_start, ';', line_len);
        size_t hex_len = semi != nullptr ? (size_t)(semi - line_start) : line_len;
        trim_ows_right(line_start, &hex_len);
        if (hex_len == 0) {
            req->error_status = 400;
            return HTTP_PARSE_ERROR;
        }

        size_t chunk_size = 0;
        for (size_t i = 0; i < hex_len; i++) {
            int hv = hex_value(line_start[i]);
            if (hv < 0) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            if (chunk_size > (HTTP_MAX_BODY_BYTES - (size_t)hv) / 16) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            chunk_size = chunk_size * 16 + (size_t)hv;
        }

        pos = (size_t)(crlf - data) + 2;

        if (chunk_size == 0) {
            for (;;) {
                if (len - pos < 2) {
                    return HTTP_PARSE_INCOMPLETE;
                }
                if (data[pos] == '\r' && data[pos + 1] == '\n') {
                    pos += 2;
                    req->decoded_body[out_len] = '\0';
                    req->body = req->decoded_body;
                    req->body_len = out_len;
                    req->body_is_decoded = true;
                    req->total_len = pos;
                    return HTTP_PARSE_OK;
                }
                const char *tr_end = nullptr;
                for (size_t i = pos; i + 1 < len; i++) {
                    if (data[i] == '\r' && data[i + 1] == '\n') {
                        tr_end = data + i;
                        break;
                    }
                }
                if (tr_end == nullptr) {
                    if (len - pos > HTTP_MAX_HEADER_BYTES) {
                        req->error_status = 400;
                        return HTTP_PARSE_ERROR;
                    }
                    return HTTP_PARSE_INCOMPLETE;
                }
                pos = (size_t)(tr_end - data) + 2;
            }
        }

        if (out_len > HTTP_MAX_BODY_BYTES - chunk_size) {
            req->error_status = 400;
            return HTTP_PARSE_ERROR;
        }
        if (len - pos < chunk_size + 2) {
            return HTTP_PARSE_INCOMPLETE;
        }
        if (data[pos + chunk_size] != '\r' || data[pos + chunk_size + 1] != '\n') {
            req->error_status = 400;
            return HTTP_PARSE_ERROR;
        }
        memcpy(req->decoded_body + out_len, data + pos, chunk_size);
        out_len += chunk_size;
        pos += chunk_size + 2;
    }
}

http_parse_status_t http_parse_request(const char *data, size_t len, http_request_t *req) {
    if (req == nullptr) {
        return HTTP_PARSE_ERROR;
    }
    *req = (http_request_t){};

    if (len == 0) {
        return HTTP_PARSE_INCOMPLETE;
    }

    size_t header_end = 0;
    bool found_end = false;
    size_t scan_limit = len < HTTP_MAX_HEADER_BYTES ? len : HTTP_MAX_HEADER_BYTES;
    if (scan_limit >= 4) {
        for (size_t i = 0; i + 3 < scan_limit; i++) {
            if (data[i] == '\r' && data[i + 1] == '\n' &&
                data[i + 2] == '\r' && data[i + 3] == '\n') {
                header_end = i;
                found_end = true;
                break;
            }
        }
    }
    if (!found_end) {
        if (len >= HTTP_MAX_HEADER_BYTES) {
            req->error_status = 400;
            return HTTP_PARSE_ERROR;
        }
        return HTTP_PARSE_INCOMPLETE;
    }

    size_t body_offset = header_end + 4;

    // Include the trailing CRLF at header_end so headerless requests match.
    size_t head_with_crlf = header_end + 2;
    const char *line_end = memchr(data, '\r', head_with_crlf);
    if (line_end == nullptr ||
        (size_t)(line_end - data) + 1 >= head_with_crlf ||
        line_end[1] != '\n') {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }
    size_t req_line_len = (size_t)(line_end - data);

    const char *sp1 = memchr(data, ' ', req_line_len);
    if (sp1 == nullptr || sp1 == data) {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }
    const char *method = data;
    size_t method_len = (size_t)(sp1 - data);

    const char *target_start = sp1 + 1;
    size_t after_method_len = req_line_len - method_len - 1;
    const char *sp2 = memchr(target_start, ' ', after_method_len);
    if (sp2 == nullptr || sp2 == target_start) {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }
    const char *target = target_start;
    size_t target_len = (size_t)(sp2 - target_start);
    if (target_len == 0 || target[0] != '/') {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }

    const char *version = sp2 + 1;
    size_t version_len = req_line_len - (size_t)(version - data);
    bool is_http11 = version_len == 8 && memcmp(version, "HTTP/1.1", 8) == 0;
    bool is_http10 = version_len == 8 && memcmp(version, "HTTP/1.0", 8) == 0;
    if (!is_http11 && !is_http10) {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }
    req->keep_alive = is_http11;

    bool has_content_length = false;
    size_t content_length = 0;
    bool is_chunked = false;

    size_t pos = req_line_len + 2;
    while (pos < header_end) {
        const char *hstart = data + pos;
        size_t hrem = header_end - pos;
        const char *hcrlf = nullptr;
        for (size_t i = 0; i + 1 < hrem; i++) {
            if (hstart[i] == '\r' && hstart[i + 1] == '\n') {
                hcrlf = hstart + i;
                break;
            }
        }
        size_t hline_len = hcrlf != nullptr ? (size_t)(hcrlf - hstart) : hrem;
        const char *colon = memchr(hstart, ':', hline_len);
        if (colon == nullptr || colon == hstart) {
            req->error_status = 400;
            return HTTP_PARSE_ERROR;
        }

        size_t name_len = (size_t)(colon - hstart);
        const char *val = colon + 1;
        size_t val_len = hline_len - name_len - 1;
        val = trim_ows_left(val, &val_len);
        trim_ows_right(val, &val_len);

        if (equals_ci(hstart, name_len, "Content-Length")) {
            size_t parsed = 0;
            if (!parse_content_length(val, val_len, &parsed)) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            if (has_content_length && parsed != content_length) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            has_content_length = true;
            content_length = parsed;
        } else if (equals_ci(hstart, name_len, "Transfer-Encoding")) {
            if (!equals_ci(val, val_len, "chunked")) {
                req->error_status = 400;
                return HTTP_PARSE_ERROR;
            }
            is_chunked = true;
        } else if (equals_ci(hstart, name_len, "Connection")) {
            if (starts_with_ci(val, val_len, "close")) {
                req->keep_alive = false;
            } else if (starts_with_ci(val, val_len, "keep-alive")) {
                req->keep_alive = true;
            }
        }

        if (hcrlf == nullptr) {
            break;
        }
        pos += hline_len + 2;
    }

    if (has_content_length && is_chunked) {
        req->error_status = 400;
        return HTTP_PARSE_ERROR;
    }

    if (is_chunked) {
        http_parse_status_t st = parse_chunked_body(data, len, body_offset, req);
        if (st != HTTP_PARSE_OK) {
            return st;
        }
    } else {
        if (len - body_offset < content_length) {
            return HTTP_PARSE_INCOMPLETE;
        }
        req->body = data + body_offset;
        req->body_len = content_length;
        req->body_is_decoded = false;
        req->total_len = body_offset + content_length;
    }

    req->method = method;
    req->method_len = method_len;
    req->target = target;
    req->target_len = target_len;

    const char *qmark = memchr(target, '?', target_len);
    if (qmark != nullptr) {
        req->path = target;
        req->path_len = (size_t)(qmark - target);
        req->query = qmark + 1;
        req->query_len = target_len - req->path_len - 1;
    } else {
        req->path = target;
        req->path_len = target_len;
        req->query = nullptr;
        req->query_len = 0;
    }
    return HTTP_PARSE_OK;
}

[[nodiscard]] static const char *status_reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 422: return "Unprocessable Entity";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default:  return "Error";
    }
}

bool http_build_empty_response(buf_t *out, int status, const char *location, bool keep_alive) {
    if (out == nullptr) {
        return false;
    }
    buf_reset(out);

    char header[512] = {};
    int n = 0;
    if (location != nullptr) {
        n = snprintf(
            header,
            sizeof(header),
            "HTTP/1.1 %d %s\r\n"
            "Location: %s\r\n"
            "Content-Length: 0\r\n"
            "Connection: %s\r\n"
            "\r\n",
            status,
            status_reason(status),
            location,
            keep_alive ? "keep-alive" : "close"
        );
    } else {
        n = snprintf(
            header,
            sizeof(header),
            "HTTP/1.1 %d %s\r\n"
            "Content-Length: 0\r\n"
            "Connection: %s\r\n"
            "\r\n",
            status,
            status_reason(status),
            keep_alive ? "keep-alive" : "close"
        );
    }
    if (n <= 0 || (size_t)n >= sizeof(header)) {
        return false;
    }
    return buf_append(out, header, (size_t)n);
}

bool http_build_response(
    buf_t *out,
    int status,
    const char *content_type,
    const char *body,
    size_t body_len,
    bool keep_alive
) {
    if (out == nullptr || content_type == nullptr || (body_len > 0 && body == nullptr)) {
        return false;
    }
    buf_reset(out);

    char header[512] = {};
    int n = snprintf(
        header,
        sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: %s\r\n"
        "\r\n",
        status,
        status_reason(status),
        content_type,
        body_len,
        keep_alive ? "keep-alive" : "close"
    );
    if (n <= 0 || (size_t)n >= sizeof(header)) {
        return false;
    }
    if (!buf_append(out, header, (size_t)n)) {
        return false;
    }
    return buf_append(out, body, body_len);
}
