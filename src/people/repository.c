#include "src/people/repository.h"

#include <stdio.h>
#include <string.h>

#include "src/util.h"

static const pg_prepared_stmt_t PEOPLE_STMTS[] = {
    {
        .name = "people_insert",
        .sql = "INSERT INTO pessoas (id, apelido, nome, nascimento, stack) "
               "VALUES ($1::uuid, $2, $3, $4::date, $5::text[])",
        .n_params = 5,
    },
    {
        .name = "people_find_by_id",
        .sql = "SELECT id::text, apelido, nome, nascimento::text, array_to_json(stack)::text "
               "FROM pessoas WHERE id = $1::uuid",
        .n_params = 1,
    },
    {
        .name = "people_search",
        .sql = "SELECT id::text, apelido, nome, nascimento::text, array_to_json(stack)::text "
               "FROM pessoas WHERE busca ILIKE $1 ESCAPE '\\' LIMIT 50",
        .n_params = 1,
    },
    {
        .name = "people_count",
        .sql = "SELECT COUNT(*)::text FROM pessoas",
        .n_params = 0,
    },
};

const pg_prepared_stmt_t *person_repo_prepared_stmts(size_t *out_count) {
    if (out_count != nullptr) {
        *out_count = sizeof(PEOPLE_STMTS) / sizeof(PEOPLE_STMTS[0]);
    }
    return PEOPLE_STMTS;
}

bool person_repo_insert(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *id,
    const person_input_t *input,
    buf_t *scratch
) {
    const char *stack_literal = nullptr;
    if (input->has_stack) {
        const char *items[PERSON_STACK_MAX_ITEMS] = {};
        for (size_t i = 0; i < input->stack_count; i++) {
            items[i] = input->stack[i];
        }
        if (!pg_array_format(items, input->stack_count, scratch)) {
            return false;
        }
        stack_literal = scratch->data;
    }

    const char *params[5] = {
        id,
        input->nickname,
        input->name,
        input->birth_date,
        stack_literal,
    };
    return pg_pool_exec(db, "people_insert", 5, params, user_tag, now_ms);
}

bool person_repo_find_by_id(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *id
) {
    const char *params[1] = {id};
    return pg_pool_exec(db, "people_find_by_id", 1, params, user_tag, now_ms);
}

bool person_repo_search(
    pg_pool_t *db,
    void *user_tag,
    uint64_t now_ms,
    const char *term,
    size_t term_len,
    buf_t *scratch
) {
    if (!escape_like_pattern(term, term_len, scratch)) {
        return false;
    }
    const char *params[1] = {scratch->data};
    return pg_pool_exec(db, "people_search", 1, params, user_tag, now_ms);
}

bool person_repo_count(pg_pool_t *db, void *user_tag, uint64_t now_ms) {
    return pg_pool_exec(db, "people_count", 0, nullptr, user_tag, now_ms);
}

static person_view_t row_to_person_view(PGresult *pg_res, int row) {
    return (person_view_t){
        .id = PQgetvalue(pg_res, row, 0),
        .nickname = PQgetvalue(pg_res, row, 1),
        .name = PQgetvalue(pg_res, row, 2),
        .birth_date = PQgetvalue(pg_res, row, 3),
        .stack_json = PQgetisnull(pg_res, row, 4) ? nullptr : PQgetvalue(pg_res, row, 4),
    };
}

void person_repo_decode_result(
    person_repo_op_t op,
    PGresult *pg_res,
    person_repo_result_t *out
) {
    *out = (person_repo_result_t){.status = PERSON_REPO_ERROR};
    if (pg_res == nullptr) {
        return;
    }

    ExecStatusType est = PQresultStatus(pg_res);
    switch (op) {
        case PERSON_REPO_OP_INSERT:
            if (est == PGRES_COMMAND_OK) {
                out->status = PERSON_REPO_OK;
                return;
            }
            {
                const char *sqlstate = PQresultErrorField(pg_res, PG_DIAG_SQLSTATE);
                if (sqlstate != nullptr && strcmp(sqlstate, "23505") == 0) {
                    out->status = PERSON_REPO_CONFLICT;
                    return;
                }
                fprintf(
                    stderr,
                    "people_insert failed (%s): %s",
                    sqlstate != nullptr ? sqlstate : "?",
                    PQresultErrorMessage(pg_res)
                );
            }
            return;

        case PERSON_REPO_OP_FIND_BY_ID:
            if (est != PGRES_TUPLES_OK) {
                fprintf(stderr, "people_find_by_id failed: %s", PQresultErrorMessage(pg_res));
                return;
            }
            if (PQntuples(pg_res) == 0) {
                out->status = PERSON_REPO_NOT_FOUND;
                return;
            }
            out->status = PERSON_REPO_OK;
            out->row_count = 1;
            out->rows[0] = row_to_person_view(pg_res, 0);
            return;

        case PERSON_REPO_OP_SEARCH:
            if (est != PGRES_TUPLES_OK) {
                fprintf(stderr, "people_search failed: %s", PQresultErrorMessage(pg_res));
                return;
            }
            {
                int n = PQntuples(pg_res);
                if (n < 0) {
                    n = 0;
                }
                size_t count = (size_t)n;
                if (count > PERSON_REPO_MAX_SEARCH_RESULTS) {
                    count = PERSON_REPO_MAX_SEARCH_RESULTS;
                }
                out->status = PERSON_REPO_OK;
                out->row_count = count;
                for (size_t i = 0; i < count; i++) {
                    out->rows[i] = row_to_person_view(pg_res, (int)i);
                }
            }
            return;

        case PERSON_REPO_OP_COUNT:
            if (est != PGRES_TUPLES_OK || PQntuples(pg_res) != 1) {
                fprintf(stderr, "people_count failed: %s", PQresultErrorMessage(pg_res));
                return;
            }
            out->status = PERSON_REPO_OK;
            out->count_text = PQgetvalue(pg_res, 0, 0);
            return;
    }
}
