#include "src/buf.h"
#include "src/http.h"
#include "tests/test_harness.h"

static void test_request_parsing_and_pipelining(void) {
    const char first[] =
        "POST /items HTTP/1.1\r\n"
        "Host: localhost:9999\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 13\r\n"
        "\r\n"
        "{\"a\":\"hello\"}";
    const char raw[] =
        "POST /items HTTP/1.1\r\n"
        "Host: localhost:9999\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 13\r\n"
        "\r\n"
        "{\"a\":\"hello\"}"
        "GET /health HTTP/1.1\r\n"
        "Connection: close\r\n"
        "\r\n";
    size_t raw_len = sizeof(raw) - 1;
    size_t expected_first_len = sizeof(first) - 1;

    http_request_t req = {};
    ASSERT_EQ_INT(HTTP_PARSE_INCOMPLETE, http_parse_request(raw, expected_first_len - 1, &req));

    ASSERT_EQ_INT(HTTP_PARSE_OK, http_parse_request(raw, raw_len, &req));
    ASSERT_EQ_SIZE(4, req.method_len);
    ASSERT_TRUE(memcmp(req.method, "POST", 4) == 0);
    ASSERT_EQ_SIZE(6, req.path_len);
    ASSERT_TRUE(memcmp(req.path, "/items", 6) == 0);
    ASSERT_TRUE(req.keep_alive);
    ASSERT_EQ_SIZE(13, req.body_len);
    ASSERT_TRUE(memcmp(req.body, "{\"a\":\"hello\"}", 13) == 0);

    size_t first_len = req.total_len;
    ASSERT_EQ_INT(HTTP_PARSE_OK, http_parse_request(raw + first_len, raw_len - first_len, &req));
    ASSERT_EQ_SIZE(3, req.method_len);
    ASSERT_TRUE(memcmp(req.method, "GET", 3) == 0);
    ASSERT_EQ_SIZE(7, req.path_len);
    ASSERT_TRUE(memcmp(req.path, "/health", 7) == 0);
    ASSERT_FALSE(req.keep_alive);
    ASSERT_EQ_SIZE(raw_len - first_len, req.total_len);
}

static void test_headerless_request_and_query_slice(void) {
    const char raw[] = "GET /items?foo=1&q=Jos%C3%A9+C%23 HTTP/1.1\r\n\r\n";
    http_request_t req = {};
    ASSERT_EQ_INT(HTTP_PARSE_OK, http_parse_request(raw, sizeof(raw) - 1, &req));
    ASSERT_EQ_SIZE(6, req.path_len);
    ASSERT_TRUE(memcmp(req.path, "/items", 6) == 0);

    char val[128] = {};
    size_t val_len = 0;
    ASSERT_EQ_INT(HTTP_QUERY_OK, http_query_get_param(req.query, req.query_len, "q", val, sizeof(val), &val_len));
    ASSERT_STR_EQ("José C#", val);

    ASSERT_EQ_INT(HTTP_QUERY_MISSING, http_query_get_param(req.query, req.query_len, "missing", val, sizeof(val), &val_len));

    const char bad_nul[] = "q=a%00b";
    ASSERT_EQ_INT(HTTP_QUERY_INVALID, http_query_get_param(bad_nul, sizeof(bad_nul) - 1, "q", val, sizeof(val), &val_len));

    const char bad_hex[] = "q=%2G";
    ASSERT_EQ_INT(HTTP_QUERY_INVALID, http_query_get_param(bad_hex, sizeof(bad_hex) - 1, "q", val, sizeof(val), &val_len));
}

static void test_chunked_body(void) {
    const char raw[] =
        "POST /items HTTP/1.1\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5\r\nhello\r\n"
        "6;ext=1\r\n world\r\n"
        "0\r\n\r\n";

    http_request_t req = {};
    ASSERT_EQ_INT(HTTP_PARSE_OK, http_parse_request(raw, sizeof(raw) - 1, &req));
    ASSERT_TRUE(req.body_is_decoded);
    ASSERT_EQ_SIZE(11, req.body_len);
    ASSERT_STR_EQ("hello world", req.body);
    ASSERT_EQ_SIZE(sizeof(raw) - 1, req.total_len);
}

static void test_smuggling_guard(void) {
    const char conflict_len_te[] =
        "POST /items HTTP/1.1\r\n"
        "Content-Length: 2\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n0\r\n\r\n";
    http_request_t req = {};
    ASSERT_EQ_INT(HTTP_PARSE_ERROR, http_parse_request(conflict_len_te, sizeof(conflict_len_te) - 1, &req));
    ASSERT_EQ_INT(400, req.error_status);
    ASSERT_EQ_SIZE(0, req.total_len);
}

static void test_response_builders(void) {
    buf_t out;
    buf_init(&out, 1024);

    ASSERT_TRUE(http_build_empty_response(&out, 201, "/pessoas/abc", true));
    ASSERT_TRUE(buf_append_char(&out, '\0'));
    ASSERT_STR_EQ(
        "HTTP/1.1 201 Created\r\n"
        "Location: /pessoas/abc\r\n"
        "Content-Length: 0\r\n"
        "Connection: keep-alive\r\n"
        "\r\n",
        out.data
    );

    ASSERT_TRUE(http_build_response(&out, 200, "text/plain; charset=utf-8", "42", 2, false));
    ASSERT_TRUE(buf_append_char(&out, '\0'));
    ASSERT_STR_EQ(
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: 2\r\n"
        "Connection: close\r\n"
        "\r\n42",
        out.data
    );

    buf_free(&out);
}

int main(void) {
    RUN_TEST(test_request_parsing_and_pipelining);
    RUN_TEST(test_headerless_request_and_query_slice);
    RUN_TEST(test_chunked_body);
    RUN_TEST(test_smuggling_guard);
    RUN_TEST(test_response_builders);
    TEST_SUMMARY();
}
