#include "src/pg_pool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>

static constexpr uint32_t INITIAL_BACKOFF_MS = 100;
static constexpr uint32_t MAX_BACKOFF_MS = 2000;
static constexpr uint64_t CONNECT_TIMEOUT_MS = 5000;

typedef enum {
    PG_SLOT_DISCONNECTED = 0,
    PG_SLOT_CONNECTING,
    PG_SLOT_PREPARE_FLUSH,
    PG_SLOT_PREPARE_WAIT,
    PG_SLOT_IDLE,
    PG_SLOT_QUERY_FLUSH,
    PG_SLOT_QUERY_WAIT,
} pg_slot_state_t;

typedef struct {
    PGconn *conn;
    int fd;
    uint32_t watched_events;
    pg_slot_state_t state;
    size_t prepare_step;
    uint64_t state_started_ms;
    uint64_t reconnect_at_ms;
    uint32_t backoff_ms;
    void *user_data;
    PGresult *pending_result;
} pg_slot_t;

struct pg_pool {
    char conninfo[RINHA_MAX_DB_URL_LEN];
    size_t pool_size;
    uint32_t request_timeout_ms;
    const pg_prepared_stmt_t *stmts;
    size_t stmt_count;
    pg_slot_t *slots;
    void *callback_ctx;
    pg_pool_watch_fd_fn watch_fd;
    pg_pool_result_fn on_result;
    pg_pool_idle_fn on_idle;
};

static void silent_notice_receiver([[maybe_unused]] void *arg, [[maybe_unused]] const PGresult *res) {
    // Suppress noisy server notices during high concurrency.
}

static void update_watch(pg_pool_t *pool, size_t idx, uint32_t events) {
    pg_slot_t *slot = &pool->slots[idx];
    int new_fd = (slot->conn != nullptr && events != 0) ? PQsocket(slot->conn) : -1;
    if (new_fd < 0) {
        events = 0;
        new_fd = -1;
    }
    if (slot->fd == new_fd && slot->watched_events == events) {
        return;
    }
    pool->watch_fd(pool->callback_ctx, idx, slot->fd, new_fd, events);
    slot->fd = new_fd;
    slot->watched_events = events;
}

static void deliver_unavailable_if_attached(pg_pool_t *pool, pg_slot_t *slot) {
    if (slot->user_data == nullptr) {
        return;
    }
    void *ud = slot->user_data;
    slot->user_data = nullptr;
    pool->on_result(pool->callback_ctx, ud, PG_POOL_RESULT_UNAVAILABLE, nullptr);
}

static void disconnect_slot(pg_pool_t *pool, size_t idx, uint64_t now_ms, bool notify_error) {
    pg_slot_t *slot = &pool->slots[idx];
    update_watch(pool, idx, 0);

    if (slot->pending_result != nullptr) {
        PQclear(slot->pending_result);
        slot->pending_result = nullptr;
    }
    if (slot->conn != nullptr) {
        PQfinish(slot->conn);
        slot->conn = nullptr;
    }

    slot->state = PG_SLOT_DISCONNECTED;
    slot->prepare_step = 0;
    slot->reconnect_at_ms = now_ms + slot->backoff_ms;
    if (slot->backoff_ms < MAX_BACKOFF_MS) {
        uint32_t next = slot->backoff_ms * 2;
        slot->backoff_ms = next > MAX_BACKOFF_MS ? MAX_BACKOFF_MS : next;
    }

    if (notify_error) {
        deliver_unavailable_if_attached(pool, slot);
    }
}

static void mark_slot_idle(pg_pool_t *pool, size_t idx) {
    pg_slot_t *slot = &pool->slots[idx];
    slot->backoff_ms = INITIAL_BACKOFF_MS;
    slot->state = PG_SLOT_IDLE;
    update_watch(pool, idx, EPOLLIN);
    if (pool->on_idle != nullptr) {
        pool->on_idle(pool->callback_ctx);
    }
}

static void send_next_prepare(pg_pool_t *pool, size_t idx, uint64_t now_ms) {
    pg_slot_t *slot = &pool->slots[idx];
    if (slot->prepare_step >= pool->stmt_count) {
        mark_slot_idle(pool, idx);
        return;
    }

    const pg_prepared_stmt_t *stmt = &pool->stmts[slot->prepare_step];
    if (PQsendPrepare(slot->conn, stmt->name, stmt->sql, stmt->n_params, nullptr) != 1) {
        fprintf(stderr, "PQsendPrepare(%s) failed: %s", stmt->name, PQerrorMessage(slot->conn));
        disconnect_slot(pool, idx, now_ms, false);
        return;
    }

    int flush = PQflush(slot->conn);
    if (flush < 0) {
        fprintf(stderr, "PQflush(prepare %s) failed: %s", stmt->name, PQerrorMessage(slot->conn));
        disconnect_slot(pool, idx, now_ms, false);
        return;
    }

    slot->state_started_ms = now_ms;
    if (flush == 1) {
        slot->state = PG_SLOT_PREPARE_FLUSH;
        update_watch(pool, idx, EPOLLIN | EPOLLOUT);
    } else {
        slot->state = PG_SLOT_PREPARE_WAIT;
        update_watch(pool, idx, EPOLLIN);
    }
}

static void start_connect(pg_pool_t *pool, size_t idx, uint64_t now_ms) {
    pg_slot_t *slot = &pool->slots[idx];
    if (slot->conn != nullptr) {
        return;
    }

    PGconn *conn = PQconnectStart(pool->conninfo);
    if (conn == nullptr) {
        slot->reconnect_at_ms = now_ms + slot->backoff_ms;
        return;
    }

    PQsetNoticeReceiver(conn, silent_notice_receiver, nullptr);
    slot->conn = conn;
    slot->state_started_ms = now_ms;
    slot->prepare_step = 0;

    if (PQstatus(conn) == CONNECTION_BAD) {
        fprintf(stderr, "PQconnectStart failed: %s", PQerrorMessage(conn));
        disconnect_slot(pool, idx, now_ms, false);
        return;
    }

    slot->state = PG_SLOT_CONNECTING;
    PostgresPollingStatusType poll = PQconnectPoll(conn);
    switch (poll) {
        case PGRES_POLLING_READING:
            update_watch(pool, idx, EPOLLIN);
            break;
        case PGRES_POLLING_WRITING:
            update_watch(pool, idx, EPOLLOUT);
            break;
        case PGRES_POLLING_OK:
            if (PQsetnonblocking(conn, 1) != 0) {
                fprintf(stderr, "PQsetnonblocking failed: %s", PQerrorMessage(conn));
                disconnect_slot(pool, idx, now_ms, false);
                return;
            }
            send_next_prepare(pool, idx, now_ms);
            break;
        case PGRES_POLLING_FAILED:
        default:
            fprintf(stderr, "PQconnectPoll failed: %s", PQerrorMessage(conn));
            disconnect_slot(pool, idx, now_ms, false);
            break;
    }
}

static void finish_query(pg_pool_t *pool, size_t idx) {
    pg_slot_t *slot = &pool->slots[idx];
    PGresult *pg_res = slot->pending_result;
    slot->pending_result = nullptr;
    void *ud = slot->user_data;
    slot->user_data = nullptr;

    slot->state = PG_SLOT_IDLE;
    update_watch(pool, idx, EPOLLIN);

    if (ud != nullptr) {
        pool->on_result(pool->callback_ctx, ud, PG_POOL_RESULT_OK, pg_res);
    }

    if (pg_res != nullptr) {
        PQclear(pg_res);
    }

    if (slot->state == PG_SLOT_IDLE && pool->on_idle != nullptr) {
        pool->on_idle(pool->callback_ctx);
    }
}

static void handle_readable_results(pg_pool_t *pool, size_t idx, uint64_t now_ms) {
    pg_slot_t *slot = &pool->slots[idx];
    if (PQconsumeInput(slot->conn) != 1) {
        fprintf(stderr, "PQconsumeInput failed: %s", PQerrorMessage(slot->conn));
        bool in_query = slot->state == PG_SLOT_QUERY_FLUSH || slot->state == PG_SLOT_QUERY_WAIT;
        disconnect_slot(pool, idx, now_ms, in_query);
        return;
    }

    if (slot->state == PG_SLOT_PREPARE_FLUSH || slot->state == PG_SLOT_QUERY_FLUSH) {
        int flush = PQflush(slot->conn);
        if (flush < 0) {
            fprintf(stderr, "PQflush failed: %s", PQerrorMessage(slot->conn));
            disconnect_slot(pool, idx, now_ms, slot->state == PG_SLOT_QUERY_FLUSH);
            return;
        }
        if (flush == 0) {
            slot->state = (slot->state == PG_SLOT_PREPARE_FLUSH)
                ? PG_SLOT_PREPARE_WAIT
                : PG_SLOT_QUERY_WAIT;
            update_watch(pool, idx, EPOLLIN);
        }
    }

    while (!PQisBusy(slot->conn)) {
        PGresult *r = PQgetResult(slot->conn);
        if (r == nullptr) {
            if (slot->state == PG_SLOT_PREPARE_WAIT || slot->state == PG_SLOT_PREPARE_FLUSH) {
                PGresult *prep_res = slot->pending_result;
                slot->pending_result = nullptr;
                bool ok = prep_res != nullptr && PQresultStatus(prep_res) == PGRES_COMMAND_OK;
                if (!ok) {
                    fprintf(
                        stderr,
                        "prepare(%s) failed: %s",
                        pool->stmts[slot->prepare_step].name,
                        prep_res != nullptr ? PQresultErrorMessage(prep_res) : "no result"
                    );
                    if (prep_res != nullptr) {
                        PQclear(prep_res);
                    }
                    disconnect_slot(pool, idx, now_ms, false);
                    return;
                }
                PQclear(prep_res);
                slot->prepare_step++;
                send_next_prepare(pool, idx, now_ms);
                return;
            }

            if (slot->state == PG_SLOT_QUERY_WAIT || slot->state == PG_SLOT_QUERY_FLUSH) {
                finish_query(pool, idx);
                return;
            }
            return;
        }

        if (slot->pending_result == nullptr) {
            slot->pending_result = r;
        } else {
            PQclear(r);
        }
    }
}

pg_pool_t *pg_pool_create(
    const app_config_t *cfg,
    const pg_prepared_stmt_t *stmts,
    size_t stmt_count,
    void *callback_ctx,
    pg_pool_watch_fd_fn watch_fd,
    pg_pool_result_fn on_result,
    pg_pool_idle_fn on_idle
) {
    if (cfg == nullptr || watch_fd == nullptr || on_result == nullptr) {
        return nullptr;
    }
    if (stmt_count > 0 && stmts == nullptr) {
        return nullptr;
    }

    pg_pool_t *pool = calloc(1, sizeof(*pool));
    if (pool == nullptr) {
        return nullptr;
    }

    pool->slots = calloc(cfg->db_pool_size, sizeof(*pool->slots));
    if (pool->slots == nullptr) {
        free(pool);
        return nullptr;
    }

    memcpy(pool->conninfo, cfg->db_url, sizeof(pool->conninfo));
    pool->pool_size = cfg->db_pool_size;
    pool->request_timeout_ms = cfg->request_timeout_ms;
    pool->stmts = stmts;
    pool->stmt_count = stmt_count;
    pool->callback_ctx = callback_ctx;
    pool->watch_fd = watch_fd;
    pool->on_result = on_result;
    pool->on_idle = on_idle;

    for (size_t i = 0; i < pool->pool_size; i++) {
        pool->slots[i].fd = -1;
        pool->slots[i].backoff_ms = INITIAL_BACKOFF_MS;
    }
    return pool;
}

void pg_pool_destroy(pg_pool_t *pool) {
    if (pool == nullptr) {
        return;
    }
    for (size_t i = 0; i < pool->pool_size; i++) {
        pg_slot_t *slot = &pool->slots[i];
        update_watch(pool, i, 0);
        if (slot->pending_result != nullptr) {
            PQclear(slot->pending_result);
        }
        if (slot->conn != nullptr) {
            PQfinish(slot->conn);
        }
    }
    free(pool->slots);
    free(pool);
}

void pg_pool_start(pg_pool_t *pool, uint64_t now_ms) {
    for (size_t i = 0; i < pool->pool_size; i++) {
        start_connect(pool, i, now_ms);
    }
}

void pg_pool_handle_event(pg_pool_t *pool, size_t slot_idx, uint32_t events, uint64_t now_ms) {
    if (slot_idx >= pool->pool_size) {
        return;
    }
    pg_slot_t *slot = &pool->slots[slot_idx];
    if (slot->conn == nullptr) {
        return;
    }

    if ((events & (EPOLLERR | EPOLLHUP)) != 0 && slot->state != PG_SLOT_CONNECTING) {
        bool in_query = slot->state == PG_SLOT_QUERY_FLUSH || slot->state == PG_SLOT_QUERY_WAIT;
        disconnect_slot(pool, slot_idx, now_ms, in_query);
        return;
    }

    switch (slot->state) {
        case PG_SLOT_DISCONNECTED:
            break;

        case PG_SLOT_CONNECTING: {
            PostgresPollingStatusType poll = PQconnectPoll(slot->conn);
            switch (poll) {
                case PGRES_POLLING_READING:
                    update_watch(pool, slot_idx, EPOLLIN);
                    break;
                case PGRES_POLLING_WRITING:
                    update_watch(pool, slot_idx, EPOLLOUT);
                    break;
                case PGRES_POLLING_OK:
                    if (PQsetnonblocking(slot->conn, 1) != 0) {
                        disconnect_slot(pool, slot_idx, now_ms, false);
                        return;
                    }
                    send_next_prepare(pool, slot_idx, now_ms);
                    break;
                case PGRES_POLLING_FAILED:
                default:
                    fprintf(stderr, "PQconnectPoll failed: %s", PQerrorMessage(slot->conn));
                    disconnect_slot(pool, slot_idx, now_ms, false);
                    break;
            }
            break;
        }

        case PG_SLOT_IDLE:
            if ((events & EPOLLIN) != 0) {
                if (PQconsumeInput(slot->conn) != 1 || PQstatus(slot->conn) != CONNECTION_OK) {
                    disconnect_slot(pool, slot_idx, now_ms, false);
                    return;
                }
                while (!PQisBusy(slot->conn)) {
                    PGresult *r = PQgetResult(slot->conn);
                    if (r == nullptr) {
                        break;
                    }
                    PQclear(r);
                }
            }
            break;

        case PG_SLOT_PREPARE_FLUSH:
        case PG_SLOT_QUERY_FLUSH:
            if ((events & EPOLLOUT) != 0) {
                int flush = PQflush(slot->conn);
                if (flush < 0) {
                    disconnect_slot(pool, slot_idx, now_ms, slot->state == PG_SLOT_QUERY_FLUSH);
                    return;
                }
                if (flush == 0) {
                    slot->state = (slot->state == PG_SLOT_PREPARE_FLUSH)
                        ? PG_SLOT_PREPARE_WAIT
                        : PG_SLOT_QUERY_WAIT;
                    update_watch(pool, slot_idx, EPOLLIN);
                }
            }
            if ((events & EPOLLIN) != 0 &&
                (slot->state == PG_SLOT_PREPARE_FLUSH ||
                 slot->state == PG_SLOT_PREPARE_WAIT ||
                 slot->state == PG_SLOT_QUERY_FLUSH ||
                 slot->state == PG_SLOT_QUERY_WAIT)) {
                handle_readable_results(pool, slot_idx, now_ms);
            }
            break;

        case PG_SLOT_PREPARE_WAIT:
        case PG_SLOT_QUERY_WAIT:
            if ((events & EPOLLIN) != 0) {
                handle_readable_results(pool, slot_idx, now_ms);
            }
            break;
    }
}

void pg_pool_tick(pg_pool_t *pool, uint64_t now_ms) {
    for (size_t i = 0; i < pool->pool_size; i++) {
        pg_slot_t *slot = &pool->slots[i];
        switch (slot->state) {
            case PG_SLOT_DISCONNECTED:
                if (now_ms >= slot->reconnect_at_ms) {
                    start_connect(pool, i, now_ms);
                }
                break;

            case PG_SLOT_CONNECTING:
            case PG_SLOT_PREPARE_FLUSH:
            case PG_SLOT_PREPARE_WAIT:
                if (now_ms > slot->state_started_ms &&
                    now_ms - slot->state_started_ms >= CONNECT_TIMEOUT_MS) {
                    disconnect_slot(pool, i, now_ms, false);
                }
                break;

            case PG_SLOT_QUERY_FLUSH:
            case PG_SLOT_QUERY_WAIT:
                if (now_ms > slot->state_started_ms &&
                    now_ms - slot->state_started_ms >= pool->request_timeout_ms) {
                    disconnect_slot(pool, i, now_ms, true);
                }
                break;

            case PG_SLOT_IDLE:
                break;
        }
    }
}

[[nodiscard]] static bool find_idle_slot(const pg_pool_t *pool, size_t *out_idx) {
    for (size_t i = 0; i < pool->pool_size; i++) {
        if (pool->slots[i].state == PG_SLOT_IDLE) {
            *out_idx = i;
            return true;
        }
    }
    return false;
}

bool pg_pool_has_idle(const pg_pool_t *pool) {
    size_t idx = 0;
    return find_idle_slot(pool, &idx);
}

bool pg_pool_exec(
    pg_pool_t *pool,
    const char *stmt_name,
    int n_params,
    const char *const *param_values,
    void *user_data,
    uint64_t now_ms
) {
    size_t idx = 0;
    if (!find_idle_slot(pool, &idx)) {
        return false;
    }

    pg_slot_t *slot = &pool->slots[idx];
    if (PQsendQueryPrepared(slot->conn, stmt_name, n_params, param_values, nullptr, nullptr, 0) != 1) {
        fprintf(stderr, "PQsendQueryPrepared(%s) failed: %s", stmt_name, PQerrorMessage(slot->conn));
        disconnect_slot(pool, idx, now_ms, false);
        return false;
    }

    int flush = PQflush(slot->conn);
    if (flush < 0) {
        fprintf(stderr, "PQflush(%s) failed: %s", stmt_name, PQerrorMessage(slot->conn));
        disconnect_slot(pool, idx, now_ms, false);
        return false;
    }

    slot->user_data = user_data;
    slot->pending_result = nullptr;
    slot->state_started_ms = now_ms;

    if (flush == 1) {
        slot->state = PG_SLOT_QUERY_FLUSH;
        update_watch(pool, idx, EPOLLIN | EPOLLOUT);
    } else {
        slot->state = PG_SLOT_QUERY_WAIT;
        update_watch(pool, idx, EPOLLIN);
    }
    return true;
}
