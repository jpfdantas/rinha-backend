#include "src/buf.h"
#include "src/util.h"
#include "tests/test_harness.h"

static void test_utf8_valid_and_codepoints(void) {
    size_t chars = 0;
    ASSERT_TRUE(utf8_codepoint_len("abc", 3, &chars));
    ASSERT_EQ_SIZE(3, chars);

    // "José" -> 4 codepoints, 5 bytes.
    const char jose[] = "Jos\xC3\xA9";
    ASSERT_TRUE(utf8_codepoint_len(jose, sizeof(jose) - 1, &chars));
    ASSERT_EQ_SIZE(4, chars);

    // 4-byte emoji (U+1F680) -> 1 codepoint, 4 bytes.
    const char rocket[] = "\xF0\x9F\x9A\x80";
    ASSERT_TRUE(utf8_codepoint_len(rocket, sizeof(rocket) - 1, &chars));
    ASSERT_EQ_SIZE(1, chars);
}

static void test_utf8_invalid_sequences(void) {
    size_t chars = 0;
    const char nul[] = {'a', '\0', 'b'};
    ASSERT_FALSE(utf8_codepoint_len(nul, sizeof(nul), &chars));
    const char overlong[] = {'\xC0', '\xAF'};
    ASSERT_FALSE(utf8_codepoint_len(overlong, sizeof(overlong), &chars));
    const char trunc[] = {'\xE2', '\x82'};
    ASSERT_FALSE(utf8_codepoint_len(trunc, sizeof(trunc), &chars));
    const char surrogate[] = {'\xED', '\xA0', '\x80'};
    ASSERT_FALSE(utf8_codepoint_len(surrogate, sizeof(surrogate), &chars));
    const char too_high[] = {'\xF4', '\x90', '\x80', '\x80'};
    ASSERT_FALSE(utf8_codepoint_len(too_high, sizeof(too_high), &chars));
}

static void test_dates_iso(void) {
    ASSERT_TRUE(is_valid_date_iso("2000-10-01", 10));
    ASSERT_TRUE(is_valid_date_iso("2000-02-29", 10));
    ASSERT_TRUE(is_valid_date_iso("2024-02-29", 10));
    ASSERT_TRUE(is_valid_date_iso("1999-12-31", 10));

    ASSERT_FALSE(is_valid_date_iso("1900-02-29", 10));
    ASSERT_FALSE(is_valid_date_iso("2023-02-29", 10));
    ASSERT_FALSE(is_valid_date_iso("2023-04-31", 10));
    ASSERT_FALSE(is_valid_date_iso("2023-13-01", 10));
    ASSERT_FALSE(is_valid_date_iso("2023-00-10", 10));
    ASSERT_FALSE(is_valid_date_iso("2023-01-00", 10));
    ASSERT_FALSE(is_valid_date_iso("0000-01-01", 10));
    ASSERT_FALSE(is_valid_date_iso("01-10-2000", 10));
    ASSERT_FALSE(is_valid_date_iso("2000-10-1", 9));
}

static void test_uuid_validation_and_generation(void) {
    ASSERT_TRUE(is_valid_uuid("550e8400-e29b-41d4-a716-446655440000", 36));
    ASSERT_TRUE(is_valid_uuid("550E8400-E29B-41D4-A716-446655440000", 36));
    ASSERT_FALSE(is_valid_uuid("550e8400-e29b-41d4-a716-44665544000g", 36));
    ASSERT_FALSE(is_valid_uuid("550e8400e29b41d4a716446655440000", 32));
    ASSERT_FALSE(is_valid_uuid("not-a-uuid", 10));

    char a[UTIL_UUID_LEN + 1] = {};
    char b[UTIL_UUID_LEN + 1] = {};
    ASSERT_TRUE(uuid_generate_v4(a));
    ASSERT_TRUE(uuid_generate_v4(b));
    ASSERT_TRUE(is_valid_uuid(a, UTIL_UUID_LEN));
    ASSERT_TRUE(is_valid_uuid(b, UTIL_UUID_LEN));
    ASSERT_EQ_INT('4', a[14]);
    ASSERT_TRUE(a[19] == '8' || a[19] == '9' || a[19] == 'a' || a[19] == 'b');
    ASSERT_TRUE(strcmp(a, b) != 0);
}

static void test_escape_like_pattern(void) {
    buf_t out;
    buf_init(&out, 1024);

    ASSERT_TRUE(escape_like_pattern("Node", 4, &out));
    ASSERT_STR_EQ("%Node%", out.data);

    ASSERT_TRUE(escape_like_pattern("100%_\\x", 7, &out));
    ASSERT_STR_EQ("%100\\%\\_\\\\x%", out.data);

    buf_free(&out);
}

static void test_pg_array_format(void) {
    buf_t out;
    buf_init(&out, 1024);

    ASSERT_TRUE(pg_array_format(nullptr, 0, &out));
    ASSERT_STR_EQ("{}", out.data);

    const char *items[] = {"C23", "PostgreSQL", "NULL", "a,b\"c\\d", "{x}"};
    ASSERT_TRUE(pg_array_format(items, 5, &out));
    ASSERT_STR_EQ("{\"C23\",\"PostgreSQL\",\"NULL\",\"a,b\\\"c\\\\d\",\"{x}\"}", out.data);

    buf_free(&out);
}

int main(void) {
    RUN_TEST(test_utf8_valid_and_codepoints);
    RUN_TEST(test_utf8_invalid_sequences);
    RUN_TEST(test_dates_iso);
    RUN_TEST(test_uuid_validation_and_generation);
    RUN_TEST(test_escape_like_pattern);
    RUN_TEST(test_pg_array_format);
    TEST_SUMMARY();
}
