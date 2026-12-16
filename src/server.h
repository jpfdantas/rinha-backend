#ifndef RINHA_SERVER_H
#define RINHA_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "src/buf.h"
#include "src/config.h"
#include "src/http.h"
#include "src/pg_pool.h"

constexpr size_t SERVER_HANDLER_STATE_SIZE = 64;

typedef enum {
    HANDLER_DONE = 0,       // Reply is populated; send response immediately.
    HANDLER_WAIT_DB,        // Request needs a free pg_pool slot; retry when one becomes idle.
    HANDLER_DISPATCHED,     // Query dispatched to pg_pool; completion arrives via handle_db_result.
} handler_action_t;

typedef struct {
    int status;
    const char *location;       // Optional (for 201 Created).
    const char *content_type;   // Optional (nullptr for empty body).
    const char *body;           // Optional (nullptr for empty body).
    size_t body_len;
    bool force_close;
} http_reply_t;

typedef struct {
    void *ctx;
    const pg_prepared_stmt_t *stmts;
    size_t stmt_count;
    handler_action_t (*handle_request)(
        void *ctx,
        const http_request_t *req,
        pg_pool_t *db,
        void *user_tag,
        uint64_t now_ms,
        http_reply_t *reply,
        buf_t *body_scratch,
        void *req_state,
        size_t req_state_size
    );
    void (*handle_db_result)(
        void *ctx,
        pg_pool_result_status_t status,
        PGresult *pg_res,
        const void *req_state,
        size_t req_state_size,
        http_reply_t *reply,
        buf_t *body_scratch
    );
} http_handler_t;

typedef struct server server_t;

[[nodiscard]] server_t *server_create(const app_config_t *cfg, const http_handler_t *handler);
void server_destroy(server_t *srv);
[[nodiscard]] int server_run(server_t *srv);

#endif
