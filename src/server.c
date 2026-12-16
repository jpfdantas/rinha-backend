#include "src/server.h"

#include "src/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

static constexpr int EPOLL_MAX_EVENTS = 256;
static constexpr size_t MAX_READ_BUF_BYTES = HTTP_MAX_HEADER_BYTES + HTTP_MAX_BODY_BYTES + 1024;
static constexpr size_t MAX_WRITE_BUF_BYTES = 2 * 1024 * 1024;
static constexpr size_t MAX_BODY_SCRATCH_BYTES = 2 * 1024 * 1024;
static constexpr uint64_t TIMER_INTERVAL_MS = 200;
static constexpr size_t NO_IDX = SIZE_MAX;

typedef enum {
    EV_LISTENER = 1,
    EV_TIMER = 2,
    EV_SIGNAL = 3,
    EV_PG = 4,
    EV_HTTP = 5,
} ev_kind_t;

typedef enum {
    CONN_FREE = 0,
    CONN_READ,
    CONN_WAIT_PG_SLOT,
    CONN_WAIT_PG_RESULT,
    CONN_WRITE,
} conn_state_t;

typedef struct {
    int fd;
    uint32_t gen;
    uint32_t watched_events;
    conn_state_t state;
    bool keep_alive;
    bool close_after_write;
    bool in_wait_queue;
    size_t wait_prev;
    size_t wait_next;
    size_t write_offset;
    uint64_t last_activity_ms;
    uint64_t wait_started_ms;
    uint64_t req_started_ms;
    char req_method[16];
    char req_path[128];
    alignas(max_align_t) unsigned char handler_state[SERVER_HANDLER_STATE_SIZE];
    buf_t read_buf;
    buf_t write_buf;
} http_conn_t;

struct server {
    app_config_t cfg;
    http_handler_t handler;
    int epoll_fd;
    int listen_fd;
    int timer_fd;
    int signal_fd;
    bool running;
    bool draining;
    uint64_t drain_deadline_ms;

    http_conn_t *conns;
    size_t *free_stack;
    size_t free_top;

    size_t wait_head;
    size_t wait_tail;
    size_t wait_count;

    pg_pool_t *db;

    http_request_t req_scratch;
    buf_t body_scratch;
};

[[nodiscard]] static uint64_t pack_ev_data(ev_kind_t kind, uint32_t gen, size_t idx) {
    return (((uint64_t)kind & 0xFFULL) << 56U) |
           (((uint64_t)gen & 0xFFFFFFULL) << 32U) |
           ((uint64_t)idx & 0xFFFFFFFFULL);
}

[[nodiscard]] static ev_kind_t unpack_ev_kind(uint64_t data) {
    return (ev_kind_t)((data >> 56U) & 0xFFULL);
}

[[nodiscard]] static uint32_t unpack_ev_gen(uint64_t data) {
    return (uint32_t)((data >> 32U) & 0xFFFFFFULL);
}

[[nodiscard]] static size_t unpack_ev_idx(uint64_t data) {
    return (size_t)(data & 0xFFFFFFFFULL);
}

[[nodiscard]] static uint64_t monotonic_ms(void) {
    struct timespec ts = {};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void epoll_update(int epoll_fd, int fd, uint32_t old_events, uint32_t new_events, uint64_t data) {
    if (fd < 0) {
        return;
    }
    struct epoll_event ev = {
        .events = new_events,
        .data = {.u64 = data},
    };
    if (new_events == 0) {
        if (old_events != 0) {
            epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, nullptr);
        }
        return;
    }
    if (old_events == 0) {
        epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev);
    } else if (old_events != new_events) {
        epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev);
    }
}

static void conn_set_events(server_t *srv, size_t idx, uint32_t events) {
    http_conn_t *c = &srv->conns[idx];
    if (c->fd < 0 || c->watched_events == events) {
        return;
    }
    uint64_t tag = pack_ev_data(EV_HTTP, c->gen, idx);
    epoll_update(srv->epoll_fd, c->fd, c->watched_events, events, tag);
    c->watched_events = events;
}

static void wait_queue_remove(server_t *srv, size_t idx) {
    http_conn_t *c = &srv->conns[idx];
    if (!c->in_wait_queue) {
        return;
    }
    if (c->wait_prev != NO_IDX) {
        srv->conns[c->wait_prev].wait_next = c->wait_next;
    } else {
        srv->wait_head = c->wait_next;
    }
    if (c->wait_next != NO_IDX) {
        srv->conns[c->wait_next].wait_prev = c->wait_prev;
    } else {
        srv->wait_tail = c->wait_prev;
    }
    c->wait_prev = NO_IDX;
    c->wait_next = NO_IDX;
    c->in_wait_queue = false;
    if (srv->wait_count > 0) {
        srv->wait_count--;
    }
}

static void wait_queue_push(server_t *srv, size_t idx, uint64_t now_ms) {
    http_conn_t *c = &srv->conns[idx];
    if (c->in_wait_queue) {
        return;
    }
    c->wait_prev = srv->wait_tail;
    c->wait_next = NO_IDX;
    if (srv->wait_tail != NO_IDX) {
        srv->conns[srv->wait_tail].wait_next = idx;
    } else {
        srv->wait_head = idx;
    }
    srv->wait_tail = idx;
    c->in_wait_queue = true;
    c->wait_started_ms = now_ms;
    c->state = CONN_WAIT_PG_SLOT;
    srv->wait_count++;
    // Monitor only full hangup/errors (not EPOLLRDHUP) so half-closed clients still get responses.
    conn_set_events(srv, idx, EPOLLERR | EPOLLHUP);
}

static void conn_close(server_t *srv, size_t idx) {
    http_conn_t *c = &srv->conns[idx];
    if (c->state == CONN_FREE) {
        return;
    }
    wait_queue_remove(srv, idx);
    if (c->fd >= 0) {
        if (c->watched_events != 0) {
            epoll_ctl(srv->epoll_fd, EPOLL_CTL_DEL, c->fd, nullptr);
        }
        close(c->fd);
        c->fd = -1;
    }
    c->watched_events = 0;
    c->state = CONN_FREE;
    c->gen = (c->gen + 1) & 0xFFFFFFU;
    c->keep_alive = false;
    c->close_after_write = false;
    c->write_offset = 0;
    c->req_started_ms = 0;
    c->req_method[0] = '\0';
    c->req_path[0] = '\0';
    buf_reset(&c->read_buf);
    buf_reset(&c->write_buf);
    srv->free_stack[srv->free_top++] = idx;
}

static void try_process_read(server_t *srv, size_t idx, uint64_t now_ms);

static void try_write(server_t *srv, size_t idx, uint64_t now_ms) {
    http_conn_t *c = &srv->conns[idx];
    while (c->write_offset < c->write_buf.len) {
        ssize_t n = send(
            c->fd,
            c->write_buf.data + c->write_offset,
            c->write_buf.len - c->write_offset,
            MSG_NOSIGNAL
        );
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                conn_set_events(srv, idx, EPOLLOUT);
                return;
            }
            conn_close(srv, idx);
            return;
        }
        if (n == 0) {
            conn_close(srv, idx);
            return;
        }
        c->write_offset += (size_t)n;
        c->last_activity_ms = now_ms;
    }

    c->write_offset = 0;
    buf_reset(&c->write_buf);

    if (c->close_after_write || !c->keep_alive) {
        conn_close(srv, idx);
        return;
    }

    c->state = CONN_READ;
    conn_set_events(srv, idx, EPOLLIN);

    if (c->read_buf.len > 0) {
        try_process_read(srv, idx, now_ms);
    }
}

static void send_reply(
    server_t *srv,
    size_t idx,
    const http_reply_t *reply,
    bool keep_alive,
    uint64_t now_ms
) {
    http_conn_t *c = &srv->conns[idx];
    bool effective_keep_alive = keep_alive && !reply->force_close && !srv->draining;
    c->keep_alive = effective_keep_alive;
    c->close_after_write = reply->force_close || srv->draining;
    c->write_offset = 0;

    uint64_t latency_ms = (c->req_started_ms > 0 && now_ms >= c->req_started_ms)
                              ? (now_ms - c->req_started_ms)
                              : 0;
    log_http_access(
        c->req_method[0] != '\0' ? c->req_method : "-",
        c->req_path[0] != '\0' ? c->req_path : "-",
        reply->status,
        latency_ms
    );
    c->req_method[0] = '\0';
    c->req_path[0] = '\0';
    c->req_started_ms = 0;

    bool built = false;
    if (reply->content_type != nullptr) {
        built = http_build_response(
            &c->write_buf,
            reply->status,
            reply->content_type,
            reply->body,
            reply->body_len,
            effective_keep_alive
        );
    } else {
        built = http_build_empty_response(
            &c->write_buf,
            reply->status,
            reply->location,
            effective_keep_alive
        );
    }
    if (!built) {
        conn_close(srv, idx);
        return;
    }

    c->state = CONN_WRITE;
    try_write(srv, idx, now_ms);
}

static void try_process_read(server_t *srv, size_t idx, uint64_t now_ms) {
    http_conn_t *c = &srv->conns[idx];
    http_request_t *req = &srv->req_scratch;

    http_parse_status_t pst = http_parse_request(c->read_buf.data, c->read_buf.len, req);
    if (pst == HTTP_PARSE_INCOMPLETE) {
        c->state = CONN_READ;
        conn_set_events(srv, idx, EPOLLIN);
        return;
    }

    if (pst == HTTP_PARSE_ERROR) {
        c->req_started_ms = now_ms;
        snprintf(c->req_method, sizeof(c->req_method), "-");
        snprintf(c->req_path, sizeof(c->req_path), "-");
        bool force_close = req->total_len == 0;
        if (req->total_len > 0) {
            buf_consume(&c->read_buf, req->total_len);
        }
        http_reply_t reply = {
            .status = req->error_status != 0 ? req->error_status : 400,
            .force_close = force_close,
        };
        send_reply(srv, idx, &reply, req->keep_alive, now_ms);
        return;
    }

    c->req_started_ms = now_ms;
    size_t mlen = req->method_len < sizeof(c->req_method) - 1 ? req->method_len : sizeof(c->req_method) - 1;
    memcpy(c->req_method, req->method, mlen);
    c->req_method[mlen] = '\0';
    size_t plen = req->path_len < sizeof(c->req_path) - 1 ? req->path_len : sizeof(c->req_path) - 1;
    memcpy(c->req_path, req->path, plen);
    c->req_path[plen] = '\0';

    c->keep_alive = req->keep_alive;
    buf_reset(&srv->body_scratch);
    http_reply_t reply = {};
    void *user_tag = (void *)(uintptr_t)pack_ev_data(EV_HTTP, c->gen, idx);

    handler_action_t action = srv->handler.handle_request(
        srv->handler.ctx,
        req,
        srv->db,
        user_tag,
        now_ms,
        &reply,
        &srv->body_scratch,
        c->handler_state,
        sizeof(c->handler_state)
    );

    if (action == HANDLER_WAIT_DB) {
        if (srv->wait_count >= srv->cfg.max_conns) {
            buf_consume(&c->read_buf, req->total_len);
            http_reply_t busy = {.status = 503, .force_close = true};
            send_reply(srv, idx, &busy, false, now_ms);
            return;
        }
        wait_queue_push(srv, idx, now_ms);
        return;
    }

    buf_consume(&c->read_buf, req->total_len);

    if (action == HANDLER_DISPATCHED) {
        c->state = CONN_WAIT_PG_RESULT;
        conn_set_events(srv, idx, EPOLLERR | EPOLLHUP);
        return;
    }

    send_reply(srv, idx, &reply, c->keep_alive, now_ms);
}

static void drain_wait_queue(server_t *srv, uint64_t now_ms) {
    while (srv->wait_head != NO_IDX && pg_pool_has_idle(srv->db)) {
        size_t idx = srv->wait_head;
        wait_queue_remove(srv, idx);
        http_conn_t *c = &srv->conns[idx];
        if (c->state != CONN_WAIT_PG_SLOT || c->fd < 0) {
            continue;
        }
        try_process_read(srv, idx, now_ms);
    }
}

static void on_db_watch_fd(void *ctx, size_t slot_idx, int old_fd, int new_fd, uint32_t events) {
    server_t *srv = ctx;
    if (old_fd >= 0 && old_fd != new_fd) {
        epoll_ctl(srv->epoll_fd, EPOLL_CTL_DEL, old_fd, nullptr);
    }
    if (new_fd < 0) {
        return;
    }
    uint64_t tag = pack_ev_data(EV_PG, 0, slot_idx);
    struct epoll_event ev = {
        .events = events,
        .data = {.u64 = tag},
    };
    int op = (old_fd == new_fd) ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
    if (epoll_ctl(srv->epoll_fd, op, new_fd, &ev) != 0) {
        if (errno == EEXIST && op == EPOLL_CTL_ADD) {
            epoll_ctl(srv->epoll_fd, EPOLL_CTL_MOD, new_fd, &ev);
        } else if (errno == ENOENT && op == EPOLL_CTL_MOD) {
            epoll_ctl(srv->epoll_fd, EPOLL_CTL_ADD, new_fd, &ev);
        }
    }
}

static void on_db_idle(void *ctx) {
    server_t *srv = ctx;
    drain_wait_queue(srv, monotonic_ms());
}

static void on_db_result(
    void *ctx,
    void *user_data,
    pg_pool_result_status_t status,
    PGresult *pg_res
) {
    server_t *srv = ctx;
    uint64_t tag = (uint64_t)(uintptr_t)user_data;
    size_t idx = unpack_ev_idx(tag);
    uint32_t gen = unpack_ev_gen(tag);

    if (idx >= srv->cfg.max_conns) {
        return;
    }
    http_conn_t *c = &srv->conns[idx];
    if (c->state != CONN_WAIT_PG_RESULT || c->gen != gen || c->fd < 0) {
        return;
    }

    buf_reset(&srv->body_scratch);
    http_reply_t reply = {};
    srv->handler.handle_db_result(
        srv->handler.ctx,
        status,
        pg_res,
        c->handler_state,
        sizeof(c->handler_state),
        &reply,
        &srv->body_scratch
    );
    send_reply(srv, idx, &reply, c->keep_alive, monotonic_ms());
}

static void handle_accept(server_t *srv, uint64_t now_ms) {
    for (;;) {
        int client_fd = accept4(srv->listen_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            perror("accept4");
            return;
        }

        if (srv->free_top == 0) {
            close(client_fd);
            continue;
        }

        int one = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        size_t idx = srv->free_stack[--srv->free_top];
        http_conn_t *c = &srv->conns[idx];
        c->fd = client_fd;
        c->watched_events = 0;
        c->state = CONN_READ;
        c->keep_alive = true;
        c->close_after_write = false;
        c->in_wait_queue = false;
        c->wait_prev = NO_IDX;
        c->wait_next = NO_IDX;
        c->write_offset = 0;
        c->last_activity_ms = now_ms;
        c->wait_started_ms = 0;
        buf_reset(&c->read_buf);
        buf_reset(&c->write_buf);

        conn_set_events(srv, idx, EPOLLIN);
    }
}

static void handle_http_event(server_t *srv, size_t idx, uint32_t gen, uint32_t events, uint64_t now_ms) {
    if (idx >= srv->cfg.max_conns) {
        return;
    }
    http_conn_t *c = &srv->conns[idx];
    if (c->state == CONN_FREE || c->gen != gen || c->fd < 0) {
        return;
    }

    if ((events & (EPOLLERR | EPOLLHUP)) != 0) {
        conn_close(srv, idx);
        return;
    }

    if (c->state == CONN_WAIT_PG_SLOT || c->state == CONN_WAIT_PG_RESULT) {
        return;
    }

    if (c->state == CONN_WRITE && (events & EPOLLOUT) != 0) {
        try_write(srv, idx, now_ms);
        return;
    }

    if (c->state == CONN_READ && (events & EPOLLIN) != 0) {
        char tmp[8192];
        for (;;) {
            ssize_t n = recv(c->fd, tmp, sizeof(tmp), 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                conn_close(srv, idx);
                return;
            }
            if (n == 0) {
                conn_close(srv, idx);
                return;
            }
            c->last_activity_ms = now_ms;
            if (!buf_append(&c->read_buf, tmp, (size_t)n)) {
                http_reply_t err = {.status = 400, .force_close = true};
                send_reply(srv, idx, &err, false, now_ms);
                return;
            }
            try_process_read(srv, idx, now_ms);
            if (c->state != CONN_READ) {
                return;
            }
        }
    }
}

static void handle_timer(server_t *srv, uint64_t now_ms) {
    uint64_t expirations = 0;
    while (read(srv->timer_fd, &expirations, sizeof(expirations)) > 0) {
    }

    pg_pool_tick(srv->db, now_ms);
    drain_wait_queue(srv, now_ms);

    uint64_t idle_limit_ms = (uint64_t)srv->cfg.idle_timeout_sec * 1000ULL;
    for (size_t i = 0; i < srv->cfg.max_conns; i++) {
        http_conn_t *c = &srv->conns[i];
        if (c->state == CONN_FREE) {
            continue;
        }
        if (c->state == CONN_WAIT_PG_SLOT &&
            now_ms > c->wait_started_ms &&
            now_ms - c->wait_started_ms >= srv->cfg.request_timeout_ms) {
            wait_queue_remove(srv, i);
            http_reply_t busy = {.status = 503, .force_close = true};
            send_reply(srv, i, &busy, false, now_ms);
            continue;
        }
        if ((c->state == CONN_READ || c->state == CONN_WRITE) &&
            now_ms > c->last_activity_ms &&
            now_ms - c->last_activity_ms >= idle_limit_ms) {
            conn_close(srv, i);
        }
    }
}

[[nodiscard]] static int create_listener(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_addr = {.s_addr = htonl(INADDR_ANY)},
        .sin_port = htons(port),
    };
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, 4096) != 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

[[nodiscard]] static int create_timer(void) {
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0) {
        perror("timerfd_create");
        return -1;
    }
    struct itimerspec spec = {
        .it_interval = {
            .tv_sec = 0,
            .tv_nsec = (long)(TIMER_INTERVAL_MS * 1000000ULL),
        },
        .it_value = {
            .tv_sec = 0,
            .tv_nsec = (long)(TIMER_INTERVAL_MS * 1000000ULL),
        },
    };
    if (timerfd_settime(fd, 0, &spec, nullptr) != 0) {
        perror("timerfd_settime");
        close(fd);
        return -1;
    }
    return fd;
}

[[nodiscard]] static int create_signalfd(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, nullptr) != 0) {
        perror("sigprocmask");
        return -1;
    }
    int fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (fd < 0) {
        perror("signalfd");
        return -1;
    }
    return fd;
}

server_t *server_create(const app_config_t *cfg, const http_handler_t *handler) {
    if (cfg == nullptr || handler == nullptr ||
        handler->handle_request == nullptr || handler->handle_db_result == nullptr) {
        return nullptr;
    }

    server_t *srv = calloc(1, sizeof(*srv));
    if (srv == nullptr) {
        return nullptr;
    }
    srv->cfg = *cfg;
    srv->handler = *handler;
    srv->epoll_fd = -1;
    srv->listen_fd = -1;
    srv->timer_fd = -1;
    srv->signal_fd = -1;
    srv->wait_head = NO_IDX;
    srv->wait_tail = NO_IDX;

    buf_init(&srv->body_scratch, MAX_BODY_SCRATCH_BYTES);

    srv->conns = calloc(cfg->max_conns, sizeof(*srv->conns));
    srv->free_stack = calloc(cfg->max_conns, sizeof(*srv->free_stack));
    if (srv->conns == nullptr || srv->free_stack == nullptr) {
        server_destroy(srv);
        return nullptr;
    }
    for (size_t i = 0; i < cfg->max_conns; i++) {
        srv->conns[i].fd = -1;
        srv->conns[i].wait_prev = NO_IDX;
        srv->conns[i].wait_next = NO_IDX;
        buf_init(&srv->conns[i].read_buf, MAX_READ_BUF_BYTES);
        buf_init(&srv->conns[i].write_buf, MAX_WRITE_BUF_BYTES);
        srv->free_stack[cfg->max_conns - 1 - i] = i;
    }
    srv->free_top = cfg->max_conns;

    srv->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (srv->epoll_fd < 0) {
        perror("epoll_create1");
        server_destroy(srv);
        return nullptr;
    }

    srv->listen_fd = create_listener(cfg->port);
    if (srv->listen_fd < 0) {
        server_destroy(srv);
        return nullptr;
    }
    srv->timer_fd = create_timer();
    if (srv->timer_fd < 0) {
        server_destroy(srv);
        return nullptr;
    }
    srv->signal_fd = create_signalfd();
    if (srv->signal_fd < 0) {
        server_destroy(srv);
        return nullptr;
    }

    epoll_update(srv->epoll_fd, srv->listen_fd, 0, EPOLLIN, pack_ev_data(EV_LISTENER, 0, 0));
    epoll_update(srv->epoll_fd, srv->timer_fd, 0, EPOLLIN, pack_ev_data(EV_TIMER, 0, 0));
    epoll_update(srv->epoll_fd, srv->signal_fd, 0, EPOLLIN, pack_ev_data(EV_SIGNAL, 0, 0));

    srv->db = pg_pool_create(
        cfg,
        handler->stmts,
        handler->stmt_count,
        srv,
        on_db_watch_fd,
        on_db_result,
        on_db_idle
    );
    if (srv->db == nullptr) {
        server_destroy(srv);
        return nullptr;
    }

    return srv;
}

void server_destroy(server_t *srv) {
    if (srv == nullptr) {
        return;
    }
    if (srv->conns != nullptr) {
        for (size_t i = 0; i < srv->cfg.max_conns; i++) {
            if (srv->conns[i].fd >= 0) {
                close(srv->conns[i].fd);
            }
            buf_free(&srv->conns[i].read_buf);
            buf_free(&srv->conns[i].write_buf);
        }
        free(srv->conns);
    }
    free(srv->free_stack);

    pg_pool_destroy(srv->db);
    buf_free(&srv->body_scratch);

    if (srv->signal_fd >= 0) {
        close(srv->signal_fd);
    }
    if (srv->timer_fd >= 0) {
        close(srv->timer_fd);
    }
    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
    }
    if (srv->epoll_fd >= 0) {
        close(srv->epoll_fd);
    }
    free(srv);
}

static void begin_drain(server_t *srv, uint32_t signo, uint64_t now_ms) {
    if (srv->draining) {
        log_eventf(LOG_LEVEL_WARN, "server", "received second signal %u, forcing shutdown", signo);
        srv->running = false;
        return;
    }
    srv->draining = true;
    srv->drain_deadline_ms = now_ms + srv->cfg.shutdown_timeout_ms;

    if (srv->listen_fd >= 0) {
        epoll_update(srv->epoll_fd, srv->listen_fd, EPOLLIN, 0, 0);
        close(srv->listen_fd);
        srv->listen_fd = -1;
    }

    for (size_t i = 0; i < srv->cfg.max_conns; i++) {
        http_conn_t *c = &srv->conns[i];
        if (c->state == CONN_FREE) {
            continue;
        }
        if (c->state == CONN_READ && c->read_buf.len == 0) {
            conn_close(srv, i);
            continue;
        }
        c->keep_alive = false;
        c->close_after_write = true;
    }

    size_t active = srv->cfg.max_conns - srv->free_top;
    log_eventf(
        LOG_LEVEL_INFO,
        "server",
        "received signal %u, draining %zu active connections (timeout=%ums)",
        signo,
        active,
        srv->cfg.shutdown_timeout_ms
    );
}

static void maybe_finish_drain(server_t *srv, uint64_t now_ms) {
    if (!srv->draining || !srv->running) {
        return;
    }
    size_t active = srv->cfg.max_conns - srv->free_top;
    if (active == 0) {
        log_event(LOG_LEVEL_INFO, "server", "all connections drained, shutting down");
        srv->running = false;
        return;
    }
    if (now_ms >= srv->drain_deadline_ms) {
        log_eventf(
            LOG_LEVEL_WARN,
            "server",
            "drain timeout reached with %zu active connections, forcing shutdown",
            active
        );
        srv->running = false;
    }
}

int server_run(server_t *srv) {
    if (srv == nullptr) {
        return 1;
    }
    srv->running = true;
    pg_pool_start(srv->db, monotonic_ms());

    log_eventf(
        LOG_LEVEL_INFO,
        "server",
        "listening on :%u (pool=%zu, max_conns=%zu)",
        (unsigned)srv->cfg.port,
        srv->cfg.db_pool_size,
        srv->cfg.max_conns
    );

    struct epoll_event events[EPOLL_MAX_EVENTS];
    while (srv->running) {
        int nfds = epoll_wait(srv->epoll_fd, events, EPOLL_MAX_EVENTS, -1);
        if (nfds < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("epoll_wait");
            return 1;
        }

        uint64_t now_ms = monotonic_ms();
        for (int i = 0; i < nfds; i++) {
            uint64_t data = events[i].data.u64;
            ev_kind_t kind = unpack_ev_kind(data);
            switch (kind) {
                case EV_LISTENER:
                    handle_accept(srv, now_ms);
                    break;
                case EV_TIMER:
                    handle_timer(srv, now_ms);
                    break;
                case EV_SIGNAL: {
                    struct signalfd_siginfo info = {};
                    while (read(srv->signal_fd, &info, sizeof(info)) > 0) {
                        begin_drain(srv, info.ssi_signo, now_ms);
                    }
                    break;
                }
                case EV_PG:
                    pg_pool_handle_event(srv->db, unpack_ev_idx(data), events[i].events, now_ms);
                    break;
                case EV_HTTP:
                    handle_http_event(
                        srv,
                        unpack_ev_idx(data),
                        unpack_ev_gen(data),
                        events[i].events,
                        now_ms
                    );
                    break;
            }
        }
        maybe_finish_drain(srv, monotonic_ms());
    }
    return 0;
}
