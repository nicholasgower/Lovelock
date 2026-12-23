/* extension_packs.c - see extension_packs.h. */
#include "extension_packs.h"

#include "host_path.h"
#include "host_settings.h"
#include "host_text.h"
#include "../keymap.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define IS_SEP(c) ((c) == '/' || (c) == '\\')
#else
#define IS_SEP(c) ((c) == '/')
#endif

enum { NAMES_MAX = 1000, FOLDERS_LISTED = PACKS_MAX };

/* Display settings that are safe to change and easy to change back. */
static const int g_picture[] = {
    HOST_UI_SET_DISPLAY_FILTER, HOST_UI_SET_DISPLAY_ASPECT, HOST_UI_SET_DISPLAY_SCALING
};
enum { PICTURES = sizeof g_picture / sizeof g_picture[0] };
typedef char pictures_fit[PICTURES <= PACK_PICTURE_MAX ? 1 : -1];

static const struct { const char *name; unsigned cap; } g_caps[] = {
    { "guide", PACK_GUIDE }, { "shortcuts", PACK_SHORTCUTS }, { "picture", PACK_PICTURE }
};
enum { CAPS = sizeof g_caps / sizeof g_caps[0] };

static struct {
    char folder[HOST_PATH_MAX];
    void (*log)(const char *line);
    char enabled[1024];
    Pack pack[PACKS_MAX];
    int n, left_out;
    HostReferenceEntry entry[PACKS_MAX * PACK_TOPICS_MAX];
} g;
typedef char topics_fit[PACKS_MAX * PACK_TOPICS_MAX <= HOST_REFERENCE_EXTRA_MAX ? 1 : -1];

/* ---- reading ------------------------------------------------------------ */

typedef struct Reader {
    Pack *p;
    char dir[HOST_PATH_MAX];            /* the pack's folder */
    char real[HOST_PATH_MAX];           /* the same with links resolved, to compare */
    char data[PACK_FILE_MAX + 1];
    const char *file;                   /* being parsed */
    int line;
    char path[CAPS][PACK_PATH_MAX + 1]; /* by g_caps[] */
    unsigned given;                     /* manifest keys so far */
} Reader;

/* Refuse the pack.  Always returns -1. */
static int refuse(Reader *r, const char *fmt, ...)
{
    char text[180];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (r->p->state == PACK_OK) r->p->state = PACK_BAD;
    if (r->line)
        snprintf(r->p->why, sizeof r->p->why,
                 host_text("packs.why.line", "%.60s, line %d: %s"), r->file, r->line, text);
    else if (r->file)
        snprintf(r->p->why, sizeof r->p->why, "%.60s: %s", r->file, text);
    else
        snprintf(r->p->why, sizeof r->p->why, "%s", text);
    return -1;
}

static int refuse_newer(Reader *r, const char *what)
{
    r->p->state = PACK_INCOMPATIBLE;
    return refuse(r, host_text("packs.why.newer",
                               "This needs a newer Lovelock (%.40s)."), what);
}

/* Valid UTF-8 without control characters or marks that reverse the text. */
static int text_ok(const char *s, size_t n)
{
    for (size_t i = 0; i < n; ) {
        unsigned char c = (unsigned char)s[i];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2
                 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        uint32_t cp = more < 1 ? c : c & (0x3Fu >> more);
        if (more < 0 || i + (size_t)more >= n + (more == 0)) return 0;
        for (int k = 1; k <= more; k++) {
            unsigned char d = (unsigned char)s[i + (size_t)k];
            if ((d & 0xC0) != 0x80) return 0;
            cp = cp << 6 | (d & 0x3Fu);
        }
        if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp < 0xE000)) return 0;
        if ((cp < 0x20 && cp != '\n' && cp != '\r' && cp != '\t') ||
            (cp >= 0x7F && cp < 0xA0) || (cp >= 0x202A && cp <= 0x202E) ||
            (cp >= 0x2066 && cp <= 0x2069)) return 0;
        i += (size_t)more + 1;
    }
    return 1;
}

static int same_letters(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int x = a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : a[i];
        if (x != b[i]) return 0;
    }
    return b[n] == '\0';
}

/* CON, NUL, COM1 and so on are devices on Windows, whatever the extension. */
static int is_device(const char *s, size_t n)
{
    static const char *const names[] = { "con", "prn", "aux", "nul" };
    size_t stem = 0;
    while (stem < n && s[stem] != '.') stem++;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (stem == 3 && same_letters(s, names[i], 3)) return 1;
    return stem == 4 && s[3] >= '0' && s[3] <= '9' &&
           (same_letters(s, "com", 3) || same_letters(s, "lpt", 3));
}

/* One name in a path: letters, digits, "-", "_" and "." but not at either end. */
static int name_ok(const char *s, size_t n)
{
    if (!n || s[0] == '.' || s[n - 1] == '.' || is_device(s, n)) return 0;
    for (size_t i = 0; i < n; i++)
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.",
                    s[i]) || !s[i]) return 0;
    return 1;
}

/* A path inside the pack, on every system: this also rules out "..", a drive, a
 * leading slash, "\" and "file:stream". */
static int path_ok(const char *s)
{
    if (!*s || strlen(s) > PACK_PATH_MAX) return 0;
    for (;;) {
        size_t n = strcspn(s, "/");
        if (!name_ok(s, n)) return 0;
        if (!s[n]) return 1;
        s += n + 1;
    }
}

/* Is real below the folder dir?  Both with their links resolved. */
static int is_inside(const char *dir, const char *real)
{
    size_t n = strlen(dir);
    while (n && IS_SEP(dir[n - 1])) n--;
    return !strncmp(dir, real, n) && IS_SEP(real[n]) && real[n + 1];
}

/* Read a file of the pack into r->data.  Its contents go into the pack's mark. */
static int read_file(Reader *r, const char *name)
{
    char path[HOST_PATH_MAX], real[HOST_PATH_MAX];
    HostStat st;
    r->file = name;
    r->line = 0;
    if (snprintf(path, sizeof path, "%s/%s", r->dir, name) >= (int)sizeof path ||
        !host_path_resolve(path, real, sizeof real) || !host_stat(real, &st))
        return refuse(r, "%s", host_text("packs.why.missing", "This file is missing."));
    if (!is_inside(r->real, real))
        return refuse(r, "%s", host_text("packs.why.link",
                                         "This is a link that leads out of the pack."));
    if (st.kind != HOST_PATH_FILE)
        return refuse(r, "%s", host_text("packs.why.not_file", "This is not a file."));
    if (st.online_only)
        return refuse(r, "%s", host_text("packs.why.online", "Only stored online."));
    FILE *f = st.size <= PACK_FILE_MAX ? host_fopen(real, "rb") : NULL;
    if (!f)
        return refuse(r, st.size > PACK_FILE_MAX ?
                      host_text("packs.why.size", "Larger than %d KB.") :
                      host_text("packs.why.unreadable", "Cannot be read."),
                      PACK_FILE_MAX / 1024);
    size_t n = fread(r->data, 1, sizeof r->data, f);
    int failed = ferror(f);
    fclose(f);
    if (failed) return refuse(r, "%s", host_text("packs.why.unreadable", "Cannot be read."));
    if (n > PACK_FILE_MAX)
        return refuse(r, host_text("packs.why.size", "Larger than %d KB."),
                      PACK_FILE_MAX / 1024);
    r->data[n] = '\0';
    if (!text_ok(r->data, n))
        return refuse(r, "%s", host_text("packs.why.text", "This is not UTF-8 text."));
    uint32_t h = r->p->mark;            /* FNV-1a, over the size too */
    for (int i = 0; i < 4; i++) h = (h ^ (uint8_t)(n >> (8 * i))) * 16777619u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)r->data[i]) * 16777619u;
    r->p->mark = h;
    return 0;
}

/* Call fn for each "key = value" and, with key NULL, for each "[section]". */
static int parse(Reader *r, int (*fn)(Reader *r, const char *key, const char *value))
{
    char *s = r->data;
    if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
    while (*s) {
        char *line = s;
        size_t n = strcspn(s, "\n");
        s += n + (s[n] != '\0');
        line[n] = '\0';
        r->line++;
        line = keymap_trim(line);
        n = strlen(line);
        if (!n || *line == '#' || *line == ';') continue;
        if (*line == '[') {
            if (line[n - 1] != ']')
                return refuse(r, "%s", host_text("packs.why.section", "Expected [name]."));
            line[n - 1] = '\0';
            if (fn(r, NULL, keymap_trim(line + 1)) != 0) return -1;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq || eq == line)
            return refuse(r, "%s", host_text("packs.why.pair", "Expected name = value."));
        *eq = '\0';
        if (fn(r, keymap_trim(line), keymap_trim(eq + 1)) != 0) return -1;
    }
    r->line = 0;
    return 0;
}

static int unknown(Reader *r, const char *key)
{
    return refuse(r, host_text("packs.why.unknown",
                               "'%.40s' is not known to this Lovelock."), key);
}

/* Store a text of at most cols columns.  It must not be there yet. */
static int store(Reader *r, char *out, size_t outsz, int cols, const char *value)
{
    if (out[0]) return refuse(r, "%s", host_text("packs.why.twice", "This is there twice."));
    if (!*value) return refuse(r, "%s", host_text("packs.why.empty", "This is empty."));
    if (strlen(value) >= outsz || hw_text_cols(value) > cols)
        return refuse(r, host_text("packs.why.long", "Longer than %d characters."), cols);
    strcpy(out, value);
    return 0;
}

/* ---- the files ---------------------------------------------------------- */

static int parse_caps(Reader *r, const char *value)
{
    while (*value) {
        char one[40];
        size_t n = strcspn(value, ",");
        snprintf(one, sizeof one, "%.*s", (int)(n < 39 ? n : 39), value);
        value += n + (value[n] != '\0');
        const char *name = keymap_trim(one);
        int i = 0;
        while (i < CAPS && strcmp(name, g_caps[i].name)) i++;
        if (i == CAPS) return refuse_newer(r, *name ? name : ",");
        r->p->caps |= g_caps[i].cap;
    }
    return 0;
}

static int manifest_line(Reader *r, const char *key, const char *value)
{
    Pack *p = r->p;
    if (!key) return unknown(r, value);
    if (!strcmp(key, "format")) {
        char *end;
        long v = strtol(value, &end, 10);
        if (r->given) return refuse(r, "%s", host_text("packs.why.twice",
                                                        "This is there twice."));
        if (end == value || *end || v < 1)
            return refuse(r, "%s", host_text("packs.why.format",
                                             "This is not a format number."));
        r->given = 1;
        return v > PACK_FORMAT ? refuse_newer(r, value) : 0;
    }
    /* First, so that a newer format is recognized before anything else in it. */
    if (!r->given) return refuse(r, "%s", host_text("packs.why.format_first",
                                                    "The first line must be format = 1."));
    if (!strcmp(key, "name")) return store(r, p->name, sizeof p->name, 32, value);
    if (!strcmp(key, "version")) return store(r, p->version, sizeof p->version, 16, value);
    if (!strcmp(key, "author")) return store(r, p->author, sizeof p->author, 32, value);
    if (!strcmp(key, "about")) return store(r, p->about, sizeof p->about, 200, value);
    if (!strcmp(key, "capabilities")) {
        if (p->caps) return refuse(r, "%s", host_text("packs.why.twice",
                                                      "This is there twice."));
        return parse_caps(r, value);
    }
    for (int i = 0; i < CAPS; i++) {
        if (strcmp(key, g_caps[i].name)) continue;
        if (!path_ok(value))
            return refuse(r, "%s", host_text("packs.why.path",
                          "This must be the name of a file inside the pack."));
        return store(r, r->path[i], sizeof r->path[i], PACK_PATH_MAX, value);
    }
    return unknown(r, key);
}

static int finish_topic(Reader *r)
{
    if (!r->p->topics) return 0;
    const PackTopic *t = &r->p->topic[r->p->topics - 1];
    const char *start = strstr(t->body, "\n\n");
    if (t->title[0] && start && start[2]) return 0;
    return refuse(r, host_text("packs.why.topic", "Topic '%.32s' has no title or text."),
                  t->id + strlen("pack.") + strlen(r->p->id) + 1);
}

static int guide_line(Reader *r, const char *key, const char *value)
{
    Pack *p = r->p;
    if (!key) {
        size_t n = strlen(value);
        char id[80];
        if (finish_topic(r) != 0) return -1;
        if (!n || n > 32 || strspn(value, "abcdefghijklmnopqrstuvwxyz0123456789_") != n)
            return refuse(r, "%s", host_text("packs.why.topic_id",
                          "Use small letters, digits and _ for a topic, at most 32."));
        if (p->topics == PACK_TOPICS_MAX)
            return refuse(r, host_text("packs.why.topics", "More than %d topics."),
                          PACK_TOPICS_MAX);
        snprintf(id, sizeof id, "pack.%s.%s", p->id, value);
        for (int i = 0; i < p->topics; i++)
            if (!strcmp(p->topic[i].id, id))
                return refuse(r, "%s", host_text("packs.why.twice", "This is there twice."));
        PackTopic *t = &p->topic[p->topics++];
        strcpy(t->id, id);
        snprintf(t->body, sizeof t->body, host_text("packs.topic_from",
                 "Extension pack: %.96s\n\n"), p->name);
        return 0;
    }
    if (!p->topics) return refuse(r, "%s", host_text("packs.why.section", "Expected [name]."));
    PackTopic *t = &p->topic[p->topics - 1];
    if (!strcmp(key, "title")) return store(r, t->title, sizeof t->title, 32, value);
    if (!strcmp(key, "words")) return store(r, t->words, sizeof t->words, 100, value);
    if (strcmp(key, "text")) return unknown(r, key);
    /* Lines are joined; an empty one starts a paragraph. */
    size_t n = strlen(t->body), used = n - (size_t)(strstr(t->body, "\n\n") + 2 - t->body);
    if (used + strlen(value) + 2 > PACK_TOPIC_TEXT_MAX)
        return refuse(r, host_text("packs.why.long", "Longer than %d characters."),
                      PACK_TOPIC_TEXT_MAX);
    if (!*value) {
        if (used && t->body[n - 1] != '\n') strcat(t->body, "\n\n");
        return 0;
    }
    if (used && t->body[n - 1] != '\n') strcat(t->body, " ");
    strcat(t->body, value);
    return 0;
}

static int shortcuts_line(Reader *r, const char *key, const char *value)
{
    Pack *p = r->p;
    if (!key) return unknown(r, value);
    if (!strcmp(key, "profile"))
        return store(r, p->profile, sizeof p->profile, HOST_PROFILE_NAME_MAX, value);
    if (p->shortcuts == HOST_ACTIONS_MAX || strlen(key) >= sizeof p->shortcut[0].id ||
        strlen(value) >= sizeof p->shortcut[0].keys)
        return refuse(r, "%s", host_text("packs.why.shortcuts",
                                         "Too many shortcuts, or one is too long."));
    PackShortcut *s = &p->shortcut[p->shortcuts++];
    strcpy(s->id, key);
    strcpy(s->keys, value);
    return 0;
}

static int picture_line(Reader *r, const char *key, const char *value)
{
    if (!key) return unknown(r, value);
    for (int i = 0; i < PICTURES; i++) {
        const HostSetting *s = host_setting(g_picture[i]);
        if (strcmp(key, s->key)) continue;
        if (r->p->picture[i] >= 0)
            return refuse(r, "%s", host_text("packs.why.twice", "This is there twice."));
        if (host_setting_parse(s, value, &r->p->picture[i]) != 0) {
            r->p->picture[i] = -1;
            return unknown(r, value);
        }
        return 0;
    }
    return unknown(r, key);
}

static int shortcut_list(const Pack *p, HostShortcut out[HOST_ACTIONS_MAX])
{
    for (int i = 0; i < p->shortcuts; i++) {
        out[i].id = p->shortcut[i].id;
        out[i].keys = p->shortcut[i].keys;
    }
    return p->shortcuts;
}

static int read_pack(Reader *r, const char *root)
{
    Pack *p = r->p;
    char err[200];
    if (snprintf(r->dir, sizeof r->dir, "%s/%s", g.folder, p->id) >= (int)sizeof r->dir ||
        !host_path_resolve(r->dir, r->real, sizeof r->real))
        return refuse(r, "%s", host_text("packs.why.unreadable", "Cannot be read."));
    if (!is_inside(root, r->real))
        return refuse(r, "%s", host_text("packs.why.folder_link",
                      "This is a link to another folder.  Copy the pack here."));

    if (read_file(r, PACK_MANIFEST) != 0 || parse(r, manifest_line) != 0) return -1;
    if (!p->name[0] || !p->version[0] || !p->author[0] || !p->caps)
        return refuse(r, "%s", host_text("packs.why.fields",
                      "It needs format, name, version, author and capabilities."));
    for (int i = 0; i < CAPS; i++)
        if (!(p->caps & g_caps[i].cap) != !r->path[i][0])
            return refuse(r, host_text("packs.why.cap",
                          "'%s' must have a file and be among the capabilities."),
                          g_caps[i].name);

    for (int i = 0; i < CAPS; i++) {
        if (!(p->caps & g_caps[i].cap)) continue;
        if (g_caps[i].cap == PACK_GUIDE &&
            !(p->topic = (PackTopic *)calloc(PACK_TOPICS_MAX, sizeof *p->topic)))
            return refuse(r, "%s", host_text("packs.why.memory", "Not enough memory."));
        if (read_file(r, r->path[i]) != 0 ||
            parse(r, g_caps[i].cap == PACK_GUIDE ? guide_line :
                     g_caps[i].cap == PACK_SHORTCUTS ? shortcuts_line : picture_line) != 0)
            return -1;
        int empty = 0;
        if (g_caps[i].cap == PACK_GUIDE) {
            if (finish_topic(r) != 0) return -1;
            empty = !p->topics;
        } else if (g_caps[i].cap == PACK_SHORTCUTS) {
            HostShortcut list[HOST_ACTIONS_MAX];
            int at, n = shortcut_list(p, list);
            if (host_profile_check(p->profile, list, n, &at, err, sizeof err) != 0)
                return refuse(r, "%s%s%s", at < 0 ? "profile" : list[at].id, ": ", err);
        } else {
            empty = 1;
            for (int k = 0; k < PICTURES; k++) if (p->picture[k] >= 0) empty = 0;
        }
        if (empty) return refuse(r, "%s", host_text("packs.why.empty", "This is empty."));
    }
    return 0;
}

/* ---- which packs are on ------------------------------------------------- */

/* The list entry for id: 0 = none, 1 = with another mark, 2 = with this one. */
static int listed(const char *id, uint32_t mark)
{
    char want[PACK_ID_MAX + 16];
    size_t k = strlen(id);
    snprintf(want, sizeof want, "%.*s:%08x", PACK_ID_MAX, id, (unsigned)mark);
    for (const char *s = g.enabled; *s; ) {
        s += strspn(s, ", ");
        size_t n = strcspn(s, ", ");
        if (n == strlen(want) && !strncmp(s, want, n)) return 2;
        if (n > k && !strncmp(s, id, k) && s[k] == ':') return 1;
        s += n;
    }
    return 0;
}

static void update(void)
{
    int n = 0;
    host_reference_set_extra(NULL, 0);
    for (int i = 0; i < g.n; i++) {
        Pack *p = &g.pack[i];
        int l = p->state == PACK_OK ? listed(p->id, p->mark) : 0;
        p->on = l == 2;
        p->changed = l == 1;
        for (int t = 0; p->on && t < p->topics; t++) {
            HostReferenceEntry e = { p->topic[t].id, HOST_REF_PACKS, p->topic[t].title,
                                     p->topic[t].body, p->topic[t].words, NULL, "" };
            g.entry[n++] = e;
        }
    }
    host_reference_set_extra(g.entry, n);
}

void packs_set_enabled(const char *list)
{
    snprintf(g.enabled, sizeof g.enabled, "%s", list ? list : "");
    update();
}

void packs_enabled_with(int index, int on, char *out, size_t outsz)
{
    size_t used = 0;
    if (!outsz) return;
    out[0] = '\0';
    for (int i = 0; i < g.n; i++) {
        const Pack *p = &g.pack[i];
        if (p->state != PACK_OK || !(i == index ? on : p->on) || used >= outsz) continue;
        used += (size_t)snprintf(out + used, outsz - used, "%s%s:%08x", used ? ", " : "",
                                 p->id, (unsigned)p->mark);
    }
}

/* ---- the folder --------------------------------------------------------- */

typedef struct Folders {
    int n, seen, more;
    char name[FOLDERS_LISTED][256];     /* sorted: the first ones by name */
} Folders;

static int add_folder(void *user, const char *name)
{
    static char path[HOST_PATH_MAX];
    Folders *f = (Folders *)user;
    int at = f->n;
    if (++f->seen > NAMES_MAX) { f->more = 1; return 1; }
    if (name[0] == '.' || strlen(name) >= sizeof f->name[0] ||
        snprintf(path, sizeof path, "%s/%s", g.folder, name) >= (int)sizeof path ||
        host_path_kind(path) != HOST_PATH_DIR) return 0;
    while (at && strcmp(f->name[at - 1], name) > 0) at--;
    if (f->n == FOLDERS_LISTED) f->more = 1;
    if (at == FOLDERS_LISTED) return 0;
    if (f->n < FOLDERS_LISTED) f->n++;
    memmove(f->name[at + 1], f->name[at], (size_t)(f->n - 1 - at) * sizeof f->name[0]);
    strcpy(f->name[at], name);
    return 0;
}

static void clear(void)
{
    host_reference_set_extra(NULL, 0);
    for (int i = 0; i < g.n; i++) free(g.pack[i].topic);
    memset(g.pack, 0, sizeof g.pack);
    g.n = g.left_out = 0;
}

void packs_scan(void)
{
    static Folders found;
    static char root[HOST_PATH_MAX];
    clear();
    memset(&found, 0, sizeof found);
    if (!g.folder[0] || host_path_kind(g.folder) != HOST_PATH_DIR ||
        !host_path_resolve(g.folder, root, sizeof root)) return;
    host_list_dir(g.folder, add_folder, &found);
    Reader *r = found.n ? (Reader *)malloc(sizeof *r) : NULL;
    g.left_out = found.more;
    for (int i = 0; r && i < found.n; i++) {
        Pack *p = &g.pack[g.n++];
        const char *name = found.name[i];
        memset(r, 0, sizeof *r);
        r->p = p;
        p->mark = 2166136261u;
        for (int k = 0; k < PACK_PICTURE_MAX; k++) p->picture[k] = -1;
        for (size_t k = 0; name[k] && k < PACK_ID_MAX; k++)
            p->id[k] = name[k] > ' ' && name[k] < 0x7F ? name[k] : '?';
        if (strlen(name) > PACK_ID_MAX || !name_ok(name, strlen(name)))
            refuse(r, host_text("packs.why.id", "Rename this folder: at most %d letters, "
                                "digits, - and _."), PACK_ID_MAX);
        else
            read_pack(r, root);
        if (p->state != PACK_OK) {
            char line[400];
            free(p->topic);
            p->topic = NULL;
            p->topics = 0;
            snprintf(line, sizeof line, "[PACK] '%s' cannot be used: %s", p->id, p->why);
            if (g.log) g.log(line);
        }
    }
    free(r);
    update();
    for (int i = 0; g.log && i < g.n; i++)
        if (g.pack[i].changed || g.pack[i].on) {
            char line[120];
            snprintf(line, sizeof line, "[PACK] '%s' is %s", g.pack[i].id,
                     g.pack[i].on ? "on" : "off: its files have changed");
            g.log(line);
        }
}

void packs_init(const char *folder, void (*log)(const char *line))
{
    clear();
    g.log = log;
    g.enabled[0] = '\0';
    snprintf(g.folder, sizeof g.folder, "%s", folder ? folder : "");
}

const char *packs_folder(void) { return g.folder; }
int packs_count(void) { return g.n; }
int packs_left_out(void) { return g.left_out; }

const Pack *packs_get(int index)
{
    return index >= 0 && index < g.n ? &g.pack[index] : NULL;
}

int packs_picture_setting(int i) { return i >= 0 && i < PICTURES ? g_picture[i] : -1; }

int packs_use_shortcuts(int index, char *err, size_t errsz)
{
    HostShortcut list[HOST_ACTIONS_MAX];
    const Pack *p = packs_get(index);
    if (!p || !p->on || !p->shortcuts) {
        snprintf(err, errsz, "%s", host_text("packs.off", "Turn the pack on first."));
        return -1;
    }
    int n = shortcut_list(p, list);
    return host_profile_add(p->profile, list, n, err, errsz);
}
