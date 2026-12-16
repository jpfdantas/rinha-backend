#include "src/migrate.h"

#include "libpq-fe.h"
#include "src/log.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static constexpr char ADVISORY_LOCK_SQL[] = "SELECT pg_advisory_lock(72491823)";
static constexpr char ADVISORY_UNLOCK_SQL[] = "SELECT pg_advisory_unlock(72491823)";
static constexpr char CREATE_TRACKING_SQL[] =
    "CREATE TABLE IF NOT EXISTS schema_migrations ("
    "    version TEXT PRIMARY KEY,"
    "    applied_at TIMESTAMPTZ NOT NULL DEFAULT now()"
    ")";

[[nodiscard]] static bool has_sql_suffix(const char *name) {
    size_t len = strlen(name);
    return len > 4 && strcmp(name + len - 4, ".sql") == 0;
}

static int cmp_migration_file(const void *a, const void *b) {
    const migration_file_t *fa = a;
    const migration_file_t *fb = b;
    return strcmp(fa->name, fb->name);
}

bool migrate_list_files(
    const char *dir_path,
    migration_file_t *out,
    size_t max_files,
    size_t *out_count
) {
    if (dir_path == nullptr || out == nullptr || out_count == nullptr) {
        return false;
    }
    *out_count = 0;

    DIR *dir = opendir(dir_path);
    if (dir == nullptr) {
        log_eventf(LOG_LEVEL_ERROR, "migrate", "failed to open migrations dir '%s'", dir_path);
        return false;
    }

    struct dirent *ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (ent->d_name[0] == '.' || !has_sql_suffix(ent->d_name)) {
            continue;
        }
        char full_path[1024];
        int n = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full_path)) {
            closedir(dir);
            return false;
        }
        struct stat st = {};
        if (stat(full_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }
        if (*out_count >= max_files) {
            log_eventf(LOG_LEVEL_ERROR, "migrate", "too many migration files (max=%zu)", max_files);
            closedir(dir);
            return false;
        }
        size_t name_len = strlen(ent->d_name);
        if (name_len >= MIGRATE_MAX_NAME_LEN) {
            closedir(dir);
            return false;
        }
        memcpy(out[*out_count].name, ent->d_name, name_len + 1);
        (*out_count)++;
    }
    closedir(dir);

    if (*out_count > 1) {
        qsort(out, *out_count, sizeof(out[0]), cmp_migration_file);
    }
    return true;
}

[[nodiscard]] static char *read_file_text(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (fp == nullptr) {
        return nullptr;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return nullptr;
    }
    long sz = ftell(fp);
    if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return nullptr;
    }
    char *buf = malloc((size_t)sz + 1);
    if (buf == nullptr) {
        fclose(fp);
        return nullptr;
    }
    size_t read_n = sz > 0 ? fread(buf, 1, (size_t)sz, fp) : 0;
    fclose(fp);
    if (read_n != (size_t)sz) {
        free(buf);
        return nullptr;
    }
    buf[read_n] = '\0';
    return buf;
}

[[nodiscard]] static bool exec_simple(PGconn *conn, const char *sql, const char *label) {
    PGresult *res = PQexec(conn, sql);
    ExecStatusType st = PQresultStatus(res);
    if (st != PGRES_COMMAND_OK && st != PGRES_TUPLES_OK) {
        log_eventf(LOG_LEVEL_ERROR, "migrate", "%s failed: %s", label, PQerrorMessage(conn));
        PQclear(res);
        return false;
    }
    PQclear(res);
    return true;
}

[[nodiscard]] static bool is_migration_applied(PGconn *conn, const char *version, bool *applied) {
    const char *params[1] = {version};
    PGresult *res = PQexecParams(
        conn,
        "SELECT 1 FROM schema_migrations WHERE version = $1",
        1,
        nullptr,
        params,
        nullptr,
        nullptr,
        0
    );
    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        log_eventf(
            LOG_LEVEL_ERROR,
            "migrate",
            "failed to query schema_migrations: %s",
            PQerrorMessage(conn)
        );
        PQclear(res);
        return false;
    }
    *applied = PQntuples(res) > 0;
    PQclear(res);
    return true;
}

[[nodiscard]] static bool apply_migration(PGconn *conn, const char *dir_path, const char *version) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", dir_path, version);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return false;
    }

    char *sql = read_file_text(path);
    if (sql == nullptr) {
        log_eventf(LOG_LEVEL_ERROR, "migrate", "failed to read migration '%s'", path);
        return false;
    }

    if (!exec_simple(conn, "BEGIN", "BEGIN")) {
        free(sql);
        return false;
    }

    if (!exec_simple(conn, sql, version)) {
        free(sql);
        (void)exec_simple(conn, "ROLLBACK", "ROLLBACK");
        return false;
    }
    free(sql);

    const char *params[1] = {version};
    PGresult *ins = PQexecParams(
        conn,
        "INSERT INTO schema_migrations (version) VALUES ($1)",
        1,
        nullptr,
        params,
        nullptr,
        nullptr,
        0
    );
    if (PQresultStatus(ins) != PGRES_COMMAND_OK) {
        log_eventf(
            LOG_LEVEL_ERROR,
            "migrate",
            "failed to record migration '%s': %s",
            version,
            PQerrorMessage(conn)
        );
        PQclear(ins);
        (void)exec_simple(conn, "ROLLBACK", "ROLLBACK");
        return false;
    }
    PQclear(ins);

    return exec_simple(conn, "COMMIT", "COMMIT");
}

int migrate_run(const app_config_t *cfg) {
    if (cfg == nullptr) {
        return 1;
    }

    migration_file_t files[MIGRATE_MAX_FILES];
    size_t file_count = 0;
    if (!migrate_list_files(cfg->migrations_dir, files, MIGRATE_MAX_FILES, &file_count)) {
        return 1;
    }

    PGconn *conn = PQconnectdb(cfg->db_url);
    if (conn == nullptr || PQstatus(conn) != CONNECTION_OK) {
        log_eventf(
            LOG_LEVEL_ERROR,
            "migrate",
            "database connection failed: %s",
            conn != nullptr ? PQerrorMessage(conn) : "out of memory"
        );
        if (conn != nullptr) {
            PQfinish(conn);
        }
        return 1;
    }

    int rc = 1;
    if (!exec_simple(conn, ADVISORY_LOCK_SQL, "advisory lock")) {
        goto cleanup;
    }
    if (!exec_simple(conn, CREATE_TRACKING_SQL, "create schema_migrations")) {
        goto unlock;
    }

    size_t applied_count = 0;
    for (size_t i = 0; i < file_count; i++) {
        bool already = false;
        if (!is_migration_applied(conn, files[i].name, &already)) {
            goto unlock;
        }
        if (already) {
            log_eventf(LOG_LEVEL_DEBUG, "migrate", "skipping '%s' (already applied)", files[i].name);
            continue;
        }
        log_eventf(LOG_LEVEL_INFO, "migrate", "applying '%s'", files[i].name);
        if (!apply_migration(conn, cfg->migrations_dir, files[i].name)) {
            goto unlock;
        }
        applied_count++;
    }

    log_eventf(
        LOG_LEVEL_INFO,
        "migrate",
        "migrations complete (total=%zu, newly_applied=%zu)",
        file_count,
        applied_count
    );
    rc = 0;

unlock:
    (void)exec_simple(conn, ADVISORY_UNLOCK_SQL, "advisory unlock");
cleanup:
    PQfinish(conn);
    return rc;
}
