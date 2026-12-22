/* win_args.c - see win_args.h. */
#include "win_args.h"

#include <stdlib.h>
#include <string.h>

char *host_quote_win_arg(const char *arg)
{
    char *out = (char *)malloc(strlen(arg) * 2 + 3);
    char *o = out;
    size_t slashes = 0;         /* backslashes just before this character */
    if (!out) return NULL;
    if (*arg && !strpbrk(arg, " \t\n\v\"")) return strcpy(out, arg);
    *o++ = '"';
    for (; *arg; arg++) {
        /* Backslashes are plain text unless a quote follows them; then each
         * needs another one, and so does the quote. */
        if (*arg == '"')
            for (size_t i = 0; i < slashes + 1; i++) *o++ = '\\';
        slashes = *arg == '\\' ? slashes + 1 : 0;
        *o++ = *arg;
    }
    while (slashes--) *o++ = '\\';      /* the closing quote follows */
    *o++ = '"';
    *o = '\0';
    return out;
}
