#include "src/buf.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static constexpr size_t BUF_INITIAL_CAP = 256;

void buf_init(buf_t *b, size_t max_cap) {
    *b = (buf_t){
        .data = nullptr,
        .len = 0,
        .cap = 0,
        .max_cap = max_cap,
    };
}

void buf_free(buf_t *b) {
    if (b == nullptr) {
        return;
    }
    free(b->data);
    b->data = nullptr;
    b->len = 0;
    b->cap = 0;
}

void buf_reset(buf_t *b) {
    b->len = 0;
}

void buf_consume(buf_t *b, size_t n) {
    if (n >= b->len) {
        b->len = 0;
        return;
    }
    size_t remaining = b->len - n;
    memmove(b->data, b->data + n, remaining);
    b->len = remaining;
}

bool buf_reserve(buf_t *b, size_t additional) {
    if (additional > SIZE_MAX - b->len) {
        return false;
    }
    size_t needed = b->len + additional;
    if (b->max_cap > 0 && needed > b->max_cap) {
        return false;
    }
    if (needed <= b->cap) {
        return true;
    }

    size_t new_cap = b->cap == 0 ? BUF_INITIAL_CAP : b->cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    if (b->max_cap > 0 && new_cap > b->max_cap) {
        new_cap = b->max_cap;
    }

    char *new_data = realloc(b->data, new_cap);
    if (new_data == nullptr) {
        return false;
    }
    b->data = new_data;
    b->cap = new_cap;
    return true;
}

bool buf_append(buf_t *b, const void *src, size_t n) {
    if (n == 0) {
        return true;
    }
    if (!buf_reserve(b, n)) {
        return false;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}

bool buf_append_str(buf_t *b, const char *s) {
    return buf_append(b, s, strlen(s));
}

bool buf_append_char(buf_t *b, char c) {
    return buf_append(b, &c, 1);
}
