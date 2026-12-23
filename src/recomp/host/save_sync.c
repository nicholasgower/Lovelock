/* save_sync.c - see save_sync.h. */
#include "save_sync.h"
#include "host_path.h"
#include "host_text.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- names -------------------------------------------------------------- */

/* Compare as Windows does for A-Z.  File systems that tell case apart lose
 * nothing: this only decides whether to mention a file. */
static int same(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
        if (!a[i]) break;
    }
    return 1;
}

/* '9' stands for a digit, 'A' for a letter or digit; the rest is itself. */
static int shape(const char *s, const char *pattern)
{
    for (; *pattern; s++, pattern++) {
        unsigned char c = (unsigned char)*s;
        if (*pattern == '9' ? !isdigit(c)
            : *pattern == 'A' ? !(c < 0x80 && isalnum(c)) : c != (unsigned char)*pattern)
            return 0;
    }
    return 1;
}

static const char *find(const char *s, const char *word)
{
    size_t n = strlen(word);
    for (; *s; s++)
        if (same(s, word, n)) return s;
    return NULL;
}

/* Dropbox:   "name (PC's conflicted copy 2024-03-01).pla", in several languages
 * Nextcloud: "name (conflicted copy 2024-03-01 093612).pla"
 * Returns the length of "name", or 0. */
static size_t bracketed(const char *stem, size_t len)
{
    static const char *const words[] = { "conflict", "conflit", "konflikt" };
    if (len < 4 || stem[len - 1] != ')') return 0;
    /* The bracket that ends the name; the computer's name can contain others. */
    size_t at = len;
    for (int depth = 0; at > 0; at--) {
        if (stem[at - 1] == ')') depth++;
        else if (stem[at - 1] == '(' && --depth == 0) break;
    }
    if (at < 3 || stem[at - 2] != ' ') return 0;
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        const char *p = find(stem + at, words[i]);
        for (; p && *p; p++)
            if (shape(p, "9999-99-99")) return at - 2;
    }
    return 0;
}

/* Syncthing:       "name.sync-conflict-20240301-093612-ABCDEFG.pla"
 * older Nextcloud: "name_conflict-20240301-093612.pla" */
static size_t marked(const char *stem)
{
    static const char *const marks[] = { ".sync-conflict-", "_conflict-" };
    for (int i = 0; i < 2; i++) {
        const char *p = find(stem, marks[i]);
        if (p && p != stem && shape(p + strlen(marks[i]), "99999999-999999"))
            return (size_t)(p - stem);
    }
    return 0;
}

static const char *this_computer(void)
{
#ifdef _WIN32
    const char *s = getenv("COMPUTERNAME");
    return s ? s : "";
#else
    return "";
#endif
}

/* OneDrive: "name-COMPUTER.pla", perhaps with "-2" after it.  Any word could be
 * a computer, so accept only this one's name and the kinds Windows makes up:
 * DESKTOP-1A2B3C4, LAPTOP-1A2B3C4D and SOMEONE-PC. */
static size_t computer(const char *stem, size_t len)
{
    char s[256];
    if (len >= sizeof s) return 0;
    for (size_t i = 0; i < len; i++)
        s[i] = stem[i] >= 'a' && stem[i] <= 'z' ? (char)(stem[i] - 32) : stem[i];
    s[len] = 0;
    char *dash = strrchr(s, '-');
    if (dash && isdigit((unsigned char)dash[1]) &&
        (!dash[2] || (isdigit((unsigned char)dash[2]) && !dash[3]))) *dash = 0;
    len = strlen(s);

    size_t pc = strlen(this_computer());
    if (pc && len > pc + 1 && s[len - pc - 1] == '-' &&
        same(s + len - pc, this_computer(), pc)) return len - pc - 1;
    static const char *const made_up[] = { "-DESKTOP-AAAAAAA", "-LAPTOP-AAAAAAAA" };
    static const size_t word[] = { 9, 8 };      /* through the second dash */
    for (int i = 0; i < 2; i++) {
        size_t n = strlen(made_up[i]);
        const char *p = s + (len > n ? len - n : 0);
        /* The shape's 'A' also stands inside the word itself. */
        if (len > n && !strncmp(p, made_up[i], word[i]) &&
            shape(p + word[i], made_up[i] + word[i])) return len - n;
    }
    if (len > 5 && !strcmp(s + len - 3, "-PC")) {
        s[len - 3] = 0;
        dash = strrchr(s, '-');
        if (dash && dash != s && dash[1]) return (size_t)(dash - s);
    }
    return 0;
}

SaveCopyKind save_copy_name(const char *name, char *original, size_t n)
{
    char stem[1024];
    const char *dot = strrchr(name, '.');
    size_t len = dot ? (size_t)(dot - name) : strlen(name);
    if (n) original[0] = 0;
    if (!dot || len == 0 || len >= sizeof stem) return SAVE_COPY_NONE;
    memcpy(stem, name, len);
    stem[len] = 0;

    SaveCopyKind kind = SAVE_COPY_CONFLICT;
    size_t keep = bracketed(stem, len);
    if (!keep) keep = marked(stem);
    if (!keep) {
        kind = SAVE_COPY_POSSIBLE;
        keep = computer(stem, len);
    }
    if (!keep) return SAVE_COPY_NONE;
    if (keep + strlen(dot) >= n) { if (n) original[0] = 0; return SAVE_COPY_NONE; }
    memcpy(original, stem, keep);
    strcpy(original + keep, dot);
    return kind;
}

/* ---- in a folder -------------------------------------------------------- */

typedef struct Search {
    const char *base;           /* looking for copies of this */
    struct {
        char first[1024];       /* in alphabetical order, so that it is stable */
        int count;
    } found[SAVE_COPY_POSSIBLE + 1];
} Search;

static int search_one(void *user, const char *name)
{
    Search *s = (Search *)user;
    char original[1024];
    SaveCopyKind kind = save_copy_name(name, original, sizeof original);
    if (!kind || !same(original, s->base, sizeof original)) return 0;
    if (!s->found[kind].count++ || strcmp(name, s->found[kind].first) < 0)
        snprintf(s->found[kind].first, sizeof s->found[kind].first, "%s", name);
    return 0;
}

SaveCopyKind save_copy_notice(const char *path, char *out, size_t n)
{
    char dir[HOST_PATH_MAX], original[1024], beside[HOST_PATH_MAX];
    const char *base = host_path_base(path);
    if (!host_path_dir(path, dir, sizeof dir)) return SAVE_COPY_NONE;

    SaveCopyKind kind = save_copy_name(base, original, sizeof original);
    int len = snprintf(beside, sizeof beside, "%s/%s", dir, original);
    int there = kind && len > 0 && (size_t)len < sizeof beside &&
                host_path_kind(beside) == HOST_PATH_FILE;
    if (kind == SAVE_COPY_CONFLICT || there) {
        snprintf(out, n, kind == SAVE_COPY_POSSIBLE
            ? host_text("sync.may_be_copy", "'%s' may be a second version of '%s', "
                        "made by a sync program.")
            : there
            ? host_text("sync.is_copy", "'%s' looks like a second version of '%s', "
                        "made by a sync program.")
            : host_text("sync.is_copy_alone", "'%s' looks like a second version of "
                        "'%s', made by a sync program.  The other one is not here."),
            base, original);
        return kind;
    }

    static Search s;
    memset(&s, 0, sizeof s);
    s.base = base;
    (void)host_list_dir(dir, search_one, &s);
    kind = s.found[SAVE_COPY_CONFLICT].count ? SAVE_COPY_CONFLICT : SAVE_COPY_POSSIBLE;
    int count = s.found[kind].count;
    if (!count) return SAVE_COPY_NONE;
    snprintf(out, n, count == 1
        ? host_text("sync.has_copy", "Beside '%s' there is '%s'.")
        : host_text("sync.has_copies", "Beside '%s' there are '%s' and %d more."),
        base, s.found[kind].first, count - 1);
    return kind;
}

/* ---- why not ------------------------------------------------------------ */

static int folder_gone(const char *path, char *dir)
{
    return host_path_dir(path, dir, HOST_PATH_MAX) &&
           host_path_kind(dir) != HOST_PATH_DIR;
}

static void problem(const char *path, int err, char *out, size_t n)
{
    char dir[HOST_PATH_MAX];
    if (folder_gone(path, dir))
        snprintf(out, n, host_text("sync.no_folder", "the folder '%s' is not "
                 "available.  Connect its drive, or start the program that provides it"),
                 dir);
    else if (err == EBUSY)
        snprintf(out, n, "%s", host_text("sync.busy", "another program, such as a "
                 "sync program, is using the file.  Wait a moment and try again"));
    else
        snprintf(out, n, "%s", err ? strerror(err)
                                   : host_text("sync.unknown", "unknown reason"));
}

void save_write_problem(const char *path, int err, char *out, size_t n)
{
    problem(path, err, out, n);
}

int save_read_fault(void)
{
    const char *s = getenv("SIMEARTH_SAVE_FAULT");
    if (!s || (strcmp(s, "read") && strcmp(s, "read-online"))) return 0;
    errno = EIO;
    return 1;
}

int save_online_only(const char *path)
{
    HostStat st;
    const char *s = getenv("SIMEARTH_SAVE_FAULT");
    return host_stat(path, &st) && st.kind == HOST_PATH_FILE &&
           (st.online_only || (s && !strcmp(s, "read-online")));
}

void save_read_problem(const char *path, int err, char *out, size_t n)
{
    if (err != EBUSY && save_online_only(path))
        snprintf(out, n, "%s", host_text("sync.online_only", "the file is stored "
                 "online only and could not be downloaded.  Check the connection and "
                 "the sync program, or make the file available offline"));
    else
        problem(path, err, out, n);
}
