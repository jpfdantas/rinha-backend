#ifndef RINHA_PEOPLE_PERSON_H
#define RINHA_PEOPLE_PERSON_H

#include <stddef.h>

#include "src/buf.h"
#include "src/util.h"

constexpr size_t PERSON_NICKNAME_MAX_CHARS = 32;
constexpr size_t PERSON_NAME_MAX_CHARS = 100;
constexpr size_t PERSON_STACK_ITEM_MAX_CHARS = 32;
constexpr size_t PERSON_STACK_MAX_ITEMS = 128;

// Max UTF-8 bytes per codepoint is 4, plus null terminator.
constexpr size_t PERSON_NICKNAME_BUF_SIZE = PERSON_NICKNAME_MAX_CHARS * 4 + 1;
constexpr size_t PERSON_NAME_BUF_SIZE = PERSON_NAME_MAX_CHARS * 4 + 1;
constexpr size_t PERSON_STACK_ITEM_BUF_SIZE = PERSON_STACK_ITEM_MAX_CHARS * 4 + 1;

// Request DTO for POST /pessoas (JSON keys: apelido, nome, nascimento, stack).
typedef struct {
    char nickname[PERSON_NICKNAME_BUF_SIZE];
    char name[PERSON_NAME_BUF_SIZE];
    char birth_date[UTIL_ISO_DATE_LEN + 1];
    bool has_stack;
    size_t stack_count;
    char stack[PERSON_STACK_MAX_ITEMS][PERSON_STACK_ITEM_BUF_SIZE];
} person_input_t;

// Response DTO for GET /pessoas/:id and GET /pessoas?t=...
typedef struct {
    const char *id;
    const char *nickname;
    const char *name;
    const char *birth_date;
    const char *stack_json; // JSON array string from PostgreSQL, or nullptr for SQL NULL.
} person_view_t;

// Parses and validates a POST /pessoas JSON body.
// On failure, returns false and sets *out_http_status to 400 or 422.
[[nodiscard]] bool person_parse_create_json(
    const char *body,
    size_t len,
    person_input_t *out,
    int *out_http_status
);

[[nodiscard]] bool person_serialize_json(const person_view_t *view, buf_t *out);
[[nodiscard]] bool person_serialize_list_json(const person_view_t *views, size_t count, buf_t *out);

#endif
