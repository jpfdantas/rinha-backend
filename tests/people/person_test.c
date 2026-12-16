#include "src/buf.h"
#include "src/people/person.h"
#include "tests/test_harness.h"

static void test_parse_valid_full(void) {
    const char body[] =
        "{\"apelido\":\"josé\",\"nome\":\"José Roberto\",\"nascimento\":\"2000-10-01\","
        "\"stack\":[\"C23\",\"Postgres\"]}";
    person_input_t in = {};
    int status = 0;
    ASSERT_TRUE(person_parse_create_json(body, sizeof(body) - 1, &in, &status));
    ASSERT_STR_EQ("josé", in.nickname);
    ASSERT_STR_EQ("José Roberto", in.name);
    ASSERT_STR_EQ("2000-10-01", in.birth_date);
    ASSERT_TRUE(in.has_stack);
    ASSERT_EQ_SIZE(2, in.stack_count);
    ASSERT_STR_EQ("C23", in.stack[0]);
    ASSERT_STR_EQ("Postgres", in.stack[1]);
}

static void test_parse_valid_null_and_omitted_stack(void) {
    const char body_null[] =
        "{\"apelido\":\"ana\",\"nome\":\"Ana Silva\",\"nascimento\":\"1995-05-20\",\"stack\":null}";
    person_input_t in = {};
    int status = 0;
    ASSERT_TRUE(person_parse_create_json(body_null, sizeof(body_null) - 1, &in, &status));
    ASSERT_FALSE(in.has_stack);
    ASSERT_EQ_SIZE(0, in.stack_count);

    const char body_omitted[] =
        "{\"apelido\":\"bia\",\"nome\":\"Bia Souza\",\"nascimento\":\"1990-01-02\"}";
    ASSERT_TRUE(person_parse_create_json(body_omitted, sizeof(body_omitted) - 1, &in, &status));
    ASSERT_FALSE(in.has_stack);

    const char body_empty_arr[] =
        "{\"apelido\":\"leo\",\"nome\":\"Leo Lima\",\"nascimento\":\"1992-03-04\",\"stack\":[]}";
    ASSERT_TRUE(person_parse_create_json(body_empty_arr, sizeof(body_empty_arr) - 1, &in, &status));
    ASSERT_TRUE(in.has_stack);
    ASSERT_EQ_SIZE(0, in.stack_count);
}

static void test_parse_400_cases(void) {
    person_input_t in = {};
    int status = 0;

    const char bad_json[] = "{\"apelido\":\"x\"";
    ASSERT_FALSE(person_parse_create_json(bad_json, sizeof(bad_json) - 1, &in, &status));
    ASSERT_EQ_INT(400, status);

    const char arr_root[] = "[1,2,3]";
    ASSERT_FALSE(person_parse_create_json(arr_root, sizeof(arr_root) - 1, &in, &status));
    ASSERT_EQ_INT(400, status);

    const char num_name[] =
        "{\"apelido\":\"x\",\"nome\":123,\"nascimento\":\"2000-01-01\"}";
    ASSERT_FALSE(person_parse_create_json(num_name, sizeof(num_name) - 1, &in, &status));
    ASSERT_EQ_INT(400, status);

    const char bad_stack_elem[] =
        "{\"apelido\":\"x\",\"nome\":\"y\",\"nascimento\":\"2000-01-01\",\"stack\":[1,\"C\"]}";
    ASSERT_FALSE(person_parse_create_json(bad_stack_elem, sizeof(bad_stack_elem) - 1, &in, &status));
    ASSERT_EQ_INT(400, status);

    const char bad_stack_type[] =
        "{\"apelido\":\"x\",\"nome\":\"y\",\"nascimento\":\"2000-01-01\",\"stack\":\"C\"}";
    ASSERT_FALSE(person_parse_create_json(bad_stack_type, sizeof(bad_stack_type) - 1, &in, &status));
    ASSERT_EQ_INT(400, status);
}

static void test_parse_422_cases(void) {
    person_input_t in = {};
    int status = 0;

    const char null_nickname[] =
        "{\"apelido\":null,\"nome\":\"Ana\",\"nascimento\":\"2000-01-01\"}";
    ASSERT_FALSE(person_parse_create_json(null_nickname, sizeof(null_nickname) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);

    const char missing_name[] =
        "{\"apelido\":\"ana\",\"nascimento\":\"2000-01-01\"}";
    ASSERT_FALSE(person_parse_create_json(missing_name, sizeof(missing_name) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);

    const char long_nickname[] =
        "{\"apelido\":\"123456789012345678901234567890123\",\"nome\":\"Ana\",\"nascimento\":\"2000-01-01\"}";
    ASSERT_FALSE(person_parse_create_json(long_nickname, sizeof(long_nickname) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);

    const char bad_date[] =
        "{\"apelido\":\"ana\",\"nome\":\"Ana\",\"nascimento\":\"2023-02-29\"}";
    ASSERT_FALSE(person_parse_create_json(bad_date, sizeof(bad_date) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);

    const char empty_stack_item[] =
        "{\"apelido\":\"ana\",\"nome\":\"Ana\",\"nascimento\":\"2000-01-01\",\"stack\":[\"\"]}";
    ASSERT_FALSE(person_parse_create_json(empty_stack_item, sizeof(empty_stack_item) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);

    const char null_stack_item[] =
        "{\"apelido\":\"ana\",\"nome\":\"Ana\",\"nascimento\":\"2000-01-01\",\"stack\":[null]}";
    ASSERT_FALSE(person_parse_create_json(null_stack_item, sizeof(null_stack_item) - 1, &in, &status));
    ASSERT_EQ_INT(422, status);
}

static void test_parse_utf8_codepoint_limit(void) {
    char body[512] = {};
    int n = snprintf(
        body,
        sizeof(body),
        "{\"apelido\":\""
        "éééééééééééééééééééééééééééééééé"
        "\",\"nome\":\"Valid\",\"nascimento\":\"2000-01-01\"}"
    );
    ASSERT_TRUE(n > 0);
    person_input_t in = {};
    int status = 0;
    ASSERT_TRUE(person_parse_create_json(body, (size_t)n, &in, &status));
}

static void test_serialize_person_and_list(void) {
    buf_t out;
    buf_init(&out, 4096);

    person_view_t views[2] = {
        {
            .id = "550e8400-e29b-41d4-a716-446655440000",
            .nickname = "z\"e",
            .name = "José",
            .birth_date = "2000-10-01",
            .stack_json = "[\"C23\",\"NULL\"]",
        },
        {
            .id = "550e8400-e29b-41d4-a716-446655440001",
            .nickname = "ana",
            .name = "Ana",
            .birth_date = "1998-02-15",
            .stack_json = nullptr,
        },
    };

    ASSERT_TRUE(person_serialize_json(&views[0], &out));
    ASSERT_TRUE(buf_append_char(&out, '\0'));
    ASSERT_STR_EQ(
        "{\"id\":\"550e8400-e29b-41d4-a716-446655440000\",\"apelido\":\"z\\\"e\","
        "\"nome\":\"José\",\"nascimento\":\"2000-10-01\",\"stack\":[\"C23\",\"NULL\"]}",
        out.data
    );

    ASSERT_TRUE(person_serialize_list_json(views, 2, &out));
    ASSERT_TRUE(buf_append_char(&out, '\0'));
    ASSERT_STR_EQ(
        "[{\"id\":\"550e8400-e29b-41d4-a716-446655440000\",\"apelido\":\"z\\\"e\","
        "\"nome\":\"José\",\"nascimento\":\"2000-10-01\",\"stack\":[\"C23\",\"NULL\"]},"
        "{\"id\":\"550e8400-e29b-41d4-a716-446655440001\",\"apelido\":\"ana\","
        "\"nome\":\"Ana\",\"nascimento\":\"1998-02-15\",\"stack\":null}]",
        out.data
    );

    ASSERT_TRUE(person_serialize_list_json(nullptr, 0, &out));
    ASSERT_TRUE(buf_append_char(&out, '\0'));
    ASSERT_STR_EQ("[]", out.data);

    buf_free(&out);
}

int main(void) {
    RUN_TEST(test_parse_valid_full);
    RUN_TEST(test_parse_valid_null_and_omitted_stack);
    RUN_TEST(test_parse_400_cases);
    RUN_TEST(test_parse_422_cases);
    RUN_TEST(test_parse_utf8_codepoint_limit);
    RUN_TEST(test_serialize_person_and_list);
    TEST_SUMMARY();
}
