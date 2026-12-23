/* Minimal assertion helpers for host unit tests (no external framework). */
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int giii_test_failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            giii_test_failures++;                                                                  \
        }                                                                                          \
    } while (0)

#define CHECK_CONTAINS(haystack, needle)                                                           \
    do {                                                                                           \
        if (strstr((haystack), (needle)) == NULL) {                                                \
            (void)fprintf(stderr, "%s:%d: expected \"%s\" in \"%s\"\n", __FILE__, __LINE__,        \
                          (needle), (haystack));                                                   \
            giii_test_failures++;                                                                  \
        }                                                                                          \
    } while (0)

#define RUN(test)                                                                                  \
    do {                                                                                           \
        (void)fprintf(stderr, "-- %s\n", #test);                                                   \
        test();                                                                                    \
    } while (0)

#define TEST_EXIT() return giii_test_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE
