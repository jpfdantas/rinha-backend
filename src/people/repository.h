#ifndef RINHA_PEOPLE_REPOSITORY_H
#define RINHA_PEOPLE_REPOSITORY_H

#include <stddef.h>
#include <stdint.h>

#include "libpq-fe.h"
#include "src/buf.h"
#include "src/people/person.h"
#include "src/pg_pool.h"

constexpr size_t PERSON_REPO_MAX_SEARCH_RESULTS = 50;

typedef enum {
    PERSON_REPO_OP_INSERT = 0,
    PERSON_REPO_OP_FIND_BY_ID,
    PERSON_REPO_OP_SEARCH,
    PERSON_REPO_OP_COUNT,
} person_repo_op_t;

typedef enum {
    PERSON_REPO_OK = 0,
    PERSON_REPO_NOT_FOUND,
    PERSON_REPO_CONFLICT,
    PERSON_REPO_ERROR,
} person_repo_status_t;

typedef struct {
    person_repo_status_t status;
    size_t row_count;
    person_view_t rows[PERSON_REPO_MAX_SEARCH_RESULTS];
    const char *count_text;
} person_repo_result_t;

const pg_prepared_stmt_t *person_repo_prepared_stmts(size_t *out_count);

[[nodiscard]] bool person_repo_insert(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *id,
    const person_input_t *input,
    buf_t *scratch
);

[[nodiscard]] bool person_repo_find_by_id(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *id
);

[[nodiscard]] bool person_repo_search(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *term,
    size_t term_len,
    buf_t *scratch
);

[[nodiscard]] bool person_repo_count(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms
);

void person_repo_decode_result(
    person_repo_op_t op,
    PGresult *pg_res,
    person_repo_result_t *out
);

#endif
