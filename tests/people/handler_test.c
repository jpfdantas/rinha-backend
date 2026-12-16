#include "src/http.h"
#include "src/people/handler.h"
#include "tests/test_harness.h"

static void match_raw(const char *raw, people_route_match_t *out) {
    http_request_t req = {};
    ASSERT_EQ_INT(HTTP_PARSE_OK, http_parse_request(raw, strlen(raw), &req));
    people_match_route(&req, out);
}

static void test_create_and_count_routes(void) {
    people_route_match_t m = {};
    match_raw("POST /pessoas HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_CREATE, m.route);

    match_raw("GET /contagem-pessoas HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_COUNT, m.route);

    match_raw("POST /contagem-pessoas HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_METHOD_NOT_ALLOWED, m.route);

    match_raw("DELETE /pessoas HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_METHOD_NOT_ALLOWED, m.route);

    match_raw("GET /other HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_NOT_FOUND, m.route);
}

static void test_get_by_id_routes(void) {
    people_route_match_t m = {};
    match_raw("GET /pessoas/550e8400-e29b-41d4-a716-446655440000 HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_GET_BY_ID, m.route);
    ASSERT_STR_EQ("550e8400-e29b-41d4-a716-446655440000", m.id);

    match_raw("GET /pessoas/not-a-uuid HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_NOT_FOUND, m.route);

    match_raw("GET /pessoas/550e8400-e29b-41d4-a716-446655440000/extra HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_NOT_FOUND, m.route);

    match_raw("POST /pessoas/550e8400-e29b-41d4-a716-446655440000 HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_METHOD_NOT_ALLOWED, m.route);
}

static void test_search_routes(void) {
    people_route_match_t m = {};
    match_raw("GET /pessoas?foo=1&t=Jos%C3%A9+C%23 HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_SEARCH, m.route);
    ASSERT_STR_EQ("José C#", m.search_term);

    match_raw("GET /pessoas HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_BAD_REQUEST, m.route);

    match_raw("GET /pessoas?t= HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_BAD_REQUEST, m.route);

    match_raw("GET /pessoas?t=a%00b HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_BAD_REQUEST, m.route);

    match_raw("GET /pessoas?t=%2G HTTP/1.1\r\n\r\n", &m);
    ASSERT_EQ_INT(PEOPLE_ROUTE_BAD_REQUEST, m.route);
}

int main(void) {
    RUN_TEST(test_create_and_count_routes);
    RUN_TEST(test_get_by_id_routes);
    RUN_TEST(test_search_routes);
    TEST_SUMMARY();
}
