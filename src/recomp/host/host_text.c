/* host_text.c - pass-through host UI string lookup.  See host_text.h. */
#include "host_text.h"

const char *host_text(const char *key, const char *english)
{
    (void)key;
    return english ? english : "";
}
