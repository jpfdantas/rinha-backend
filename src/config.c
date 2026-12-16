#include "src/config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr char DEFAULT_DB_URL[] =
    "postgresql://rinha:rinha@127.0.0.1:5432/rinha";

[[nodiscard]] static bool parse_uint_env(
    const char *name,
    unsigned long long min_val,
    unsigned long long max_val,
    unsigned long long default_val,
    unsigned long long *out
) {
    const char *raw = getenv(name);
    if (raw == nullptr || raw[0] == '\0') {
        *out = default_val;
        return true;
    }

    if (raw[0] == '-' || raw[0] == '+') {
        fprintf(stderr, "invalid %s='%s': sign not allowed\n", name, raw);
        return false;
    }

    errno = 0;
    char *end = nullptr;
    unsigned long long val = strtoull(raw, &end, 10);
    if (errno != 0 || end == raw || *end != '\0' || val < min_val || val > max_val) {
        fprintf(
            stderr,
            "invalid %s='%s': expected integer in [%llu, %llu]\n",
            name,
            raw,
            min_val,
            max_val
        );
        return false;
    }

    *out = val;
    return true;
}

bool config_load(app_config_t *cfg) {
    if (cfg == nullptr) {
        return false;
    }
    *cfg = (app_config_t){};

    unsigned long long val = 0;
    if (!parse_uint_env("PORT", 1, 65535, RINHA_DEFAULT_PORT, &val)) {
        return false;
    }
    cfg->port = (uint16_t)val;

    if (!parse_uint_env("DB_POOL_SIZE", 1, 64, RINHA_DEFAULT_DB_POOL_SIZE, &val)) {
        return false;
    }
    cfg->db_pool_size = (size_t)val;

    if (!parse_uint_env("MAX_CONNS", 16, 16384, RINHA_DEFAULT_MAX_CONNS, &val)) {
        return false;
    }
    cfg->max_conns = (size_t)val;

    if (!parse_uint_env("IDLE_TIMEOUT_SEC", 1, 3600, RINHA_DEFAULT_IDLE_TIMEOUT_SEC, &val)) {
        return false;
    }
    cfg->idle_timeout_sec = (uint32_t)val;

    if (!parse_uint_env("REQUEST_TIMEOUT_MS", 100, 60000, RINHA_DEFAULT_REQUEST_TIMEOUT_MS, &val)) {
        return false;
    }
    cfg->request_timeout_ms = (uint32_t)val;

    const char *db_url = getenv("DB_URL");
    if (db_url == nullptr || db_url[0] == '\0') {
        db_url = DEFAULT_DB_URL;
    }

    size_t db_url_len = strlen(db_url);
    if (db_url_len >= sizeof(cfg->db_url)) {
        fprintf(stderr, "invalid DB_URL: exceeds %zu bytes\n", sizeof(cfg->db_url) - 1);
        return false;
    }
    memcpy(cfg->db_url, db_url, db_url_len + 1);
    return true;
}
