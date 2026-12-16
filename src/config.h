#ifndef RINHA_CONFIG_H
#define RINHA_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#include "src/log.h"

constexpr uint16_t RINHA_DEFAULT_PORT = 8080;
constexpr size_t RINHA_DEFAULT_DB_POOL_SIZE = 12;
constexpr size_t RINHA_DEFAULT_MAX_CONNS = 1024;
constexpr uint32_t RINHA_DEFAULT_IDLE_TIMEOUT_SEC = 30;
constexpr uint32_t RINHA_DEFAULT_REQUEST_TIMEOUT_MS = 5000;
constexpr uint32_t RINHA_DEFAULT_SHUTDOWN_TIMEOUT_MS = 5000;
constexpr size_t RINHA_MAX_DB_URL_LEN = 512;
constexpr size_t RINHA_MAX_PATH_LEN = 512;

typedef struct {
    uint16_t port;
    char db_url[RINHA_MAX_DB_URL_LEN];
    size_t db_pool_size;
    size_t max_conns;
    uint32_t idle_timeout_sec;
    uint32_t request_timeout_ms;
    uint32_t shutdown_timeout_ms;
    log_level_t log_level;
    log_format_t log_format;
    char migrations_dir[RINHA_MAX_PATH_LEN];
} app_config_t;

[[nodiscard]] bool config_load(app_config_t *cfg);

#endif
