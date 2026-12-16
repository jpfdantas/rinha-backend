#include "src/util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/random.h>
#include <unistd.h>

[[nodiscard]] static bool is_ascii_digit(char c) {
    return c >= '0' && c <= '9';
}

[[nodiscard]] static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

[[nodiscard]] static bool is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

bool utf8_codepoint_len(const char *s, size_t len, size_t *out_chars) {
    if (s == nullptr || out_chars == nullptr) {
        return false;
    }

    size_t i = 0;
    size_t chars = 0;
    while (i < len) {
        unsigned char b0 = (unsigned char)s[i];
        if (b0 == 0x00) {
            return false;
        }
        if (b0 <= 0x7F) {
            i += 1;
        } else if (b0 >= 0xC2 && b0 <= 0xDF) {
            if (i + 1 >= len) {
                return false;
            }
            unsigned char b1 = (unsigned char)s[i + 1];
            if ((b1 & 0xC0U) != 0x80U) {
                return false;
            }
            i += 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            if (i + 2 >= len) {
                return false;
            }
            unsigned char b1 = (unsigned char)s[i + 1];
            unsigned char b2 = (unsigned char)s[i + 2];
            if ((b1 & 0xC0U) != 0x80U || (b2 & 0xC0U) != 0x80U) {
                return false;
            }
            // Reject overlong encodings (E0 80..9F) and UTF-16 surrogates (ED A0..BF).
            if (b0 == 0xE0 && b1 < 0xA0) {
                return false;
            }
            if (b0 == 0xED && b1 >= 0xA0) {
                return false;
            }
            i += 3;
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            if (i + 3 >= len) {
                return false;
            }
            unsigned char b1 = (unsigned char)s[i + 1];
            unsigned char b2 = (unsigned char)s[i + 2];
            unsigned char b3 = (unsigned char)s[i + 3];
            if ((b1 & 0xC0U) != 0x80U || (b2 & 0xC0U) != 0x80U || (b3 & 0xC0U) != 0x80U) {
                return false;
            }
            // Reject overlong encodings (F0 80..8F) and codepoints > U+10FFFF (F4 90..BF).
            if (b0 == 0xF0 && b1 < 0x90) {
                return false;
            }
            if (b0 == 0xF4 && b1 > 0x8F) {
                return false;
            }
            i += 4;
        } else {
            return false;
        }
        chars += 1;
    }

    *out_chars = chars;
    return true;
}

bool is_valid_date_iso(const char *s, size_t len) {
    if (s == nullptr || len != UTIL_ISO_DATE_LEN) {
        return false;
    }
    if (s[4] != '-' || s[7] != '-') {
        return false;
    }
    for (size_t i = 0; i < UTIL_ISO_DATE_LEN; i++) {
        if (i == 4 || i == 7) {
            continue;
        }
        if (!is_ascii_digit(s[i])) {
            return false;
        }
    }

    int year = (s[0] - '0') * 1000 +
               (s[1] - '0') * 100 +
               (s[2] - '0') * 10 +
               (s[3] - '0');
    int month = (s[5] - '0') * 10 + (s[6] - '0');
    int day = (s[8] - '0') * 10 + (s[9] - '0');

    if (year < 1 || month < 1 || month > 12 || day < 1) {
        return false;
    }

    static constexpr int DAYS_IN_MONTH[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    int max_day = DAYS_IN_MONTH[month - 1];
    if (month == 2 && is_leap_year(year)) {
        max_day = 29;
    }
    return day <= max_day;
}

bool is_valid_uuid(const char *s, size_t len) {
    if (s == nullptr || len != UTIL_UUID_LEN) {
        return false;
    }
    for (size_t i = 0; i < UTIL_UUID_LEN; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') {
                return false;
            }
        } else if (!is_hex_digit(s[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] static bool read_random_bytes(uint8_t *dst, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = getrandom(dst + offset, len - offset, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        offset += (size_t)n;
    }
    if (offset == len) {
        return true;
    }

    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    while (offset < len) {
        ssize_t n = read(fd, dst + offset, len - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return false;
        }
        if (n == 0) {
            close(fd);
            return false;
        }
        offset += (size_t)n;
    }
    close(fd);
    return true;
}

bool uuid_generate_v4(char out[static UTIL_UUID_LEN + 1]) {
    static constexpr char HEX[] = "0123456789abcdef";
    uint8_t bytes[16] = {};
    if (!read_random_bytes(bytes, sizeof(bytes))) {
        return false;
    }

    // RFC 9562 version 4 and variant 10xx.
    bytes[6] = (uint8_t)((bytes[6] & 0x0FU) | 0x40U);
    bytes[8] = (uint8_t)((bytes[8] & 0x3FU) | 0x80U);

    size_t pos = 0;
    for (size_t i = 0; i < sizeof(bytes); i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            out[pos++] = '-';
        }
        out[pos++] = HEX[(bytes[i] >> 4U) & 0x0FU];
        out[pos++] = HEX[bytes[i] & 0x0FU];
    }
    out[pos] = '\0';
    return true;
}

bool escape_like_pattern(const char *src, size_t len, buf_t *out) {
    if (src == nullptr || out == nullptr) {
        return false;
    }
    buf_reset(out);
    if (!buf_append_char(out, '%')) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        if (c == '\0') {
            return false;
        }
        if (c == '\\' || c == '%' || c == '_') {
            if (!buf_append_char(out, '\\')) {
                return false;
            }
        }
        if (!buf_append_char(out, c)) {
            return false;
        }
    }
    if (!buf_append_char(out, '%')) {
        return false;
    }
    if (!buf_append_char(out, '\0')) {
        return false;
    }
    return true;
}

bool pg_array_format(const char *const *items, size_t count, buf_t *out) {
    if (out == nullptr || (count > 0 && items == nullptr)) {
        return false;
    }
    buf_reset(out);
    if (!buf_append_char(out, '{')) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (items[i] == nullptr) {
            return false;
        }
        if (i > 0 && !buf_append_char(out, ',')) {
            return false;
        }
        // Always double-quote so "", "NULL", commas, braces, and whitespace stay literal.
        if (!buf_append_char(out, '"')) {
            return false;
        }
        const char *item = items[i];
        for (size_t j = 0; item[j] != '\0'; j++) {
            char c = item[j];
            if (c == '\\' || c == '"') {
                if (!buf_append_char(out, '\\')) {
                    return false;
                }
            }
            if (!buf_append_char(out, c)) {
                return false;
            }
        }
        if (!buf_append_char(out, '"')) {
            return false;
        }
    }
    if (!buf_append_char(out, '}')) {
        return false;
    }
    if (!buf_append_char(out, '\0')) {
        return false;
    }
    return true;
}
