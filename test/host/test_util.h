/* test_util.h — minimal test harness (no framework; AGENTS.md).
 *
 * One binary per test area; exit 77 is treated as SKIP by CTest (a skip is
 * not a pass).
 */
#ifndef PICO_OS9_TEST_UTIL_H
#define PICO_OS9_TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>

#define TEST_SKIP_CODE 77

static int test_failures __attribute__((unused)) = 0;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "%s:%d: FAIL %s\n    ", __FILE__, __LINE__,    \
                    #cond);                                                \
            fprintf(stderr, __VA_ARGS__);                                  \
            fputc('\n', stderr);                                           \
            if (++test_failures > 20) {                                    \
                fprintf(stderr, "too many failures, stopping\n");          \
                return 1;                                                  \
            }                                                              \
        }                                                                  \
    } while (0)

#define TEST_DONE()                                                        \
    do {                                                                   \
        if (test_failures) {                                               \
            fprintf(stderr, "%d failure(s)\n", test_failures);             \
            return 1;                                                      \
        }                                                                  \
        printf("ok\n");                                                    \
        return 0;                                                          \
    } while (0)

#endif /* PICO_OS9_TEST_UTIL_H */
