#ifndef RINHA_UTIL_H
#define RINHA_UTIL_H

#include <stddef.h>

#include "src/buf.h"

constexpr size_t UTIL_UUID_LEN = 36;
constexpr size_t UTIL_ISO_DATE_LEN = 10;

[[nodiscard]] bool utf8_codepoint_len(const char *s, size_t len, size_t *out_chars);
[[nodiscard]] bool is_valid_date_iso(const char *s, size_t len);
[[nodiscard]] bool is_valid_uuid(const char *s, size_t len);
[[nodiscard]] bool uuid_generate_v4(char out[static UTIL_UUID_LEN + 1]);
[[nodiscard]] bool escape_like_pattern(const char *src, size_t len, buf_t *out);
[[nodiscard]] bool pg_array_format(const char *const *items, size_t count, buf_t *out);

#endif
