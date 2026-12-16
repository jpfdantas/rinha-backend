#ifndef RINHA_LOG_H
#define RINHA_LOG_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    LOG_LEVEL_DEBUG = 0,
    LOG_LEVEL_INFO = 1,
    LOG_LEVEL_WARN = 2,
    LOG_LEVEL_ERROR = 3,
} log_level_t;

typedef enum {
    LOG_FORMAT_JSON = 0,
    LOG_FORMAT_TEXT = 1,
} log_format_t;

void log_init(log_level_t level, log_format_t format);
[[nodiscard]] log_level_t log_get_level(void);

void log_event(log_level_t level, const char *component, const char *msg);
void log_eventf(log_level_t level, const char *component, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

void log_http_access(
    const char *method,
    const char *path,
    int status,
    uint64_t latency_ms
);

// Formats a structured event or HTTP access log line (without trailing newline)
// into [dst, dst + cap). Exposed primarily for deterministic unit testing.
[[nodiscard]] size_t log_format_event(
    char *dst,
    size_t cap,
    log_format_t format,
    const char *ts_iso,
    log_level_t level,
    const char *component,
    const char *msg
);

[[nodiscard]] size_t log_format_http(
    char *dst,
    size_t cap,
    log_format_t format,
    const char *ts_iso,
    const char *method,
    const char *path,
    int status,
    uint64_t latency_ms
);

#endif
