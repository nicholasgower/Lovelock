/*
 * host_test.h - check macros for tools/host_tests/<name>_test.c.
 *
 * Each test file is a standalone program: include this header, call CHECK(),
 * end main() with `return ht_finish("<name>");` and list the sources to link in
 * a "host-test-sources:" comment.  tools/host_ui_test.py finds, builds and runs
 * every *_test.c here, locally and in CI.
 */
#ifndef LOVELOCK_HOST_TEST_H
#define LOVELOCK_HOST_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ht_checks, ht_failures;

static void ht_check(int ok, const char *what, const char *file, int line)
{
    /* Runs in another language check the layout only (host_ui_test.py). */
    static int layout_only = -1;
    if (layout_only < 0) layout_only = getenv("LOVELOCK_LAYOUT_ONLY") != NULL;
    if (layout_only && !strstr(file, "layout_audit.h")) return;
    ht_checks++;
    if (ok) return;
    ht_failures++;
    printf("FAIL %s:%d: %s\n", file, line, what);
}

#define CHECK(cond) ht_check((cond) != 0, #cond, __FILE__, __LINE__)
/* Same, with a printf-style description of the case under test. */
#define CHECKF(cond, ...) do { \
        char ht_msg[256]; \
        snprintf(ht_msg, sizeof ht_msg, __VA_ARGS__); \
        ht_check((cond) != 0, ht_msg, __FILE__, __LINE__); \
    } while (0)

static int ht_finish(const char *name)
{
    if (ht_failures)
        printf("%s: FAILED %d/%d\n", name, ht_failures, ht_checks);
    else
        printf("%s: OK (%d checks)\n", name, ht_checks);
    return ht_failures ? 1 : 0;
}

#endif /* LOVELOCK_HOST_TEST_H */
