#ifndef RINHA_BUF_H
#define RINHA_BUF_H

#include <stddef.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    size_t max_cap;
} buf_t;

void buf_init(buf_t *b, size_t max_cap);
void buf_free(buf_t *b);
void buf_reset(buf_t *b);
void buf_consume(buf_t *b, size_t n);

[[nodiscard]] bool buf_reserve(buf_t *b, size_t additional);
[[nodiscard]] bool buf_append(buf_t *b, const void *src, size_t n);
[[nodiscard]] bool buf_append_str(buf_t *b, const char *s);
[[nodiscard]] bool buf_append_char(buf_t *b, char c);

#endif
