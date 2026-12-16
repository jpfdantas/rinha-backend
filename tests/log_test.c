#include "src/log.h"
#include "tests/test_harness.h"

static void test_format_event_json_escaping(void) {
    char buf[512];
    size_t n = log_format_event(
        buf,
        sizeof(buf),
        LOG_FORMAT_JSON,
        "2026-12-16T08:00:00.000Z",
        LOG_LEVEL_ERROR,
        "db",
        "query \"foo\"\nbar\\baz"
    );
    ASSERT_TRUE(n > 0);
    ASSERT_STR_EQ(
        "{\"ts\":\"2026-12-16T08:00:00.000Z\",\"level\":\"error\",\"component\":\"db\","
        "\"msg\":\"query \\\"foo\\\"\\nbar\\\\baz\"}",
        buf
    );
}

static void test_format_event_text(void) {
    char buf[256];
    size_t n = log_format_event(
        buf,
        sizeof(buf),
        LOG_FORMAT_TEXT,
        "2026-12-16T08:00:00.000Z",
        LOG_LEVEL_INFO,
        "server",
        "listening"
    );
    ASSERT_TRUE(n > 0);
    ASSERT_STR_EQ("2026-12-16T08:00:00.000Z info  [server] listening", buf);
}

static void test_format_http_json_and_text(void) {
    char buf[512];
    size_t n = log_format_http(
        buf,
        sizeof(buf),
        LOG_FORMAT_JSON,
        "2026-12-16T08:00:00.000Z",
        "POST",
        "/pessoas",
        201,
        4
    );
    ASSERT_TRUE(n > 0);
    ASSERT_STR_EQ(
        "{\"ts\":\"2026-12-16T08:00:00.000Z\",\"level\":\"info\",\"component\":\"http\","
        "\"method\":\"POST\",\"path\":\"/pessoas\",\"status\":201,\"latency_ms\":4}",
        buf
    );

    n = log_format_http(
        buf,
        sizeof(buf),
        LOG_FORMAT_TEXT,
        "2026-12-16T08:00:00.000Z",
        "GET",
        "/contagem-pessoas",
        200,
        1
    );
    ASSERT_TRUE(n > 0);
    ASSERT_STR_EQ(
        "2026-12-16T08:00:00.000Z info  [http] GET /contagem-pessoas status=200 latency_ms=1",
        buf
    );
}

int main(void) {
    RUN_TEST(test_format_event_json_escaping);
    RUN_TEST(test_format_event_text);
    RUN_TEST(test_format_http_json_and_text);
    TEST_SUMMARY();
}
