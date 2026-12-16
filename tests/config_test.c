#include "src/config.h"
#include "src/migrate.h"
#include "tests/test_harness.h"

#include <stdlib.h>
#include <unistd.h>

static void clear_test_env(void) {
    unsetenv("PORT");
    unsetenv("DB_URL");
    unsetenv("DB_POOL_SIZE");
    unsetenv("MAX_CONNS");
    unsetenv("IDLE_TIMEOUT_SEC");
    unsetenv("REQUEST_TIMEOUT_MS");
    unsetenv("SHUTDOWN_TIMEOUT_MS");
    unsetenv("LOG_LEVEL");
    unsetenv("LOG_FORMAT");
    unsetenv("MIGRATIONS_DIR");
}

static void test_requires_db_url(void) {
    clear_test_env();
    app_config_t cfg = {};
    ASSERT_FALSE(config_load(&cfg));

    setenv("DB_URL", "", 1);
    ASSERT_FALSE(config_load(&cfg));
}

static void test_defaults_and_overrides(void) {
    clear_test_env();
    setenv("DB_URL", "postgresql://user:secret@db.internal:5432/app", 1);

    app_config_t cfg = {};
    ASSERT_TRUE(config_load(&cfg));
    ASSERT_EQ_INT(RINHA_DEFAULT_PORT, cfg.port);
    ASSERT_EQ_SIZE(RINHA_DEFAULT_DB_POOL_SIZE, cfg.db_pool_size);
    ASSERT_EQ_SIZE(RINHA_DEFAULT_MAX_CONNS, cfg.max_conns);
    ASSERT_EQ_INT(RINHA_DEFAULT_IDLE_TIMEOUT_SEC, cfg.idle_timeout_sec);
    ASSERT_EQ_INT(RINHA_DEFAULT_REQUEST_TIMEOUT_MS, cfg.request_timeout_ms);
    ASSERT_EQ_INT(RINHA_DEFAULT_SHUTDOWN_TIMEOUT_MS, cfg.shutdown_timeout_ms);
    ASSERT_EQ_INT(LOG_LEVEL_INFO, cfg.log_level);
    ASSERT_EQ_INT(LOG_FORMAT_JSON, cfg.log_format);
    ASSERT_STR_EQ("postgresql://user:secret@db.internal:5432/app", cfg.db_url);

    setenv("PORT", "9000", 1);
    setenv("SHUTDOWN_TIMEOUT_MS", "2500", 1);
    setenv("LOG_LEVEL", "warn", 1);
    setenv("LOG_FORMAT", "text", 1);
    setenv("MIGRATIONS_DIR", "/tmp/custom-migrations", 1);

    ASSERT_TRUE(config_load(&cfg));
    ASSERT_EQ_INT(9000, cfg.port);
    ASSERT_EQ_INT(2500, cfg.shutdown_timeout_ms);
    ASSERT_EQ_INT(LOG_LEVEL_WARN, cfg.log_level);
    ASSERT_EQ_INT(LOG_FORMAT_TEXT, cfg.log_format);
    ASSERT_STR_EQ("/tmp/custom-migrations", cfg.migrations_dir);
}

static void test_rejects_invalid_values(void) {
    clear_test_env();
    setenv("DB_URL", "postgresql://u:p@localhost:5432/db", 1);

    app_config_t cfg = {};
    setenv("PORT", "0", 1);
    ASSERT_FALSE(config_load(&cfg));

    setenv("PORT", "-1", 1);
    ASSERT_FALSE(config_load(&cfg));

    setenv("PORT", "8080", 1);
    setenv("SHUTDOWN_TIMEOUT_MS", "50", 1);
    ASSERT_FALSE(config_load(&cfg));

    setenv("SHUTDOWN_TIMEOUT_MS", "5000", 1);
    setenv("LOG_LEVEL", "verbose", 1);
    ASSERT_FALSE(config_load(&cfg));

    setenv("LOG_LEVEL", "info", 1);
    setenv("LOG_FORMAT", "xml", 1);
    ASSERT_FALSE(config_load(&cfg));
}

static void test_migration_file_discovery_sorted(void) {
    char tmpl[] = "/tmp/rinha_mig_XXXXXX";
    char *dir = mkdtemp(tmpl);
    ASSERT_TRUE(dir != nullptr);

    char p1[256];
    char p2[256];
    char p3[256];
    snprintf(p1, sizeof(p1), "%s/002_second.sql", dir);
    snprintf(p2, sizeof(p2), "%s/001_first.sql", dir);
    snprintf(p3, sizeof(p3), "%s/notes.txt", dir);

    FILE *f = fopen(p1, "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    f = fopen(p2, "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    f = fopen(p3, "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);

    migration_file_t files[8];
    size_t count = 0;
    ASSERT_TRUE(migrate_list_files(dir, files, 8, &count));
    ASSERT_EQ_SIZE(2, count);
    ASSERT_STR_EQ("001_first.sql", files[0].name);
    ASSERT_STR_EQ("002_second.sql", files[1].name);

    unlink(p1);
    unlink(p2);
    unlink(p3);
    rmdir(dir);
}

int main(void) {
    RUN_TEST(test_requires_db_url);
    RUN_TEST(test_defaults_and_overrides);
    RUN_TEST(test_rejects_invalid_values);
    RUN_TEST(test_migration_file_discovery_sorted);
    TEST_SUMMARY();
}
