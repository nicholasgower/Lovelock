/* host_text.c - see host_text.h. */
#include "host_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

typedef struct Text { const char *key, *text; } Text;

/* The catalogs are C as well as text, so they need no files at run time. */
#define T(key, text) { key, text },
static const Text g_de[] = {
#include "lang/de.txt"
};
#undef T

typedef struct Catalog {
    const char *code;
    const Text *text;
    int count;
    const Text **sorted;        /* made when first used, never freed */
} Catalog;

static Catalog g_catalogs[] = {
    { "de", g_de, (int)(sizeof g_de / sizeof g_de[0]), NULL },
};
static Catalog g_file = { "file", NULL, 0, NULL };
static Catalog *g_now;          /* NULL: English */
static const char *g_missing;

static int by_key(const void *a, const void *b)
{
    return strcmp((*(const Text *const *)a)->key, (*(const Text *const *)b)->key);
}

static Catalog *ready(Catalog *c)
{
    if (c->sorted) return c;
    const Text **s = (const Text **)malloc((size_t)c->count * sizeof *s);
    if (!s) return NULL;
    for (int i = 0; i < c->count; i++) s[i] = &c->text[i];
    qsort(s, (size_t)c->count, sizeof *s, by_key);
    c->sorted = s;
    return c;
}

/* The next printf conversion from *p; its length, 0 at the end.  A space is a flag
 * too: "100 % der" has "% d".  *stray counts every other % sign. */
static size_t next_conversion(const char **p, const char **mark, int *stray)
{
    const char *s = *p;
    while ((s = strchr(s, '%')) != NULL) {
        size_t n = 1 + strspn(s + 1, " -+#0123456789.*hlzjt");
        if (s[n] && strchr("diouxXeEfgGcspn%", s[n])) {
            *mark = s;
            *p = s + n + 1;
            return n + 1;
        }
        ++*stray;
        s++;
    }
    *p += strlen(*p);
    return 0;
}

/* The next {name}. */
static size_t next_name(const char **p, const char **mark)
{
    const char *s = strchr(*p, '{'), *e = s ? strchr(s, '}') : NULL;
    if (!e) return 0;
    *mark = s;
    *p = e + 1;
    return (size_t)(e - s) + 1;
}

/* Conversions must be the same in the same order: printf takes its arguments in
 * order.  An English text such as "150% or more" cannot be a format; its translation
 * may have % signs, but no conversion.  Everywhere else each % must belong to a
 * conversion of the English text, because the caller may use the text as a format. */
int host_text_compatible(const char *english, const char *translation)
{
    const char *a = english, *b = translation, *ma = NULL, *mb = NULL;
    size_t na, nb;
    int same = 1, real = 0, plain = 0, found = 0, stray = 0;
    do {
        na = next_conversion(&a, &ma, &plain);
        nb = next_conversion(&b, &mb, &stray);
        if (na && memchr(ma, ' ', na)) plain++;
        else if (na) real++;
        found += nb != 0;
        if (na != nb || (na && memcmp(ma, mb, na))) same = 0;
    } while (na || nb);
    if (real) plain = 0;
    if (!same && !(plain && !found)) return 0;
    if (stray && !plain) return 0;

    /* Names may move around in a sentence. */
    int names = 0;
    for (a = english; (na = next_name(&a, &ma)) != 0; names++) {
        char name[64];
        if (na >= sizeof name) return 0;
        memcpy(name, ma, na);
        name[na] = '\0';
        if (!strstr(translation, name)) return 0;
    }
    for (b = translation; next_name(&b, &mb); names--) {}
    return names == 0;
}

const char *host_text(const char *key, const char *english)
{
    static int asked;
    if (!english) english = "";
    if (!asked) {
        const char *file = getenv("SIMEARTH_LANGUAGE_FILE");
        asked = 1;
        if (file && *file && host_text_load(file) < 0)
            fprintf(stderr, "[HOST] cannot read SIMEARTH_LANGUAGE_FILE '%s'\n", file);
    }
    if (!g_now || !key) return english;
    Text want = { key, NULL };
    const Text *w = &want;
    const Text **t = (const Text **)bsearch(&w, g_now->sorted, (size_t)g_now->count,
                                            sizeof *g_now->sorted, by_key);
    if (!t || !(*t)->text[0] || !host_text_compatible(english, (*t)->text)) {
        if (*english) g_missing = english;
        return english;
    }
    return (*t)->text;
}

const char *host_text_missing(void)
{
    const char *m = g_missing;
    g_missing = NULL;
    return m;
}

/* ---- choosing ------------------------------------------------------------ */

void host_text_system_language(char *out, size_t outsz)
{
    const char *test = getenv("SIMEARTH_SYSTEM_LANGUAGE");
    const char *headless = getenv("SIMEARTH_HEADLESS");
    char name[32] = "";
    if (test && *test) {
        snprintf(name, sizeof name, "%s", test);
    } else if (!headless || !*headless || !strcmp(headless, "0")) {
#ifdef _WIN32
        LCID id = MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT);
        if (!GetLocaleInfoA(id, LOCALE_SISO639LANGNAME, name, (int)sizeof name))
            name[0] = '\0';
#else
        static const char *const vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
        for (int i = 0; i < 3 && !name[0]; i++) {
            const char *v = getenv(vars[i]);
            if (v) snprintf(name, sizeof name, "%s", v);
        }
#endif
    }
    name[strcspn(name, "_-.@")] = '\0';         /* de_AT.UTF-8 */
    /* "C" and "POSIX" are not languages. */
    int known = name[0] >= 'a' && name[0] <= 'z';
    snprintf(out, outsz, "%s", known ? name : "en");
}

void host_text_set_language(const char *setting)
{
    char system[32];
    if (g_file.text) return;
    if (!setting) setting = "en";
    if (!strcmp(setting, "auto")) {
        host_text_system_language(system, sizeof system);
        setting = system;
    }
    Catalog *next = NULL;
    for (size_t i = 0; i < sizeof g_catalogs / sizeof g_catalogs[0]; i++)
        if (!strcmp(setting, g_catalogs[i].code)) next = ready(&g_catalogs[i]);
    g_now = next;
}

const char *host_text_language(void) { return g_now ? g_now->code : "en"; }

/* ---- catalog files ------------------------------------------------------- */

/* A string literal at *p, unescaped where it stands.  NULL if there is none. */
static char *quoted(char **p)
{
    char *s = *p + strspn(*p, " \t,");
    if (*s != '"') return NULL;
    char *out = ++s, *start = out;
    for (; *s != '"'; s++) {
        if (!*s || *s == '\n') return NULL;
        if (*s == '\\') {
            s++;
            if (*s == 'n') *out++ = '\n';
            else if (*s == '"' || *s == '\\') *out++ = *s;
            else return NULL;
        } else {
            *out++ = *s;
        }
    }
    *p = s + 1;
    *out = '\0';
    return start;
}

int host_text_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size = -1;
    if (f && !fseek(f, 0, SEEK_END)) size = ftell(f);
    char *data = size >= 0 && size < 4L << 20 ? (char *)malloc((size_t)size + 1) : NULL;
    int lines = 1, n = 0;
    if (data) {
        rewind(f);
        data[fread(data, 1, (size_t)size, f)] = '\0';
        for (const char *p = data; *p; p++) lines += *p == '\n';
    }
    if (f) fclose(f);
    Text *text = data ? (Text *)malloc((size_t)lines * sizeof *text) : NULL;
    if (!text) {
        free(data);
        return -1;
    }
    for (char *p = data, *end; p; p = end) {
        end = strchr(p, '\n');
        if (end) end++;
        if (strncmp(p, "T(", 2)) continue;      /* a comment */
        p += 2;
        char *key = quoted(&p), *value = key ? quoted(&p) : NULL;
        if (value) {
            text[n].key = key;
            text[n++].text = value;
        }
    }
    g_file.text = text;
    g_file.count = n;
    g_file.sorted = NULL;
    g_now = ready(&g_file);
    return n;
}

const char *host_text_field_note(const HwTextField *f)
{
    switch (f->note) {
        case HW_FIELD_NOTE_REJECTED:
            return f->ascii_only ?
                host_text("field.rejected_ascii",
                          "Left out characters this field cannot hold "
                          "(plain ASCII, one line)") :
                host_text("field.rejected",
                          "Left out line breaks or unsupported characters");
        case HW_FIELD_NOTE_FULL:
            return host_text("field.full", "Field is full; the rest was cut off");
        case HW_FIELD_NOTE_CLIP_EMPTY:
            return host_text("field.clip_empty", "No text on the clipboard");
        case HW_FIELD_NOTE_CLIP_FAILED:
            return host_text("field.clip_failed", "Clipboard is not available");
        default:
            return "";
    }
}
