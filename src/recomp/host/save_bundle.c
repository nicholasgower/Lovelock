/* save_bundle.c - see save_bundle.h and docs/SAVE_BUNDLES.md. */
#include "save_bundle.h"

#include "host_path.h"
#include "host_text.h"
#include "host_widgets.h"       /* UTF-8 */
#include "save_backup.h"
#include "save_import.h"
#include "save_paths.h"
#include "save_txn.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LIST_NAME   "lovelock-bundle.txt"
#define LIST_TITLE  "Lovelock planet bundle"
#define LIST_MAX    (64 + SAVE_BUNDLE_MAX * (SAVE_BUNDLE_NAME + 24))
#define LAST_TIME   253402300799ll      /* the year 9999 */
#define ENTRY_NAME  (SAVE_BUNDLE_NAME + 8)

#define LOCAL_SIZE   30
#define CENTRAL_SIZE 46
#define END_SIZE     22
#define ZIP_UTF8     0x0800u

static const char *const g_folder[SAVE_BUNDLE_KINDS] = { "planets/", "backups/" };

SaveBundle *save_bundle_new(void) { return (SaveBundle *)calloc(1, sizeof(SaveBundle)); }

void save_bundle_free(SaveBundle *b)
{
    if (!b) return;
    for (int i = 0; i < b->count; i++) free(b->item[i].data);
    free(b->item);
    free(b);
}

void save_bundle_drop_last(SaveBundle *b)
{
    if (b->count) free(b->item[--b->count].data);
}

/* ---- names --------------------------------------------------------------- */

static int same_name(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) a++, b++;
    return *a == *b;
}

static int ends_pla(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && same_name(name + n - 4, ".pla");
}

/* Safe to create on every system, and unchanged by save_name_clean(). */
static int good_name(const char *name)
{
    char clean[SAVE_BUNDLE_NAME + 8];
    uint32_t cp;
    if (strlen(name) >= SAVE_BUNDLE_NAME || !ends_pla(name)) return 0;
    save_name_clean(name, clean, sizeof clean);
    if (strcmp(clean, name)) return 0;
    for (const char *s = name; (cp = hw_utf8_next(&s)) != 0; )
        if (cp == 0xFFFD || (cp >= 0x80 && cp < 0xA0)) return 0;
    return 1;
}

static int taken_in_bundle(const SaveBundle *b, SaveBundleKind kind, const char *name)
{
    for (int i = 0; i < b->count; i++)
        if (b->item[i].kind == kind && same_name(b->item[i].name, name)) return 1;
    return 0;
}

/* "Earth (2).pla".  A long name is shortened to make room. */
static void numbered(const char *name, int number, char *out, size_t n)
{
    char stem[SAVE_BUNDLE_NAME], cut[SAVE_BUNDLE_NAME - 11];
    snprintf(stem, sizeof stem, "%s", name);
    if (ends_pla(stem)) stem[strlen(stem) - 4] = 0;
    save_name_clean(stem, cut, sizeof cut);
    snprintf(out, n, "%.89s (%u).pla", cut, (unsigned)number % 10000u);
}

/* Text from a bundle for a message: short, and nothing that is not a character. */
static const char *shown(const char *text)
{
    static char out[64];
    size_t n = 0;
    uint32_t cp;
    while ((cp = hw_utf8_next(&text)) != 0) {
        if (n > 48) { snprintf(out + n, sizeof out - n, "..."); return out; }
        if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp == 0xFFFD) cp = '?';
        n += (size_t)hw_utf8_encode(cp, out + n, sizeof out - n);
    }
    out[n] = 0;
    return out;
}

/* ---- the ZIP parts ------------------------------------------------------- */

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint8_t *put(uint8_t *p, uint32_t v, int bytes)
{
    while (bytes--) { *p++ = (uint8_t)v; v >>= 8; }
    return p;
}

static uint32_t get(const uint8_t *p, int bytes)
{
    uint32_t v = 0;
    while (bytes--) v = v << 8 | p[bytes];
    return v;
}

/* For other ZIP programs; Lovelock takes the time from the list.  In UTC, so that
 * the same files always give the same bundle. */
static uint32_t dos_time(int64_t when)
{
    time_t t = (time_t)when;
    struct tm *u = gmtime(&t);
    if (!u || u->tm_year < 80 || u->tm_year > 207) return 0x00210000u;  /* 1980 */
    return (uint32_t)(u->tm_year - 80) << 25 | (uint32_t)(u->tm_mon + 1) << 21 |
           (uint32_t)u->tm_mday << 16 | (uint32_t)u->tm_hour << 11 |
           (uint32_t)u->tm_min << 5 | (uint32_t)(u->tm_sec > 59 ? 29 : u->tm_sec / 2);
}

typedef struct Entry {
    char name[ENTRY_NAME];
    uint32_t crc, size, stamp, offset;
} Entry;

static uint8_t *put_common(uint8_t *p, const Entry *e)
{
    p = put(p, 20, 2);              /* needs ZIP 2.0 */
    p = put(p, ZIP_UTF8, 2);
    p = put(p, 0, 2);               /* stored, not compressed */
    p = put(p, e->stamp, 4);
    p = put(p, e->crc, 4);
    p = put(p, e->size, 4);
    p = put(p, e->size, 4);
    p = put(p, (uint32_t)strlen(e->name), 2);
    return put(p, 0, 2);            /* no extra field */
}

static size_t put_local(uint8_t *out, const Entry *e)
{
    uint8_t *p = put_common(put(out, 0x04034B50u, 4), e);
    memcpy(p, e->name, strlen(e->name));
    return LOCAL_SIZE + strlen(e->name);
}

static size_t put_central(uint8_t *out, const Entry *e)
{
    uint8_t *p = put(out, 0x02014B50u, 4);
    p = put_common(put(p, 20, 2), e);
    p = put(p, 0, 4);               /* no comment, disk 0 */
    p = put(p, 0, 2);
    p = put(p, 0, 4);               /* an ordinary file, never a link */
    p = put(p, e->offset, 4);
    memcpy(p, e->name, strlen(e->name));
    return CENTRAL_SIZE + strlen(e->name);
}

/* The directory at the end of the file.  Returns its size. */
static size_t put_end(uint8_t *out, const Entry *e, int n, uint32_t at)
{
    uint8_t *p = out;
    for (int i = 0; i < n; i++) p += put_central(p, &e[i]);
    uint32_t size = (uint32_t)(p - out);
    p = put(p, 0x06054B50u, 4);
    p = put(p, 0, 4);
    p = put(p, (uint32_t)n, 2);
    p = put(p, (uint32_t)n, 2);
    p = put(p, size, 4);
    p = put(p, at, 4);
    p = put(p, 0, 2);
    return (size_t)(p - out);
}

#define END_MAX(n) ((size_t)(n) * (CENTRAL_SIZE + ENTRY_NAME) + END_SIZE)

/* ---- export -------------------------------------------------------------- */

static int problem(char *err, size_t n, const char *text)
{
    snprintf(err, n, "%s", text);
    return 0;
}

static SaveBundleItem *append(SaveBundle *b)
{
    SaveBundleItem *p = (SaveBundleItem *)realloc(b->item,
                                                  (size_t)(b->count + 1) * sizeof *p);
    if (!p) return NULL;
    b->item = p;
    memset(&p[b->count], 0, sizeof *p);
    return &p[b->count++];
}

/* Fills in what the file says about itself.  Returns 0 if the game cannot load it. */
static int take_data(SaveBundleItem *it, uint8_t *data, size_t size, unsigned *errors)
{
    PlaMeta meta;
    *errors = size == PLA_FILE_SIZE ? pla_load_check(data, size, &meta) : PLA_ERR_SIZE;
    if (*errors) return 0;
    hw_cp437_to_utf8(meta.name, it->planet, sizeof it->planet);
    it->data = data;
    return 1;
}

int save_bundle_add(SaveBundle *b, SaveBundleKind kind, const char *path,
                    char *err, size_t err_n)
{
    HostStat st;
    unsigned errors = 0;
    size_t size = 0;
    const char *base = host_path_base(path);
    char name[SAVE_BUNDLE_NAME], why[200] = "";
    uint8_t *data = NULL;
    if (b->count >= SAVE_BUNDLE_MAX) {
        snprintf(err, err_n, host_text("bundle.too_many",
                 "A bundle holds at most %d files."), SAVE_BUNDLE_MAX);
        return 0;
    }
    if (!host_stat(path, &st) || st.kind != HOST_PATH_FILE)
        snprintf(why, sizeof why, "%s", host_text("bundle.no_file",
                 "There is no such planet file."));
    else if (st.online_only)
        snprintf(why, sizeof why, "%s", host_text("bundle.online",
                 "This file is stored online only.  Open it once to download it."));
    else if (!(data = pla_file_read(path, &size)))
        snprintf(why, sizeof why, "%s", strerror(errno));
    SaveBundleItem *it = why[0] ? NULL : append(b);
    if (!it && !why[0])
        snprintf(why, sizeof why, "%s", host_text("bundle.memory", "Out of memory."));
    if (it && !take_data(it, data, size, &errors)) {
        b->count--;
        snprintf(why, sizeof why, "%s", pla_load_error_text(errors));
    }
    if (why[0]) {
        free(data);
        snprintf(err, err_n, "%s: %s", shown(base), why);
        return 0;
    }
    b->count--;                         /* not a duplicate of itself */
    snprintf(name, sizeof name, "%s", base);
    if (!good_name(base)) {
        char stem[SAVE_BUNDLE_NAME], cut[SAVE_BUNDLE_NAME - 4];
        snprintf(stem, sizeof stem, "%s", base);
        if (ends_pla(stem)) stem[strlen(stem) - 4] = 0;
        save_name_clean(stem, cut, sizeof cut);
        snprintf(name, sizeof name, "%s.pla", cut);
        if (!good_name(name)) snprintf(name, sizeof name, "Planet.pla");
    }
    snprintf(it->name, sizeof it->name, "%s", name);
    for (int i = 2; taken_in_bundle(b, kind, it->name); i++)
        numbered(name, i, it->name, sizeof it->name);
    b->count++;
    it->kind = kind;
    it->time = st.mtime < 0 ? 0 : st.mtime > LAST_TIME ? LAST_TIME : st.mtime;
    return 1;
}

typedef struct Names {
    char **name;
    int count, failed;
} Names;

static int collect(void *user, const char *name)
{
    Names *l = (Names *)user;
    if (!ends_pla(name)) return 0;
    size_t len = strlen(name) + 1;
    char *copy = (char *)malloc(len);
    char **more = copy ? (char **)realloc(l->name, (size_t)(l->count + 1) *
                                                   sizeof *more) : NULL;
    if (!more) { free(copy); l->failed = 1; return 1; }
    memcpy(copy, name, len);
    l->name = more;
    l->name[l->count++] = copy;
    return 0;
}

static int by_name(const void *a, const void *b)
{
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    for (const char *p = x, *q = y; ; p++, q++) {
        int d = tolower((unsigned char)*p) - tolower((unsigned char)*q);
        if (d) return d;
        if (!*p) return strcmp(x, y);
    }
}

static int folder_of(SaveBundleKind kind, char *out, size_t n)
{
    return save_dir_path(kind == SAVE_BUNDLE_BACKUP ? SAVE_DIR_BACKUPS :
                                                      SAVE_DIR_PLAYER, out, n);
}

int save_bundle_add_folder(SaveBundle *b, SaveBundleKind kind, char *err, size_t err_n)
{
    static char dir[HOST_PATH_MAX], path[HOST_PATH_MAX];
    char why[400];
    Names l = { NULL, 0, 0 };
    int bad = 0;
    if (err_n) err[0] = 0;
    if (!folder_of(kind, dir, sizeof dir)) return 0;
    (void)host_list_dir(dir, collect, &l);
    if (l.count) qsort(l.name, (size_t)l.count, sizeof *l.name, by_name);
    for (int i = 0; i < l.count; i++) {
        int ok = snprintf(path, sizeof path, "%s/%s", dir, l.name[i]) <
                 (int)sizeof path;
        if (ok && host_path_kind(path) == HOST_PATH_DIR) { free(l.name[i]); continue; }
        if (!ok) snprintf(why, sizeof why, "%s: %s", shown(l.name[i]), strerror(ENAMETOOLONG));
        if (!ok || !save_bundle_add(b, kind, path, why, sizeof why)) {
            if (!bad++) snprintf(err, err_n, "%s", why);
        }
        free(l.name[i]);
    }
    free(l.name);
    if (l.failed && !bad++)
        snprintf(err, err_n, "%s", host_text("bundle.memory", "Out of memory."));
    return bad;
}

static int put_file(FILE *f, const Entry *e, const void *data)
{
    uint8_t head[LOCAL_SIZE + ENTRY_NAME];
    size_t n = put_local(head, e);
    return fwrite(head, 1, n, f) == n && fwrite(data, 1, e->size, f) == e->size;
}

static int write_all(FILE *f, const SaveBundle *b, int count)
{
    char *list = (char *)malloc(LIST_MAX);
    Entry *e = (Entry *)calloc((size_t)count + 1, sizeof *e);
    uint8_t *end = (uint8_t *)malloc(END_MAX(count + 1));
    int ok = list && e && end, n = 0;
    if (ok) {
        int len = snprintf(list, LIST_MAX, LIST_TITLE "\nversion %d\nfiles %d\n",
                           SAVE_BUNDLE_VERSION, count);
        for (int i = 0; i < b->count; i++)
            if (!b->item[i].skip)
                len += snprintf(list + len, LIST_MAX - (size_t)len, "%lld %s%s\n",
                                (long long)b->item[i].time, g_folder[b->item[i].kind],
                                b->item[i].name);
        snprintf(e[0].name, sizeof e[0].name, "%s", LIST_NAME);
        e[0].size = (uint32_t)len;
        e[0].crc = crc32_of((const uint8_t *)list, (size_t)len);
        e[0].stamp = dos_time(0);
        ok = put_file(f, &e[0], list);
        uint32_t at = LOCAL_SIZE + (uint32_t)strlen(LIST_NAME) + e[0].size;
        for (int i = 0; ok && i < b->count; i++) {
            const SaveBundleItem *it = &b->item[i];
            if (it->skip) continue;
            Entry *x = &e[++n];
            snprintf(x->name, sizeof x->name, "%s%s", g_folder[it->kind], it->name);
            x->size = PLA_FILE_SIZE;
            x->crc = crc32_of(it->data, PLA_FILE_SIZE);
            x->stamp = dos_time(it->time);
            x->offset = at;
            ok = put_file(f, x, it->data);
            at += LOCAL_SIZE + (uint32_t)strlen(x->name) + x->size;
        }
        size_t size = ok ? put_end(end, e, count + 1, at) : 0;
        ok = ok && fwrite(end, 1, size, f) == size;
    }
    free(list);
    free(e);
    free(end);
    return ok;
}

int save_bundle_write(const SaveBundle *b, const char *dest, const char *game_dir,
                      int replace, char *err, size_t err_n)
{
    char temp[HOST_PATH_MAX], full[HOST_PATH_MAX];
    int count = 0;
    for (int i = 0; i < b->count; i++) count += !b->item[i].skip;
    if (!count)
        return problem(err, err_n, host_text("bundle.nothing", "No planet is chosen."));
    /* A full path, because a plain name is allowed even in the game folder. */
    if (!host_path_abs(dest, full, sizeof full))
        return problem(err, err_n, strerror(errno));
    if (!save_path_check(full, game_dir, err, err_n)) return 0;
    HostPathKind kind = host_path_kind(full);
    if (kind == HOST_PATH_DIR || (kind != HOST_PATH_ABSENT && !replace))
        return problem(err, err_n, host_text("bundle.exists",
                       "There is already a file with this name."));
    FILE *f = save_temp_name(full, temp, sizeof temp) ? host_fopen_new(temp) : NULL;
    if (!f) return problem(err, err_n, strerror(errno));
    errno = 0;
    int ok = write_all(f, b, count) && host_fsync(f), e = errno;
    if (fclose(f) != 0 && ok) { ok = 0; e = errno; }
    if (ok) {
        ok = replace ? host_replace(temp, full) : host_rename_new(temp, full);
        e = errno;
    }
    if (!ok) (void)host_remove(temp);
    return ok ? 1 : problem(err, err_n, strerror(e ? e : EIO));
}

/* ---- reading ------------------------------------------------------------- */

typedef struct Reader {
    FILE *f;
    char *err;
    size_t err_n;
    int io;                             /* cut short or not readable */
} Reader;

static int bytes(Reader *r, void *out, size_t n)
{
    if (fread(out, 1, n, r->f) == n) return 1;
    r->io = 1;
    if (ferror(r->f))
        snprintf(r->err, r->err_n, host_text("bundle.read",
                 "The bundle cannot be read: %s"), strerror(errno));
    else
        problem(r->err, r->err_n, host_text("bundle.short",
                "The bundle is incomplete.  Copy or download it again."));
    return 0;
}

static int refuse(Reader *r, const char *name, const char *text)
{
    snprintf(r->err, r->err_n, "%s: %s", shown(name), text);
    return 0;
}

/* The header of the next file, which has to be NAME.  max is its largest size. */
static int read_head(Reader *r, const char *name, uint32_t max, Entry *e)
{
    uint8_t h[LOCAL_SIZE], want[LOCAL_SIZE + ENTRY_NAME];
    char got[ENTRY_NAME];
    if (!bytes(r, h, sizeof h)) return 0;
    uint32_t flags = get(h + 6, 2), len = get(h + 26, 2);
    if (get(h, 4) != 0x04034B50u)
        return refuse(r, name, host_text("bundle.no_head", "This file is missing in the "
                                         "bundle."));
    if (len != strlen(name) || len >= sizeof got || !bytes(r, got, len) ||
        memcmp(got, name, len)) {
        if (r->io) return 0;
        return refuse(r, name, host_text("bundle.other_file", "The bundle has another "
                                         "file in this place."));
    }
    if (flags & 1) return refuse(r, name, host_text("bundle.encrypted",
                                 "Files with a password are not supported."));
    if (get(h + 8, 2) != 0)
        return refuse(r, name, host_text("bundle.packed", "This file is compressed.  "
                      "Use the bundle as Lovelock made it, not packed again."));
    e->crc = get(h + 14, 4);
    e->size = get(h + 22, 4);
    if (e->size > max || e->size != get(h + 18, 4))
        return refuse(r, name, host_text("bundle.size", "This file has the wrong size."));
    snprintf(e->name, sizeof e->name, "%s", name);
    put_local(want, e);
    return !memcmp(h, want, sizeof h) ? 1 :
           refuse(r, name, host_text("bundle.head", "The entry for this file is "
                                     "damaged."));
}

static int check_crc(Reader *r, const Entry *e, const uint8_t *data)
{
    return crc32_of(data, e->size) == e->crc ? 1 :
           refuse(r, e->name, host_text("bundle.crc", "This file is damaged."));
}

/* A number at *p up to END, with nothing else in between. */
static int number(char **p, char end, int64_t max, int64_t *out)
{
    char *s = *p;
    int64_t v = 0;
    if (!isdigit((unsigned char)*s) || (*s == '0' && s[1] != end)) return 0;
    for (; isdigit((unsigned char)*s); s++)
        if ((v = v * 10 + (*s - '0')) > max) return 0;
    if (*s != end) return 0;
    *p = s + 1;
    *out = v;
    return 1;
}

static int bad_list(Reader *r)
{
    return problem(r->err, r->err_n, host_text("bundle.list",
                   "The list of files in the bundle is damaged."));
}

/* "1766400000 planets/Earth.pla" */
static int read_line(Reader *r, SaveBundle *b, char *name, int64_t when)
{
    int kind = 0;
    while (kind < SAVE_BUNDLE_KINDS &&
           strncmp(name, g_folder[kind], strlen(g_folder[kind]))) kind++;
    const char *base = kind < SAVE_BUNDLE_KINDS ? name + strlen(g_folder[kind]) : "";
    if (!good_name(base))
        return refuse(r, name, host_text("bundle.unsafe",
                                         "This file name is not allowed in a bundle."));
    if (taken_in_bundle(b, (SaveBundleKind)kind, base))
        return refuse(r, name, host_text("bundle.twice",
                                         "This name is in the bundle twice."));
    SaveBundleItem *it = append(b);
    if (!it) return problem(r->err, r->err_n, host_text("bundle.memory", "Out of memory."));
    it->kind = (SaveBundleKind)kind;
    it->time = when;
    snprintf(it->name, sizeof it->name, "%s", base);
    return 1;
}

static int read_list(Reader *r, SaveBundle *b, char *text, size_t len)
{
    static const char title[] = LIST_TITLE "\nversion ";
    int64_t version, files, when;
    char *p = text;
    if (strlen(text) != len || strncmp(p, title, sizeof title - 1)) return bad_list(r);
    p += sizeof title - 1;
    if (!number(&p, '\n', 1000000, &version) || version < 1) return bad_list(r);
    if (version > SAVE_BUNDLE_VERSION)
        return problem(r->err, r->err_n, host_text("bundle.newer",
                       "A newer version of Lovelock made this bundle.  Update Lovelock "
                       "to import it."));
    if (strncmp(p, "files ", 6)) return bad_list(r);
    p += 6;
    if (!number(&p, '\n', 1000000000, &files) || files < 1) return bad_list(r);
    if (files > SAVE_BUNDLE_MAX) {
        snprintf(r->err, r->err_n, host_text("bundle.too_many",
                 "A bundle holds at most %d files."), SAVE_BUNDLE_MAX);
        return 0;
    }
    for (int i = 0; i < files; i++) {
        if (!number(&p, ' ', LAST_TIME, &when)) return bad_list(r);
        char *end = strchr(p, '\n');
        if (!end) return bad_list(r);
        *end = 0;
        if (!read_line(r, b, p, when)) return 0;
        p = end + 1;
    }
    return *p ? bad_list(r) : 1;
}

static int read_files(Reader *r, SaveBundle *b, Entry *e, uint32_t at)
{
    for (int i = 0; i < b->count; i++) {
        SaveBundleItem *it = &b->item[i];
        Entry *x = &e[i + 1];
        char name[ENTRY_NAME];
        unsigned errors;
        snprintf(name, sizeof name, "%s%s", g_folder[it->kind], it->name);
        x->stamp = dos_time(it->time);
        x->offset = at;
        if (!read_head(r, name, PLA_FILE_SIZE, x)) return 0;
        if (x->size != PLA_FILE_SIZE)
            return refuse(r, name, host_text("bundle.size",
                                             "This file has the wrong size."));
        uint8_t *data = (uint8_t *)malloc(PLA_FILE_SIZE);
        if (!data)
            return problem(r->err, r->err_n, host_text("bundle.memory", "Out of memory."));
        int ok = bytes(r, data, PLA_FILE_SIZE) && check_crc(r, x, data);
        if (ok && !take_data(it, data, PLA_FILE_SIZE, &errors))
            ok = refuse(r, name, pla_load_error_text(errors));
        if (!ok) { free(data); return 0; }
        at += LOCAL_SIZE + (uint32_t)strlen(name) + PLA_FILE_SIZE;
    }
    /* What follows is known in full, so any other byte is wrong. */
    size_t max = END_MAX(b->count + 1);
    uint8_t *want = (uint8_t *)malloc(2 * max), *got = want + max;
    if (!want)
        return problem(r->err, r->err_n, host_text("bundle.memory", "Out of memory."));
    size_t n = put_end(want, e, b->count + 1, at);
    int ok = bytes(r, got, n);
    if (ok && (memcmp(want, got, n) || fgetc(r->f) != EOF))
        ok = problem(r->err, r->err_n, host_text("bundle.end",
                     "The end of the bundle is damaged or has something added to it."));
    free(want);
    return ok;
}

static int read_all(Reader *r, SaveBundle *b)
{
    static const char not_one[] = "This is not a bundle made by Lovelock.";
    Entry first;
    uint8_t sig[4];
    memset(&first, 0, sizeof first);
    first.stamp = dos_time(0);
    /* Say what is wrong with a file that is something else altogether. */
    if (fread(sig, 1, 4, r->f) != 4 || get(sig, 4) != 0x04034B50u ||
        fseek(r->f, 0, SEEK_SET) != 0)
        return problem(r->err, r->err_n, host_text("bundle.not_one", not_one));
    if (!read_head(r, LIST_NAME, LIST_MAX - 1, &first))
        return r->io ? 0 : problem(r->err, r->err_n, host_text("bundle.not_one", not_one));
    char *list = (char *)malloc((size_t)first.size + 1);
    if (!list) return problem(r->err, r->err_n, host_text("bundle.memory", "Out of memory."));
    int ok = bytes(r, list, first.size) && check_crc(r, &first, (const uint8_t *)list);
    list[first.size] = 0;
    ok = ok && read_list(r, b, list, first.size);
    free(list);
    if (!ok) return 0;
    Entry *e = (Entry *)calloc((size_t)b->count + 1, sizeof *e);
    if (!e) return problem(r->err, r->err_n, host_text("bundle.memory", "Out of memory."));
    e[0] = first;
    ok = read_files(r, b, e, LOCAL_SIZE + (uint32_t)strlen(LIST_NAME) + first.size);
    free(e);
    return ok;
}

SaveBundle *save_bundle_read(const char *path, char *err, size_t err_n)
{
    Reader r = { NULL, err, err_n, 0 };
    SaveBundle *b = NULL;
    HostPathKind kind = host_path_kind(path);
    if (kind == HOST_PATH_DIR || kind == HOST_PATH_OTHER)
        problem(err, err_n, host_text("bundle.not_one",
                                      "This is not a bundle made by Lovelock."));
    else if (!(r.f = host_fopen_wait(path, "rb")))
        snprintf(err, err_n, host_text("bundle.read", "The bundle cannot be read: %s"),
                 strerror(errno));
    else if (!(b = save_bundle_new()))
        problem(err, err_n, host_text("bundle.memory", "Out of memory."));
    else if (!read_all(&r, b)) {
        save_bundle_free(b);
        b = NULL;
    }
    if (r.f) fclose(r.f);
    return b;
}

/* ---- import -------------------------------------------------------------- */

static SaveBundleState state_at(const char *path, const uint8_t *data)
{
    HostStat st;
    size_t size = 0;
    if (host_path_kind(path) == HOST_PATH_ABSENT) return SAVE_BUNDLE_NEW;
    if (!host_stat(path, &st) || st.kind != HOST_PATH_FILE || st.online_only ||
        st.size != PLA_FILE_SIZE) return SAVE_BUNDLE_TAKEN;
    uint8_t *old = pla_file_read(path, &size);
    int same = old && size == PLA_FILE_SIZE && !memcmp(old, data, size);
    free(old);
    return same ? SAVE_BUNDLE_SAME : SAVE_BUNDLE_TAKEN;
}

/* A full path, because a plain name is allowed even in the game folder. */
static int target(SaveBundleKind kind, const char *name, char *out, size_t n)
{
    static char dir[HOST_PATH_MAX], path[HOST_PATH_MAX];
    return folder_of(kind, dir, sizeof dir) &&
           snprintf(path, sizeof path, "%s/%s", dir, name) < (int)sizeof path &&
           host_path_abs(path, out, n);
}

SaveBundleState save_bundle_state(const SaveBundleItem *item)
{
    static char path[HOST_PATH_MAX];
    return target(item->kind, item->name, path, sizeof path)
               ? state_at(path, item->data) : SAVE_BUNDLE_TAKEN;
}

static const char *g_game_dir;          /* during replace() */

static int back_up(const char *dest)
{
    char err[300];
    if (save_backup_make(dest, g_game_dir, NULL, err, sizeof err)) return 1;
    fprintf(stderr, "[SAVE] import: no backup of '%s': %s\n", dest, err);
    return 0;
}

static int replace(const char *path, const SaveBundleItem *it, const char *game_dir)
{
    g_game_dir = game_dir;
    SaveTxn *t = save_txn_begin(path, game_dir, 1, back_up);
    if (!t) return 0;
    (void)save_txn_write(t, it->data, PLA_FILE_SIZE);
    if (save_txn_end(t) != SAVE_TXN_PUBLISHED) {
        errno = 0;
        return 0;
    }
    save_set_time(path, it->time);
    return 1;
}

static void failed(SaveBundleResult *r, const SaveBundleItem *it, const char *why)
{
    fprintf(stderr, "[SAVE] import of '%s%s': %s\n", g_folder[it->kind], it->name, why);
    if (!r->failed++) snprintf(r->first, sizeof r->first, "%s: %s", it->name, why);
}

void save_bundle_import(const SaveBundleItem *it, SaveBundleTaken taken,
                        const char *game_dir, SaveBundleResult *r)
{
    static char dir[HOST_PATH_MAX], path[HOST_PATH_MAX];
    char name[SAVE_BUNDLE_NAME], why[300];
    if (it->skip) return;
    if (!target(it->kind, it->name, path, sizeof path) ||
        !host_path_dir(path, dir, sizeof dir)) {
        failed(r, it, strerror(ENAMETOOLONG));
        return;
    }
    /* The backup folder may be missing.  The save folder must not be: a drive that
     * is not connected would get a stand-in. */
    if (it->kind == SAVE_BUNDLE_BACKUP ? !save_dir_prepare(dir, game_dir, why, sizeof why)
                                       : !save_path_check(path, game_dir, why, sizeof why)) {
        failed(r, it, why);
        return;
    }
    if (host_path_kind(dir) != HOST_PATH_DIR) {
        failed(r, it, host_text("bundle.no_folder", "The save folder is not available."));
        return;
    }
    if (it->kind == SAVE_BUNDLE_BACKUP && taken == SAVE_BUNDLE_REPLACE)
        taken = SAVE_BUNDLE_KEEP_BOTH;
    SaveBundleState s = state_at(path, it->data);
    if (s == SAVE_BUNDLE_TAKEN && taken == SAVE_BUNDLE_LEAVE) {
        r->left++;
        return;
    }
    if (s == SAVE_BUNDLE_TAKEN && taken == SAVE_BUNDLE_REPLACE) {
        if (replace(path, it, game_dir)) {
            r->copied++;
            r->replaced++;
        } else {
            failed(r, it, errno ? strerror(errno) : host_text("bundle.not_replaced",
                   "The old file could not be backed up and replaced, so it was kept."));
        }
        return;
    }
    for (int i = 2; ; i++) {
        if (s == SAVE_BUNDLE_SAME) {
            r->same++;
            return;
        }
        if (s == SAVE_BUNDLE_NEW) {
            if (save_write_new(path, it->data, PLA_FILE_SIZE, it->time)) {
                r->copied++;
                r->renamed += i > 2;
                return;
            }
            if (errno != EEXIST) {
                failed(r, it, strerror(errno));
                return;
            }
            if (taken == SAVE_BUNDLE_LEAVE) {       /* came up just now */
                r->left++;
                return;
            }
        }
        numbered(it->name, i, name, sizeof name);
        if (i > 9999 || !target(it->kind, name, path, sizeof path)) {
            failed(r, it, strerror(EEXIST));
            return;
        }
        s = state_at(path, it->data);
    }
}

void save_bundle_result_text(const SaveBundleResult *r, char *out, size_t n)
{
    const struct { int count; const char *key, *text; } part[] = {
        { r->renamed, "bundle.r_renamed", " under a new name: %d." },
        { r->replaced, "bundle.r_replaced", " replaced, with a backup: %d." },
        { r->same, "bundle.r_same", " already there: %d." },
        { r->left, "bundle.r_left", " left out: %d." },
        { r->failed, "bundle.r_failed", " failed: %d." },
    };
    int k = snprintf(out, n, host_text("bundle.r_copied", "Files imported: %d."),
                     r->copied);
    for (size_t i = 0; i < sizeof part / sizeof part[0]; i++)
        if (part[i].count && k >= 0 && (size_t)k < n)
            k += snprintf(out + k, n - (size_t)k, host_text(part[i].key, part[i].text),
                          part[i].count);
    if (r->failed && k >= 0 && (size_t)k < n)
        snprintf(out + k, n - (size_t)k, "  %s", r->first);
}

/* ---- command line -------------------------------------------------------- */

/* Leave only the planets named on the command line.  Upper and lower case count as
 * the same, as in the game. */
static int cli_choose(SaveBundle *b, const SaveBundleCli *c, const char *left_out)
{
    char name[SAVE_BUNDLE_NAME + 8];
    for (int i = 0; i < b->count; i++) b->item[i].skip = 1;
    for (int k = 0; k < c->planets; k++) {
        const char *want = c->planet[k];
        int found = 0;
        snprintf(name, sizeof name, "%.100s%s", want, ends_pla(want) ? "" : ".pla");
        for (int i = 0; i < b->count; i++)
            if (same_name(b->item[i].name, name)) {
                b->item[i].skip = 0;
                found = 1;
            }
        if (found) continue;
        fprintf(stderr, "export: there is no planet file '%s' in the save folder that can "
                "be exported%s%s\n", shown(want), left_out[0] ? "; left out: " : "",
                left_out);
        return 0;
    }
    return 1;
}

static int cli_export(const SaveBundleCli *c, const char *game_dir)
{
    char err[600];
    SaveBundle *b = save_bundle_new();
    int ok = b != NULL, bad = 0, n = 0;
    if (!ok) fprintf(stderr, "export: out of memory\n");
    for (int kind = 0; ok && kind <= (c->with_backups ? 1 : 0); kind++) {
        int k = save_bundle_add_folder(b, (SaveBundleKind)kind, err, sizeof err);
        if (kind == SAVE_BUNDLE_PLANET && c->planets) {
            ok = cli_choose(b, c, err);
            continue;
        }
        if (k) fprintf(stderr, "export: left out %d %s: %s\n", k,
                       kind ? "backups" : "planets", err);
        bad += k;
    }
    if (ok && !c->dry_run) {
        ok = save_bundle_write(b, c->export_to, game_dir, 0, err, sizeof err);
        if (!ok) fprintf(stderr, "export: %s\n", err);
    }
    for (int i = 0; ok && i < b->count; i++) {
        if (b->item[i].skip) continue;
        printf("%s%s\n", g_folder[b->item[i].kind], b->item[i].name);
        n++;
    }
    if (ok) printf("%s %d files%s\n", c->dry_run ? "would export" : "exported", n,
                   bad ? ", some were left out" : "");
    save_bundle_free(b);
    return ok ? 0 : 1;
}

static int cli_import(const SaveBundleCli *c, const char *game_dir)
{
    static const char *const name[] = { "new", "already there", "name taken" };
    char err[600];
    SaveBundleResult r;
    int n[3] = { 0, 0, 0 };
    SaveBundle *b = save_bundle_read(c->import_from, err, sizeof err);
    if (!b) {
        fprintf(stderr, "import: nothing was copied: %s\n", err);
        return 1;
    }
    for (int i = 0; i < b->count; i++) {
        SaveBundleState s = save_bundle_state(&b->item[i]);
        n[s]++;
        printf("%s%s: %s\n", g_folder[b->item[i].kind], b->item[i].name, name[s]);
    }
    memset(&r, 0, sizeof r);
    int stop = n[SAVE_BUNDLE_TAKEN] && c->taken < 0;
    if (stop)
        fprintf(stderr, "import: nothing was copied: %d names are taken; choose with "
                "--if-exists keep-both, skip or replace\n", n[SAVE_BUNDLE_TAKEN]);
    if (!stop && !c->dry_run) {
        for (int i = 0; i < b->count; i++)
            save_bundle_import(&b->item[i], c->taken < 0 ? SAVE_BUNDLE_LEAVE :
                               (SaveBundleTaken)c->taken, game_dir, &r);
        save_bundle_result_text(&r, err, sizeof err);
        printf("%s\n", err);
    }
    save_bundle_free(b);
    return stop ? 3 : r.failed ? 1 : 0;
}

int save_bundle_cli(const SaveBundleCli *c, const char *game_dir)
{
    return c->export_to ? cli_export(c, game_dir) : cli_import(c, game_dir);
}
