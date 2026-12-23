/* recents.c - see recents.h. */
#include "recents.h"

#include "guest_state.h"
#include "host_path.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_paths.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define HEADER "# Planets that Lovelock saved or loaded last.  Lovelock rewrites this file.\n"

static struct {
    char file[HOST_PATH_MAX];
    char path[RECENTS_MAX][HOST_PATH_MAX];
    int count;
    int off;
    unsigned revision;
} g;

/* ---- the list ----------------------------------------------------------- */

static int same_path(const char *a, const char *b)
{
#ifdef _WIN32
    static wchar_t wa[HOST_PATH_MAX], wb[HOST_PATH_MAX];
    if (host_text_wide(a, wa, HOST_PATH_MAX) && host_text_wide(b, wb, HOST_PATH_MAX))
        return CompareStringOrdinal(wa, -1, wb, -1, TRUE) == CSTR_EQUAL;
#endif
    return strcmp(a, b) == 0;
}

static int find(const char *path)
{
    for (int i = 0; i < g.count; i++)
        if (same_path(g.path[i], path)) return i;
    return -1;
}

static void drop(int i)
{
    g.count--;
    memmove(g.path[i], g.path[i + 1], (size_t)(g.count - i) * sizeof g.path[0]);
}

static void load(void)
{
    static char line[HOST_PATH_MAX + 2];
    if (!g.file[0]) return;             /* what is in memory is all there is */
    g.count = 0;
    FILE *f = host_fopen(g.file, "rb");
    if (!f) return;
    /* A file that is no list of ours cannot keep us here for long. */
    for (int n = 0; n < 200 && g.count < RECENTS_MAX && fgets(line, sizeof line, f); n++) {
        size_t len = strcspn(line, "\r\n");
        int whole = line[len] != '\0' || feof(f);
        line[len] = '\0';
        if (!whole) {                   /* too long: skip the rest of it */
            int c;
            while ((c = fgetc(f)) != '\n' && c != EOF) { }
            continue;
        }
        if (len < HOST_PATH_MAX && line[0] != '#' && host_path_is_rooted(line) &&
            find(line) < 0)
            memcpy(g.path[g.count++], line, len + 1);
    }
    fclose(f);
}

static int store(void)
{
    static char temp[HOST_PATH_MAX];
    g.revision++;
    if (!g.file[0]) return 0;
    FILE *f = save_temp_name(g.file, temp, sizeof temp) ? host_fopen_new(temp) : NULL;
    int ok = f != NULL;
    if (f) {
        fputs(HEADER, f);
        for (int i = 0; i < g.count; i++) fprintf(f, "%s\n", g.path[i]);
        ok = !ferror(f);
        if (fclose(f) != 0) ok = 0;
        if (ok) ok = host_replace(temp, g.file);
        if (!ok) host_remove(temp);
    }
    if (!ok) fprintf(stderr, "[RECENT] cannot write '%s': %s\n", g.file, strerror(errno));
    return ok ? 0 : -1;
}

void recents_init(const char *file)
{
    unsigned revision = g.revision;
    memset(&g, 0, sizeof g);
    g.revision = revision + 1;
    if (strlen(file) < sizeof g.file) strcpy(g.file, file);
    load();
}

void recents_enable(int on)
{
    if (g.off == !on) return;
    g.off = !on;
    g.revision++;
}

int recents_enabled(void) { return !g.off; }
int recents_count(void) { return g.off ? 0 : g.count; }
unsigned recents_revision(void) { return g.revision; }

const char *recents_path(int i)
{
    return i >= 0 && i < recents_count() ? g.path[i] : NULL;
}

/* Lovelock's own copies, which it names and rotates itself. */
static int is_own_copy(const char *path)
{
    static const SaveDirKind own[] = { SAVE_DIR_QUICK, SAVE_DIR_AUTOSAVES, SAVE_DIR_BACKUPS };
    static char dir[HOST_PATH_MAX], rel[HOST_PATH_MAX], full[HOST_PATH_MAX];
    if (!host_path_dir(path, dir, sizeof dir)) return 0;
    for (int i = 0; i < 3; i++)
        if (save_dir_path(own[i], rel, sizeof rel) &&
            host_path_abs(rel, full, sizeof full) && same_path(dir, full)) return 1;
    return 0;
}

void recents_note(const char *path)
{
    static char full[HOST_PATH_MAX];
    if (g.off || !path || !*path || !host_path_abs(path, full, sizeof full) ||
        strpbrk(full, "\r\n") || is_own_copy(full)) return;
    load();                             /* another Lovelock may have added some */
    int i = find(full);
    if (i == 0 && !strcmp(g.path[0], full)) return;
    if (i < 0) i = g.count < RECENTS_MAX ? g.count++ : RECENTS_MAX - 1;
    memmove(g.path[1], g.path[0], (size_t)i * sizeof g.path[0]);
    strcpy(g.path[0], full);
    (void)store();
}

int recents_remove(const char *path)
{
    static char gone[HOST_PATH_MAX];    /* path may point into the list */
    snprintf(gone, sizeof gone, "%s", path);
    load();
    int i = find(gone);
    if (i < 0) return 0;
    drop(i);
    return store();
}

int recents_clear(void)
{
    g.count = 0;
    return store();
}

/* ---- what an entry is --------------------------------------------------- */

static void describe(const PlaMeta *m, RecentInfo *out)
{
    GuestState s;
    memset(&s, 0, sizeof s);
    s.planet_loaded = 1;
    s.timescale = m->scene_selector;
    memcpy(s.planet_name, m->name, sizeof m->name);
    s.scenario_id = m->scenario_id;
    s.time_age = m->clock_age;
    s.time_fraction = m->clock_fraction;
    s.time_digit = m->clock_digit;
    guest_state_format_name(&s, out->planet, sizeof out->planet);
    guest_state_format_clock(&s, out->date, sizeof out->date);
    const char *type = guest_scenario_name(m->scenario_id);
    snprintf(out->type, sizeof out->type, "%s", type ? type : "");
}

RecentState recents_check(const char *path, RecentInfo *out)
{
    HostStat st;
    PlaMeta meta;
    size_t size;
    memset(out, 0, sizeof *out);
    if (!host_stat(path, &st))
        return out->state = errno == ENOENT || errno == ENOTDIR ? RECENT_MISSING
                                                                : RECENT_UNREADABLE;
    out->mtime = st.mtime;
    if (st.kind != HOST_PATH_FILE)
        return out->state = st.kind == HOST_PATH_ABSENT ? RECENT_MISSING :
                            st.kind == HOST_PATH_ERROR ? RECENT_UNREADABLE
                                                       : RECENT_DAMAGED;
    if (st.online_only) return out->state = RECENT_ONLINE_ONLY;
    uint8_t *data = pla_file_read(path, &size);
    if (!data) return out->state = RECENT_UNREADABLE;
    out->file_errors = pla_load_check(data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size,
                                      &meta);   /* as when loading */
    free(data);
    if (out->file_errors) return out->state = RECENT_DAMAGED;
    describe(&meta, out);
    return out->state = RECENT_OK;
}

const char *recents_state_text(RecentState state)
{
    switch (state) {
        case RECENT_MISSING: return host_text("recents.missing", "File not found");
        case RECENT_DAMAGED: return host_text("recents.damaged", "Damaged or not a planet");
        case RECENT_UNREADABLE: return host_text("recents.unreadable", "Cannot be read now");
        case RECENT_ONLINE_ONLY:
            return host_text("recents.online", "Only stored online");
        case RECENT_OK: break;
    }
    return "";
}