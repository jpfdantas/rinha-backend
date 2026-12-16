#include "src/people/handler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/buf.h"
#include "src/people/person.h"
#include "src/people/repository.h"

static constexpr size_t MAX_PG_FORMAT_BYTES = 65536;

typedef struct {
    person_repo_op_t op;
    char pending_id[UTIL_UUID_LEN + 1];
} pending_op_state_t;

static_assert(sizeof(pending_op_state_t) <= SERVER_HANDLER_STATE_SIZE);

struct people_handler {
    person_input_t input_scratch;
    buf_t pg_scratch;
};

void people_match_route(const http_request_t *req, people_route_match_t *out) {
    *out = (people_route_match_t){.route = PEOPLE_ROUTE_NOT_FOUND};
    if (req == nullptr || req->path == nullptr || req->method == nullptr) {
        out->route = PEOPLE_ROUTE_BAD_REQUEST;
        return;
    }

    bool is_get = req->method_len == 3 && memcmp(req->method, "GET", 3) == 0;
    bool is_post = req->method_len == 4 && memcmp(req->method, "POST", 4) == 0;

    // External URL paths stay in Portuguese per Rinha 2023 Q3 contract.
    if (req->path_len == 8 && memcmp(req->path, "/pessoas", 8) == 0) {
        if (is_post) {
            out->route = PEOPLE_ROUTE_CREATE;
            return;
        }
        if (is_get) {
            http_query_status_t qs = http_query_get_param(
                req->query,
                req->query_len,
                "t",
                out->search_term,
                sizeof(out->search_term),
                &out->search_term_len
            );
            if (qs != HTTP_QUERY_OK || out->search_term_len == 0) {
                out->route = PEOPLE_ROUTE_BAD_REQUEST;
                return;
            }
            out->route = PEOPLE_ROUTE_SEARCH;
            return;
        }
        out->route = PEOPLE_ROUTE_METHOD_NOT_ALLOWED;
        return;
    }

    if (req->path_len > 9 && memcmp(req->path, "/pessoas/", 9) == 0) {
        const char *id = req->path + 9;
        size_t id_len = req->path_len - 9;
        if (memchr(id, '/', id_len) != nullptr) {
            out->route = PEOPLE_ROUTE_NOT_FOUND;
            return;
        }
        if (!is_get) {
            out->route = PEOPLE_ROUTE_METHOD_NOT_ALLOWED;
            return;
        }
        if (!is_valid_uuid(id, id_len)) {
            out->route = PEOPLE_ROUTE_NOT_FOUND;
            return;
        }
        memcpy(out->id, id, id_len);
        out->id[id_len] = '\0';
        out->route = PEOPLE_ROUTE_GET_BY_ID;
        return;
    }

    if (req->path_len == 17 && memcmp(req->path, "/contagem-pessoas", 17) == 0) {
        out->route = is_get ? PEOPLE_ROUTE_COUNT : PEOPLE_ROUTE_METHOD_NOT_ALLOWED;
        return;
    }

    out->route = PEOPLE_ROUTE_NOT_FOUND;
}

static handler_action_t handle_request(
    void *ctx,
    const http_request_t *req,
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    http_reply_t *reply,
    [[maybe_unused]] buf_t *body_scratch,
    void *req_state,
    [[maybe_unused]] size_t req_state_size
) {
    people_handler_t *handler = ctx;
    pending_op_state_t *pending = req_state;

    people_route_match_t match = {};
    people_match_route(req, &match);

    switch (match.route) {
        case PEOPLE_ROUTE_BAD_REQUEST:
            *reply = (http_reply_t){.status = 400};
            return HANDLER_DONE;
        case PEOPLE_ROUTE_NOT_FOUND:
            *reply = (http_reply_t){.status = 404};
            return HANDLER_DONE;
        case PEOPLE_ROUTE_METHOD_NOT_ALLOWED:
            *reply = (http_reply_t){.status = 405};
            return HANDLER_DONE;
        case PEOPLE_ROUTE_CREATE:
        case PEOPLE_ROUTE_GET_BY_ID:
        case PEOPLE_ROUTE_SEARCH:
        case PEOPLE_ROUTE_COUNT:
            break;
    }

    // Validate POST /pessoas payload before waiting for or consuming a DB slot.
    if (match.route == PEOPLE_ROUTE_CREATE) {
        int err_status = 400;
        if (!person_parse_create_json(
                req->body, req->body_len, &handler->input_scratch, &err_status
            )) {
            *reply = (http_reply_t){.status = err_status};
            return HANDLER_DONE;
        }
    }

    if (!pg_pool_has_idle(db)) {
        return HANDLER_WAIT_DB;
    }

    bool dispatched = false;
    switch (match.route) {
        case PEOPLE_ROUTE_CREATE:
            pending->op = PERSON_REPO_OP_INSERT;
            if (!uuid_generate_v4(pending->pending_id)) {
                *reply = (http_reply_t){.status = 500};
                return HANDLER_DONE;
            }
            dispatched = person_repo_insert(
                db,
                user_tag,
                now_ms,
                pending->pending_id,
                &handler->input_scratch,
                &handler->pg_scratch
            );
            break;

        case PEOPLE_ROUTE_GET_BY_ID:
            pending->op = PERSON_REPO_OP_FIND_BY_ID;
            dispatched = person_repo_find_by_id(db, user_tag, now_ms, match.id);
            break;

        case PEOPLE_ROUTE_SEARCH:
            pending->op = PERSON_REPO_OP_SEARCH;
            dispatched = person_repo_search(
                db,
                user_tag,
                now_ms,
                match.search_term,
                match.search_term_len,
                &handler->pg_scratch
            );
            break;

        case PEOPLE_ROUTE_COUNT:
            pending->op = PERSON_REPO_OP_COUNT;
            dispatched = person_repo_count(db, user_tag, now_ms);
            break;

        case PEOPLE_ROUTE_BAD_REQUEST:
        case PEOPLE_ROUTE_NOT_FOUND:
        case PEOPLE_ROUTE_METHOD_NOT_ALLOWED:
            break;
    }

    if (!dispatched) {
        *reply = (http_reply_t){.status = 503, .force_close = true};
        return HANDLER_DONE;
    }
    return HANDLER_DISPATCHED;
}

static void handle_db_result(
    [[maybe_unused]] void *ctx,
    pg_pool_result_status_t pool_status,
    PGresult *pg_res,
    const void *req_state,
    [[maybe_unused]] size_t req_state_size,
    http_reply_t *reply,
    buf_t *body_scratch
) {
    if (pool_status == PG_POOL_RESULT_UNAVAILABLE) {
        *reply = (http_reply_t){.status = 503, .force_close = true};
        return;
    }

    // Write Location header value into body_scratch for the empty 201 reply.
    const pending_op_state_t *pending = req_state;
    person_repo_result_t res = {};
    person_repo_decode_result(pending->op, pg_res, &res);

    if (res.status == PERSON_REPO_ERROR) {
        *reply = (http_reply_t){.status = 500};
        return;
    }

    switch (pending->op) {
        case PERSON_REPO_OP_INSERT:
            if (res.status == PERSON_REPO_CONFLICT) {
                *reply = (http_reply_t){.status = 422};
                return;
            }
            {
                char loc[64] = {};
                int n = snprintf(loc, sizeof(loc), "/pessoas/%s", pending->pending_id);
                if (n <= 0 || !buf_append(body_scratch, loc, (size_t)n + 1)) {
                    *reply = (http_reply_t){.status = 500};
                    return;
                }
                *reply = (http_reply_t){
                    .status = 201,
                    .location = body_scratch->data,
                };
            }
            return;

        case PERSON_REPO_OP_FIND_BY_ID:
            if (res.status == PERSON_REPO_NOT_FOUND) {
                *reply = (http_reply_t){.status = 404};
                return;
            }
            if (!person_serialize_json(&res.rows[0], body_scratch)) {
                *reply = (http_reply_t){.status = 500};
                return;
            }
            *reply = (http_reply_t){
                .status = 200,
                .content_type = "application/json",
                .body = body_scratch->data,
                .body_len = body_scratch->len,
            };
            return;

        case PERSON_REPO_OP_SEARCH:
            if (!person_serialize_list_json(res.rows, res.row_count, body_scratch)) {
                *reply = (http_reply_t){.status = 500};
                return;
            }
            *reply = (http_reply_t){
                .status = 200,
                .content_type = "application/json",
                .body = body_scratch->data,
                .body_len = body_scratch->len,
            };
            return;

        case PERSON_REPO_OP_COUNT:
            if (res.count_text == nullptr) {
                *reply = (http_reply_t){.status = 500};
                return;
            }
            *reply = (http_reply_t){
                .status = 200,
                .content_type = "text/plain; charset=utf-8",
                .body = res.count_text,
                .body_len = strlen(res.count_text),
            };
            return;
    }
}

people_handler_t *people_handler_create(void) {
    people_handler_t *handler = calloc(1, sizeof(*handler));
    if (handler == nullptr) {
        return nullptr;
    }
    buf_init(&handler->pg_scratch, MAX_PG_FORMAT_BYTES);
    return handler;
}

void people_handler_destroy(people_handler_t *handler) {
    if (handler == nullptr) {
        return;
    }
    buf_free(&handler->pg_scratch);
    free(handler);
}

http_handler_t people_handler_as_http_handler(people_handler_t *handler) {
    size_t stmt_count = 0;
    const pg_prepared_stmt_t *stmts = person_repo_prepared_stmts(&stmt_count);
    return (http_handler_t){
        .ctx = handler,
        .stmts = stmts,
        .stmt_count = stmt_count,
        .handle_request = handle_request,
        .handle_db_result = handle_db_result,
    };
}
