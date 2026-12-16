#ifndef RINHA_PG_POOL_H
#define RINHA_PG_POOL_H

#include <stddef.h>
#include <stdint.h>

#include "libpq-fe.h"
#include "src/config.h"

typedef struct {
    const char *name;
    const char *sql;
    int n_params;
} pg_prepared_stmt_t;

typedef enum {
    PG_POOL_RESULT_OK = 0,
    PG_POOL_RESULT_UNAVAILABLE,
} pg_pool_result_status_t;

typedef void (*pg_pool_watch_fd_fn)(
    void *ctx,
    size_t slot_idx,
    int old_fd,
    int new_fd,
    uint32_t events
);
typedef void (*pg_pool_result_fn)(
    void *ctx,
    void *user_data,
    pg_pool_result_status_t status,
    PGresult *pg_res
);
typedef void (*pg_pool_idle_fn)(void *ctx);

typedef struct pg_pool pg_pool_t;

[[nodiscard]] pg_pool_t *pg_pool_create(
    const app_config_t *cfg,
    const pg_prepared_stmt_t *stmts,
    size_t stmt_count,
    void *callback_ctx,
    pg_pool_watch_fd_fn watch_fd,
    pg_pool_result_fn on_result,
    pg_pool_idle_fn on_idle
);

void pg_pool_destroy(pg_pool_t *pool);
void pg_pool_start(pg_pool_t *pool, uint64_t now_ms);
void pg_pool_handle_event(pg_pool_t *pool, size_t slot_idx, uint32_t events, uint64_t now_ms);
void pg_pool_tick(pg_pool_t *pool, uint64_t now_ms);

[[nodiscard]] bool pg_pool_has_idle(const pg_pool_t *pool);

[[nodiscard]] bool pg_pool_exec(
    pg_pool_t *pool,
    const char *stmt_name,
    int n_params,
    const char *const *param_values,
    void *user_data,
    uint64_t now_ms
);

#endif
