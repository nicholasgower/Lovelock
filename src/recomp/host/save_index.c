/* save_index.c - see save_index.h. */
#include "save_index.h"

#include "save_paths.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* The first line; a newer format gets another number. */
#define HEAD "lovelock-saves "
#define VERSION 1
#define INDEX_MAX (32u << 20)

/* SaveBackupWhy as text. */
static const char *const g_why[] = { "-", "save", "restore" };
#define WHYS (int)(sizeof g_why / sizeof g_why[0])

size_t save_archive_group_len(const char *name)
{
    static const char tail[] = "_dddddddd-dddddd-ddd-ddd";
    size_t len = strlen(name), n = sizeof tail - 1;
    if (len < 5 || strcmp(name + len - 4, ".pla")) return 0;
    len -= 4;
    /* The sequence number has a fourth digit from 1000 on. */
    for (int extra = 0; extra < 2; extra++) {
        if (len <= n + (size_t)extra) return 0;
        const char *s = name + len - n - extra;
        size_t i = 0;
        while (i < n && (tail[i] == 'd' ? isdigit((unsigned char)s[i]) != 0
                                        : s[i] == tail[i])) i++;
        if (i == n && (!extra || isdigit((unsigned char)s[n])))
            return (size_t)(s - name);
    }
    return 0;
}

static char *copy_text(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* ---- entries ------------------------------------------------------------ */

static void clear_entry(SaveIndexEntry *e)
{
    free(e->name);
    free(e->origin);
}

void save_index_free(SaveIndex *x)
{
    for (int i = 0; i < x->n; i++) clear_entry(&x->items[i]);
    free(x->items);
    x->items = NULL;
    x->n = 0;
}

const SaveIndexEntry *save_index_find(const SaveIndex *x, const char *name)
{
    for (int i = 0; i < x->n; i++)
        if (!strcmp(x->items[i].name, name)) return &x->items[i];
    return NULL;
}

int save_index_same(const SaveIndexEntry *e, const HostStat *st)
{
    /* FAT keeps dates to two seconds. */
    return e && st->kind == HOST_PATH_FILE && !st->is_link && st->size == e->size &&
           st->mtime - e->mtime <= 2 && e->mtime - st->mtime <= 2;
}

/* The last entry for a name wins.  Returns 0 if memory runs out. */
static int put_entry(SaveIndex *x, const char *name, const char *origin,
                     SaveBackupWhy why, int64_t mtime, uint64_t size)
{
    SaveIndexEntry e = { copy_text(name), copy_text(origin), why, mtime, size };
    if (!e.name || !e.origin) goto fail;
    for (int i = 0; i < x->n; i++)
        if (!strcmp(x->items[i].name, name)) {
            clear_entry(&x->items[i]);
            x->items[i] = e;
            return 1;
        }
    if (x->n % 64 == 0) {
        void *p = realloc(x->items, ((size_t)x->n + 64) * sizeof *x->items);
        if (!p) goto fail;
        x->items = (SaveIndexEntry *)p;
    }
    x->items[x->n++] = e;
    return 1;
fail:
    clear_entry(&e);
    return 0;
}

/* ---- text --------------------------------------------------------------- */

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* "%0A" in an origin stands for a control character or "%". */
static int decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        if (*s != '%') { *out++ = *s; continue; }
        int hi = hex(s[1]), lo = hi < 0 ? -1 : hex(s[2]);
        if (lo < 0 || !(hi | lo)) return 0;
        *out++ = (char)(hi << 4 | lo);
        s += 2;
    }
    *out = 0;
    return 1;
}

/* A whole number, then the character end. */
static int number(char **p, char end, uint64_t *v)
{
    char *s = *p;
    int digits = 0;
    for (*v = 0; isdigit((unsigned char)*s) && digits < 18; s++, digits++)
        *v = *v * 10 + (uint64_t)(*s - '0');
    if (!digits || *s != end) return 0;
    *p = s + 1;
    return 1;
}

/* "<mtime> <size> <why> <name> <origin>".  Returns 0 if memory runs out. */
static int parse_line(SaveIndex *x, char *line)
{
    uint64_t mtime, size;
    if (!number(&line, ' ', &mtime) || !number(&line, ' ', &size)) return 1;
    char *name = strchr(line, ' ');
    if (!name) return 1;
    *name++ = 0;
    int why = WHYS;
    while (why-- > 0 && strcmp(line, g_why[why])) { }
    if (why < 0) return 1;
    line = name;
    char *origin = strchr(line, ' ');
    if (!origin) return 1;
    *origin++ = 0;
    /* A name that Lovelock gives has no separator, so it stays in the folder. */
    if (!save_archive_group_len(line) || strpbrk(line, "/\\:") ||
        strlen(origin) >= HOST_PATH_MAX || !decode(origin)) return 1;
    return put_entry(x, line, origin, (SaveBackupWhy)why, (int64_t)mtime, size);
}

static int index_path(const char *dir, char *out, size_t n)
{
    int len = snprintf(out, n, "%s/%s", dir, SAVE_INDEX_NAME);
    return len > 0 && (size_t)len < n;
}

int save_index_read(const char *dir, SaveIndex *out)
{
    char path[HOST_PATH_MAX];
    HostStat st;
    memset(out, 0, sizeof *out);
    if (!index_path(dir, path, sizeof path)) return 0;
    if (!host_stat(path, &st)) return errno == ENOENT || errno == ENOTDIR;
    if (st.kind != HOST_PATH_FILE || st.size > INDEX_MAX) return 0;
    FILE *f = host_fopen_wait(path, "rb");
    if (!f) return 0;
    char *text = (char *)malloc((size_t)st.size + 1);
    size_t n = text ? fread(text, 1, (size_t)st.size, f) : 0;
    int ok = text && n == st.size && !ferror(f);
    fclose(f);
    if (ok) {
        text[n] = 0;
        char *line = text;
        int first = 1;
        /* A last line without its end was cut off. */
        for (char *end; ok && (end = strchr(line, '\n')) != NULL; line = end + 1) {
            *end = 0;
            if (!first) {
                ok = parse_line(out, line);
                continue;
            }
            first = 0;
            /* Anything else is damaged: start again with an empty one. */
            if (strncmp(line, HEAD, sizeof HEAD - 1)) break;
            long version = strtol(line + sizeof HEAD - 1, NULL, 10);
            if (version > VERSION) ok = 0;
            if (version != VERSION) break;
        }
    }
    free(text);
    if (!ok) save_index_free(out);
    return ok;
}

static int write_index(const char *dir, const SaveIndex *x)
{
    char path[HOST_PATH_MAX], temp[HOST_PATH_MAX];
    if (!index_path(dir, path, sizeof path) ||
        !save_temp_name(path, temp, sizeof temp)) {
        errno = ENAMETOOLONG;
        return 0;
    }
    FILE *f = host_fopen_new(temp);
    if (!f) return 0;
    fprintf(f, HEAD "%d\n", VERSION);
    for (int i = 0; i < x->n; i++) {
        const SaveIndexEntry *e = &x->items[i];
        fprintf(f, "%lld %llu %s %s ", (long long)e->mtime,
                (unsigned long long)e->size, g_why[e->why], e->name);
        for (const unsigned char *s = (const unsigned char *)e->origin; *s; s++)
            if (*s < 0x20 || *s == '%') fprintf(f, "%%%02X", *s);
            else fputc(*s, f);
        fputc('\n', f);
    }
    int ok = !ferror(f) && host_fsync(f);
    int e = errno;
    if (fclose(f) != 0 && ok) { ok = 0; e = errno; }
    if (ok && !(ok = host_replace(temp, path))) e = errno;
    if (!ok) (void)host_remove(temp);
    errno = e;
    return ok;
}

/* ---- changes ------------------------------------------------------------ */

static void (*g_on_add)(const char *path, SaveBackupWhy why);

void save_index_on_add(void (*fn)(const char *path, SaveBackupWhy why)) { g_on_add = fn; }

int save_index_add(const char *path, const char *origin, SaveBackupWhy why)
{
    if (g_on_add) g_on_add(path, why);
    char dir[HOST_PATH_MAX];
    SaveIndex x;
    HostStat st;
    memset(&x, 0, sizeof x);
    errno = 0;
    int ok = host_path_dir(path, dir, sizeof dir) && host_stat(path, &st) &&
             save_index_read(dir, &x) &&
             put_entry(&x, host_path_base(path), origin, why, st.mtime, st.size) &&
             write_index(dir, &x);
    if (!ok)
        fprintf(stderr, "[SAVE] '%s' is not in the index (%s), so it will not be "
                "removed automatically\n", path, errno ? strerror(errno) : "unusable");
    save_index_free(&x);
    return ok;
}

int save_index_tidy(const char *dir)
{
    char path[HOST_PATH_MAX];
    SaveIndex x;
    if (!save_index_read(dir, &x)) return 0;
    int n = 0, ok = 1;
    for (int i = 0; i < x.n; i++) {
        int len = snprintf(path, sizeof path, "%s/%s", dir, x.items[i].name);
        if (len > 0 && (size_t)len < sizeof path &&
            host_path_kind(path) == HOST_PATH_ABSENT) clear_entry(&x.items[i]);
        else x.items[n++] = x.items[i];
    }
    if (n != x.n) {
        x.n = n;
        ok = write_index(dir, &x);
    }
    save_index_free(&x);
    return ok;
}
