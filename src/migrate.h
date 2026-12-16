#ifndef RINHA_MIGRATE_H
#define RINHA_MIGRATE_H

#include <stddef.h>

#include "src/config.h"

constexpr size_t MIGRATE_MAX_FILES = 256;
constexpr size_t MIGRATE_MAX_NAME_LEN = 256;

typedef struct {
    char name[MIGRATE_MAX_NAME_LEN];
} migration_file_t;

// Scans `dir_path` for regular `*.sql` files and stores them sorted
// lexicographically in `out` (up to `max_files`).
[[nodiscard]] bool migrate_list_files(
    const char *dir_path,
    migration_file_t *out,
    size_t max_files,
    size_t *out_count
);

// Applies pending `*.sql` migrations from `cfg->migrations_dir` idempotently.
[[nodiscard]] int migrate_run(const app_config_t *cfg);

#endif
