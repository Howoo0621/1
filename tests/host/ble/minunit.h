#pragma once
/*
 * Minimal header-only unit-test helper for native (host) tests.
 * Each test executable includes this once and defines its own main().
 */
#include <stdio.h>

static int mu_checks = 0;
static int mu_failures = 0;

/** Record one assertion; print a diagnostic and count a failure when it fails. */
#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        mu_checks++;                                                         \
        if (!(cond)) {                                                       \
            mu_failures++;                                                   \
            printf("    [FAIL] %s  (%s:%d)\n", (msg), __FILE__, __LINE__);   \
        }                                                                    \
    } while (0)

/** Run a test function, printing its name first. */
#define RUN(test)                                                            \
    do {                                                                     \
        printf("  RUN  %s\n", #test);                                        \
        test();                                                              \
    } while (0)

/** Print the summary and return a process exit code (0 = all passed). */
#define SUMMARY()                                                            \
    (printf("\n%d checks, %d failed\n", mu_checks, mu_failures),             \
     mu_failures ? 1 : 0)
