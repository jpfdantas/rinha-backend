#ifndef RINHA_TEST_HARNESS_H
#define RINHA_TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "  FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_EQ_INT(expected, actual)                                            \
    do {                                                                           \
        long long _exp = (long long)(expected);                                    \
        long long _act = (long long)(actual);                                      \
        if (_exp != _act) {                                                        \
            fprintf(stderr, "  FAIL %s:%d: expected %lld, got %lld\n",             \
                    __FILE__, __LINE__, _exp, _act);                               \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_EQ_SIZE(expected, actual)                                           \
    do {                                                                           \
        size_t _exp = (size_t)(expected);                                          \
        size_t _act = (size_t)(actual);                                            \
        if (_exp != _act) {                                                        \
            fprintf(stderr, "  FAIL %s:%d: expected %zu, got %zu\n",               \
                    __FILE__, __LINE__, _exp, _act);                               \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_STR_EQ(expected, actual)                                            \
    do {                                                                           \
        const char *_exp = (expected);                                             \
        const char *_act = (actual);                                               \
        if (_act == nullptr || strcmp(_exp, _act) != 0) {                          \
            fprintf(stderr, "  FAIL %s:%d: expected \"%s\", got \"%s\"\n",         \
                    __FILE__, __LINE__, _exp, _act != nullptr ? _act : "(null)");  \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define RUN_TEST(fn)                                                               \
    do {                                                                           \
        int _before = g_tests_failed;                                              \
        g_tests_run++;                                                             \
        fn();                                                                      \
        if (g_tests_failed == _before) {                                           \
            printf("  PASS %s\n", #fn);                                            \
        }                                                                          \
    } while (0)

#define TEST_SUMMARY()                                                             \
    do {                                                                           \
        printf("Ran %d test(s), %d failure(s).\n", g_tests_run, g_tests_failed);   \
        return g_tests_failed == 0 ? 0 : 1;                                        \
    } while (0)

#endif
