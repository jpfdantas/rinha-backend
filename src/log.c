#include "src/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <time.h>

static log_level_t g_log_level = LOG_LEVEL_INFO;
static log_format_t g_log_format = LOG_FORMAT_JSON;

typedef struct {
    char *dst;
    size_t cap;
    size_t pos;
} log_buf_t;

static const char *level_str(log_level_t level) {
    switch (level) {
        case LOG_LEVEL_DEBUG:
            return "debug";
        case LOG_LEVEL_INFO:
            return "info";
        case LOG_LEVEL_WARN:
            return "warn";
        case LOG_LEVEL_ERROR:
            return "error";
    }
    return "info";
}

static void format_utc_now(char *dst, size_t cap) {
    struct timespec ts = {};
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        snprintf(dst, cap, "1970-01-01T00:00:00.000Z");
        return;
    }
    struct tm tm_utc = {};
    if (gmtime_r(&ts.tv_sec, &tm_utc) == nullptr) {
        snprintf(dst, cap, "1970-01-01T00:00:00.000Z");
        return;
    }
    unsigned ms = (unsigned)((ts.tv_nsec >= 0 ? ts.tv_nsec : 0) / 1000000L) % 1000U;
    snprintf(
        dst,
        cap,
        "%04d-%02d-%02dT%02d:%02d:%02d.%03uZ",
        (tm_utc.tm_year + 1900) % 10000,
        (tm_utc.tm_mon + 1) % 100,
        tm_utc.tm_mday % 100,
        tm_utc.tm_hour % 100,
        tm_utc.tm_min % 100,
        tm_utc.tm_sec % 100,
        ms
    );
}

static void lb_putc(log_buf_t *lb, char ch) {
    if (lb->pos + 1 < lb->cap) {
        lb->dst[lb->pos++] = ch;
    }
}

static void lb_puts(log_buf_t *lb, const char *s) {
    if (s == nullptr) {
        return;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        lb_putc(lb, s[i]);
    }
}

static void lb_put_json_escaped(log_buf_t *lb, const char *s) {
    if (s == nullptr) {
        return;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)s[i];
        const char *esc = nullptr;
        switch (ch) {
            case '"':
                esc = "\\\"";
                break;
            case '\\':
                esc = "\\\\";
                break;
            case '\n':
                esc = "\\n";
                break;
            case '\r':
                esc = "\\r";
                break;
            case '\t':
                esc = "\\t";
                break;
            default:
                break;
        }
        if (esc != nullptr) {
            lb_puts(lb, esc);
        } else if (ch < 0x20U) {
            char hex[8];
            snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)ch);
            lb_puts(lb, hex);
        } else {
            lb_putc(lb, (char)ch);
        }
    }
}

static void emit_line(log_level_t level, const char *line) {
    FILE *stream = (level >= LOG_LEVEL_WARN) ? stderr : stdout;
    fprintf(stream, "%s\n", line);
    fflush(stream);
}

void log_init(log_level_t level, log_format_t format) {
    g_log_level = level;
    g_log_format = format;
}

log_level_t log_get_level(void) {
    return g_log_level;
}

size_t log_format_event(
    char *dst,
    size_t cap,
    log_format_t format,
    const char *ts_iso,
    log_level_t level,
    const char *component,
    const char *msg
) {
    if (dst == nullptr || cap == 0) {
        return 0;
    }
    const char *lvl = level_str(level);
    const char *ts = ts_iso != nullptr ? ts_iso : "";
    const char *comp = component != nullptr ? component : "app";
    const char *text = msg != nullptr ? msg : "";

    if (format == LOG_FORMAT_TEXT) {
        int n = snprintf(dst, cap, "%s %-5s [%s] %s", ts, lvl, comp, text);
        if (n < 0) {
            dst[0] = '\0';
            return 0;
        }
        return (size_t)n < cap ? (size_t)n : cap - 1;
    }

    log_buf_t lb = {.dst = dst, .cap = cap, .pos = 0};
    lb_puts(&lb, "{\"ts\":\"");
    lb_put_json_escaped(&lb, ts);
    lb_puts(&lb, "\",\"level\":\"");
    lb_put_json_escaped(&lb, lvl);
    lb_puts(&lb, "\",\"component\":\"");
    lb_put_json_escaped(&lb, comp);
    lb_puts(&lb, "\",\"msg\":\"");
    lb_put_json_escaped(&lb, text);
    lb_puts(&lb, "\"}");
    lb.dst[lb.pos] = '\0';
    return lb.pos;
}

size_t log_format_http(
    char *dst,
    size_t cap,
    log_format_t format,
    const char *ts_iso,
    const char *method,
    const char *path,
    int status,
    uint64_t latency_ms
) {
    if (dst == nullptr || cap == 0) {
        return 0;
    }
    const char *ts = ts_iso != nullptr ? ts_iso : "";
    const char *m = method != nullptr ? method : "";
    const char *p = path != nullptr ? path : "";

    if (format == LOG_FORMAT_TEXT) {
        int n = snprintf(
            dst,
            cap,
            "%s info  [http] %s %s status=%d latency_ms=%llu",
            ts,
            m,
            p,
            status,
            (unsigned long long)latency_ms
        );
        if (n < 0) {
            dst[0] = '\0';
            return 0;
        }
        return (size_t)n < cap ? (size_t)n : cap - 1;
    }

    char num_buf[96];
    snprintf(
        num_buf,
        sizeof(num_buf),
        "\",\"status\":%d,\"latency_ms\":%llu}",
        status,
        (unsigned long long)latency_ms
    );

    log_buf_t lb = {.dst = dst, .cap = cap, .pos = 0};
    lb_puts(&lb, "{\"ts\":\"");
    lb_put_json_escaped(&lb, ts);
    lb_puts(&lb, "\",\"level\":\"info\",\"component\":\"http\",\"method\":\"");
    lb_put_json_escaped(&lb, m);
    lb_puts(&lb, "\",\"path\":\"");
    lb_put_json_escaped(&lb, p);
    lb_puts(&lb, num_buf);
    lb.dst[lb.pos] = '\0';
    return lb.pos;
}

void log_event(log_level_t level, const char *component, const char *msg) {
    if (level < g_log_level) {
        return;
    }
    char ts[48];
    format_utc_now(ts, sizeof(ts));
    char line[1024];
    (void)log_format_event(line, sizeof(line), g_log_format, ts, level, component, msg);
    emit_line(level, line);
}

void log_eventf(log_level_t level, const char *component, const char *fmt, ...) {
    if (level < g_log_level || fmt == nullptr) {
        return;
    }
    char msg[768];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    log_event(level, component, msg);
}

void log_http_access(
    const char *method,
    const char *path,
    int status,
    uint64_t latency_ms
) {
    if (LOG_LEVEL_INFO < g_log_level) {
        return;
    }
    char ts[48];
    format_utc_now(ts, sizeof(ts));
    char line[1024];
    (void)log_format_http(line, sizeof(line), g_log_format, ts, method, path, status, latency_ms);
    emit_line(LOG_LEVEL_INFO, line);
}
