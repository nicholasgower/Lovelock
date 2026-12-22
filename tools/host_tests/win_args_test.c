/*
 * win_args_test.c - quoting of Windows command line arguments.
 *
 * host-test-sources: src/recomp/host/win_args.c
 */
#include "host_test.h"
#include "recomp/host/win_args.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#endif

static const struct { const char *arg, *quoted; } g_case[] = {
    { "plain", "plain" },
    { "C:\\dir\\", "C:\\dir\\" },
    { "", "\"\"" },
    { "a b", "\"a b\"" },
    { "a\tb", "\"a\tb\"" },
    { "C:\\my dir\\", "\"C:\\my dir\\\\\"" },
    { "C:\\my dir\\\\", "\"C:\\my dir\\\\\\\\\"" },
    { "\\\\srv\\my share\\x", "\"\\\\srv\\my share\\x\"" },
    { "say \"hi\"", "\"say \\\"hi\\\"\"" },
    { "a\\\"b", "\"a\\\\\\\"b\"" },
    { "\"", "\"\\\"\"" },
    { "--data-dir=C:\\a b\\", "\"--data-dir=C:\\a b\\\\\"" },
};
enum { CASES = sizeof g_case / sizeof g_case[0] };

int main(int argc, char **argv)
{
    char *args[CASES + 3];
    if (argc > 1) {             /* the child: did every argument arrive? */
        for (int i = 0; i < CASES; i++)
            if (argc != CASES + 2 || strcmp(argv[i + 2], g_case[i].arg) != 0)
                return i + 1;
        return 0;
    }
    args[0] = (char *)"win_args_test";
    args[1] = (char *)"child";
    for (int i = 0; i < CASES; i++) {
        args[i + 2] = host_quote_win_arg(g_case[i].arg);
        CHECKF(args[i + 2] && strcmp(args[i + 2], g_case[i].quoted) == 0,
               "case %d gives %s", i, args[i + 2]);
    }
    args[CASES + 2] = NULL;
#ifdef _WIN32
    CHECK(_spawnv(_P_WAIT, argv[0], (const char *const *)args) == 0);
#endif
    for (int i = 0; i < CASES; i++) free(args[i + 2]);
    return ht_finish("win_args");
}
