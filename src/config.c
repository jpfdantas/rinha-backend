#include "src/config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static constexpr char LOCAL_MIGRATIONS_DIR[] = "db/migrations";
static constexpr char INSTALLED_MIGRATIONS_DIR[] = "/usr/local/share/rinha/migrations";

typedef struct {
    const char *name;
    int value;
} enum_entry_t;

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

[[nodiscard]] static bool parse_enum_env(
    const char *name,
    const enum_entry_t *entries,
    size_t entry_count,
    int default_val,
    int *out
) {
    const char *raw = getenv(name);
    if (raw == nullptr || raw[0] == '\0') {
        *out = default_val;
        return true;
    }
    for (size_t i = 0; i < entry_count; i++) {
        if (strcmp(raw, entries[i].name) == 0) {
            *out = entries[i].value;
            return true;
        }
    }
    fprintf(stderr, "invalid %s='%s'\n", name, raw);
    return false;
}

[[nodiscard]] static bool copy_bounded_str(
    const char *name,
    const char *src,
    char *dst,
    size_t dst_cap
) {
    size_t len = strlen(src);
    if (len >= dst_cap) {
        fprintf(stderr, "invalid %s: exceeds %zu bytes\n", name, dst_cap - 1);
        return false;
    }
    memcpy(dst, src, len + 1);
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

    if (!parse_uint_env("SHUTDOWN_TIMEOUT_MS", 100, 60000, RINHA_DEFAULT_SHUTDOWN_TIMEOUT_MS, &val)) {
        return false;
    }
    cfg->shutdown_timeout_ms = (uint32_t)val;

    static const enum_entry_t log_levels[] = {
        {"debug", LOG_LEVEL_DEBUG},
        {"info", LOG_LEVEL_INFO},
        {"warn", LOG_LEVEL_WARN},
        {"error", LOG_LEVEL_ERROR},
    };
    int enum_val = 0;
    if (!parse_enum_env("LOG_LEVEL", log_levels, sizeof(log_levels) / sizeof(log_levels[0]), LOG_LEVEL_INFO, &enum_val)) {
        return false;
    }
    cfg->log_level = (log_level_t)enum_val;

    static const enum_entry_t log_formats[] = {
        {"json", LOG_FORMAT_JSON},
        {"text", LOG_FORMAT_TEXT},
    };
    if (!parse_enum_env("LOG_FORMAT", log_formats, sizeof(log_formats) / sizeof(log_formats[0]), LOG_FORMAT_JSON, &enum_val)) {
        return false;
    }
    cfg->log_format = (log_format_t)enum_val;

    const char *db_url = getenv("DB_URL");
    if (db_url == nullptr || db_url[0] == '\0') {
        fprintf(stderr, "missing required environment variable: DB_URL\n");
        return false;
    }
    if (!copy_bounded_str("DB_URL", db_url, cfg->db_url, sizeof(cfg->db_url))) {
        return false;
    }

    const char *migrations_dir = getenv("MIGRATIONS_DIR");
    if (migrations_dir == nullptr || migrations_dir[0] == '\0') {
        migrations_dir = (access(LOCAL_MIGRATIONS_DIR, R_OK | X_OK) == 0)
                             ? LOCAL_MIGRATIONS_DIR
                             : INSTALLED_MIGRATIONS_DIR;
    }
    return copy_bounded_str(
        "MIGRATIONS_DIR",
        migrations_dir,
        cfg->migrations_dir,
        sizeof(cfg->migrations_dir)
    );
}
