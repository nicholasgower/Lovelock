/* guide_seen.c - see guide_seen.h. */
#include "guide_seen.h"

#include <string.h>

static char g_text[GUIDE_SEEN_TEXT];
static int g_changed;

static int id_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_';
}

/* The id in g_text, or NULL. */
static char *find(const char *id, size_t n)
{
    for (char *p = g_text; *p; ) {
        size_t len = strcspn(p, ",");
        if (len == n && !memcmp(p, id, n)) return p;
        p += len;
        if (*p) p++;
    }
    return NULL;
}

static int add(const char *id, size_t n)
{
    size_t have = strlen(g_text);
    if (!n || find(id, n) || have + n + 2 > sizeof g_text) return 0;
    if (have) g_text[have++] = ',';
    memcpy(g_text + have, id, n);
    g_text[have + n] = '\0';
    return 1;
}

void guide_seen_load(const char *text)
{
    g_text[0] = '\0';
    g_changed = 0;
    while (text && *text) {
        size_t n = 0, len = strcspn(text, ",");
        while (n < len && id_char(text[n])) n++;
        if (n == len) add(text, n);
        text += len;
        if (*text) text++;
    }
}

const char *guide_seen_text(void) { return g_text; }

int guide_seen_has(const char *id) { return find(id, strlen(id)) != NULL; }

void guide_seen_set(const char *id, int on)
{
    size_t n = strlen(id);
    char *at = find(id, n);
    if ((at != NULL) == (on != 0)) return;
    if (on) {
        if (!add(id, n)) return;
    } else if (at[n]) {                         /* with the comma after it */
        memmove(at, at + n + 1, strlen(at + n + 1) + 1);
    } else {
        at[at > g_text ? -1 : 0] = '\0';
    }
    g_changed = 1;
}

int guide_seen_take_change(void)
{
    int changed = g_changed;
    g_changed = 0;
    return changed;
}
