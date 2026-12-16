#ifndef RINHA_PEOPLE_HANDLER_H
#define RINHA_PEOPLE_HANDLER_H

#include <stddef.h>

#include "src/http.h"
#include "src/server.h"
#include "src/util.h"

constexpr size_t PEOPLE_MAX_SEARCH_TERM_BYTES = 512;

typedef enum {
    PEOPLE_ROUTE_CREATE = 0,
    PEOPLE_ROUTE_GET_BY_ID,
    PEOPLE_ROUTE_SEARCH,
    PEOPLE_ROUTE_COUNT,
    PEOPLE_ROUTE_BAD_REQUEST,
    PEOPLE_ROUTE_NOT_FOUND,
    PEOPLE_ROUTE_METHOD_NOT_ALLOWED,
} people_route_t;

typedef struct {
    people_route_t route;
    char id[UTIL_UUID_LEN + 1];
    char search_term[PEOPLE_MAX_SEARCH_TERM_BYTES + 1];
    size_t search_term_len;
} people_route_match_t;

typedef struct people_handler people_handler_t;

// Pure route matcher for /pessoas, /pessoas/:id, and /contagem-pessoas.
void people_match_route(const http_request_t *req, people_route_match_t *out);

[[nodiscard]] people_handler_t *people_handler_create(void);
void people_handler_destroy(people_handler_t *handler);
[[nodiscard]] http_handler_t people_handler_as_http_handler(people_handler_t *handler);

#endif
