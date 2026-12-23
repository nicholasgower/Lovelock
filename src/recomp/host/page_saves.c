/* page_saves.c - see page_saves.h. */
#include "page_saves.h"

#include "guest_map_view.h"
#include "host_clipboard.h"
#include "host_path.h"
#include "host_text.h"
#include "map_palette.h"
#include "save_paths.h"
#include "save_restore.h"
#include "save_retention.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define READ_PER_POLL 2         /* files, 41 KB each */
#define FIRST_BUTTON SAVES_LOAD
#define TILE_W (SAVE_MAP_W + 12)
#define TILE_H (SAVE_MAP_H + 32)
#define TILE_LOW_H (SAVE_MAP_H + 18)     /* without the date, for a low view */
#define SIDE_W (SAVE_MAP_W + 104)

typedef enum Sort { SORT_NEWEST = 0, SORT_FILE, SORT_PLANET, SORTS } Sort;

static struct {
    HostPages *pages;
    HostSavesHost host;
    SaveKind tab;
    Sort sort;
    int grid;
    const SaveEntry *row[SAVE_CATALOG_MAX];     /* shown, in order */
    int rows;
    int unread;                 /* files are still being read */
    uint32_t selected;          /* SaveEntry.id, or 0 */
    int area, hover, hover_tab;
    HwList list;                /* a row holds cols entries */
    int cols, tile_h;
    HwView view;                /* last laid out */
    char search[64];
    HwTextField find;
    SavesAsk ask;
    int ask_focus, ask_hover;   /* 0 Cancel, 1 do it, 2 the other way */
    char name[128];
    HwTextField rename;
    SaveArchiveList clean;      /* the preview that the player is asked about */
    char clean_text[900];
    int skip_space;             /* the space that pressed a button */
    char message[400];
    int is_error;
} g;

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%.399s", text);
    g.is_error = is_error;
}

static void log_file(const char *what, const char *path)
{
    char line[HOST_PATH_MAX + 64];
    snprintf(line, sizeof line, "[UI] saves_%s '%s'", what, path);
    if (g.host.log) g.host.log(g.host.user, line);
}

/* ---- the rows ------------------------------------------------------------ */

static int lower(int c) { return c < 0x80 ? tolower(c) : c; }

static int compare_text(const char *a, const char *b)
{
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) { a++; b++; }
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}

static int contains(const char *text, const char *part, size_t n)
{
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i] &&
               lower((unsigned char)text[i]) == lower((unsigned char)part[i])) i++;
        if (i == n) return 1;
    }
    return 0;
}

/* Every word has to be in the name, the planet's name or its type. */
static int matches(const SaveEntry *e)
{
    char label[300];
    save_entry_label(e, label, sizeof label);
    for (const char *p = g.search; *p; ) {
        size_t n = strcspn(p, " ");
        if (n && !contains(label, p, n) && !contains(e->planet, p, n) &&
            !(save_entry_loadable(e) && !e->online_only &&
              contains(save_entry_scenario(e), p, n))) return 0;
        p += n;
        while (*p == ' ') p++;
    }
    return 1;
}

static int compare_rows(const void *x, const void *y)
{
    const SaveEntry *a = *(const SaveEntry *const *)x;
    const SaveEntry *b = *(const SaveEntry *const *)y;
    int d = 0;
    if (g.sort == SORT_PLANET) {
        d = !a->planet[0] - !b->planet[0];          /* unnamed ones last */
        if (!d) d = compare_text(a->planet, b->planet);
    }
    if (!d && g.sort != SORT_NEWEST)
        d = compare_text(host_path_base(a->path), host_path_base(b->path));
    if (!d) d = (a->when < b->when) - (a->when > b->when);
    if (!d) d = compare_text(a->path, b->path);
    /* Backups made within a second: their names count on. */
    if (g.sort == SORT_NEWEST && a->when == b->when && a->kind == SAVE_KIND_BACKUP) d = -d;
    return d ? d : (a->id > b->id) - (a->id < b->id);
}

static int row_of(uint32_t id)
{
    for (int i = 0; id && i < g.rows; i++) if (g.row[i]->id == id) return i;
    return -1;
}

static void show_selected(void)
{
    int i = row_of(g.selected);
    if (i >= 0 && g.cols) hw_list_show(&g.list, i / g.cols);
}

/* near is the row to select if the selected file is not shown any more. */
static void rebuild(int near)
{
    g.rows = g.unread = 0;
    for (int i = 0; i < save_catalog_count(); i++) {
        const SaveEntry *e = save_catalog_at(i);
        if (!e->read) g.unread = 1;
        if (e->kind == g.tab && matches(e)) g.row[g.rows++] = e;
    }
    qsort((void *)g.row, (size_t)g.rows, sizeof g.row[0], compare_rows);
    if (row_of(g.selected) < 0) {
        if (near >= g.rows) near = g.rows - 1;
        g.selected = g.rows ? g.row[near < 0 ? 0 : near]->id : 0;
    }
    g.view.w = 0;               /* show the selected row at the next layout */
}

static const char *current_file(void)
{
    const char *s = g.host.current_file ? g.host.current_file(g.host.user) : "";
    return s ? s : "";
}

static void rescan(void)
{
    int near = row_of(g.selected);
    save_catalog_scan(current_file());
    rebuild(near);
}

static int is_current(const SaveEntry *e)
{
    char a[HOST_PATH_MAX], b[HOST_PATH_MAX];
    const char *now = current_file();
    return *now && host_path_resolve(now, a, sizeof a) &&
           host_path_resolve(e->path, b, sizeof b) && !strcmp(a, b);
}

static const SaveEntry *selected(void) { return save_catalog_find(g.selected); }

/* ---- texts --------------------------------------------------------------- */

static void tab_names(const char *out[SAVE_KINDS], int compact)
{
    out[SAVE_KIND_PLANET] = host_text("saves.tab_planets", "Planets");
    out[SAVE_KIND_QUICK] = compact ? host_text("saves.tab_quick_short", "Quick")
                                   : host_text("saves.tab_quick", "Quick saves");
    out[SAVE_KIND_AUTOSAVE] = compact ? host_text("saves.tab_auto_short", "Auto")
                                      : host_text("saves.tab_auto", "Autosaves");
    out[SAVE_KIND_BACKUP] = host_text("saves.tab_backups", "Backups");
}

static const char *sort_name(int sort)
{
    return sort == SORT_NEWEST ? host_text("saves.newest", "Newest first") :
           sort == SORT_FILE ? host_text("saves.by_file", "By file name") :
                               host_text("saves.by_planet", "By planet");
}

static const char *view_name(int grid)
{
    return grid ? host_text("saves.as_list", "List") : host_text("saves.as_grid", "Grid");
}

/* These tabs have no use for Rename, so Clean up has its place: the row of buttons
 * is full in small windows. */
static int can_clean(void)
{
    return g.tab == SAVE_KIND_AUTOSAVE || g.tab == SAVE_KIND_BACKUP;
}

static const char *button_name(int area, int compact)
{
    switch (area) {
    case SAVES_SORT: return sort_name(g.sort);
    case SAVES_VIEW: return view_name(g.grid);
    case SAVES_LOAD: return host_text("saves.load", "Load");
    case SAVES_COPY:
        if (g.tab == SAVE_KIND_BACKUP)
            return compact ? host_text("saves.restore_short", "Restore")
                           : host_text("saves.restore", "Restore");
        if (compact) return host_text("saves.copy_short", "Copy");
        return g.tab == SAVE_KIND_PLANET ?
            host_text("saves.duplicate", "Duplicate") :
            host_text("saves.to_planets", "Copy to Planets");
    case SAVES_RENAME:
        if (!can_clean()) return host_text("saves.rename", "Rename");
        return compact ? host_text("saves.clean_short", "Clean")
                       : host_text("saves.clean", "Clean up");
    case SAVES_TRASH:
        return compact ? host_text("saves.trash_short", "Trash")
                       : host_text("saves.trash", "Move to trash");
    case SAVES_REVEAL:
        return compact ? host_text("saves.reveal_short", "Folder")
                       : host_text("saves.reveal", "Show in folder");
    default: return host_text("saves.close", "Close");
    }
}

/* Whether a button does something for the selected file. */
static int enabled(int area)
{
    const SaveEntry *e = selected();
    switch (area) {
    case SAVES_LOAD: case SAVES_COPY: return save_entry_loadable(e);
    case SAVES_RENAME: return can_clean() || (e && e->kind == SAVE_KIND_PLANET);
    case SAVES_TRASH: case SAVES_REVEAL: return e != NULL;
    default: return 1;
    }
}

static void file_date(int64_t when, char *out, size_t n)
{
    time_t t = (time_t)when;
    struct tm *lt = localtime(&t);
    if (!lt || !strftime(out, n, "%Y-%m-%d %H:%M", lt)) snprintf(out, n, "?");
}

static const char *empty_text(void)
{
    if (save_catalog_failed(g.tab))
        return host_text("saves.no_folder", "This folder cannot be opened right now.  "
                         "Is its drive connected?");
    if (g.search[0])
        return host_text("saves.no_match", "Nothing matches your search.");
    switch (g.tab) {
    case SAVE_KIND_QUICK:
        return host_text("saves.no_quick", "There are no quick saves yet.");
    case SAVE_KIND_AUTOSAVE:
        return host_text("saves.no_auto", "There are no autosaves yet.  To "
                         "have some, turn on Autosave in the settings, on the Saves tab.");
    case SAVE_KIND_BACKUP:
        if (!save_backup_enabled())
            return host_text("saves.backups_off", "Save backups is off, so no backups are "
                             "made.  To keep the old file when a save replaces it, turn "
                             "it on in the settings, on the Saves tab.");
        return host_text("saves.no_backups", "There are no backups yet.  Lovelock makes "
                         "one when a save replaces a planet file.");
    default:
        return host_text("saves.no_planets", "There are no saved planets here yet.");
    }
}

static const char *planet_name(const SaveEntry *e)
{
    return e->planet[0] ? e->planet : save_entry_scenario(e);
}

static void age_text(int64_t when, char *out, size_t n)
{
    long long min = ((long long)time(NULL) - when) / 60;
    if (min < 1) snprintf(out, n, "%s", host_text("saves.age_now", "just now"));
    else if (min < 120)
        snprintf(out, n, host_text("saves.age_minutes", "%lld min ago"), min);
    else if (min < 48 * 60)
        snprintf(out, n, host_text("saves.age_hours", "%lld hours ago"), min / 60);
    else
        snprintf(out, n, host_text("saves.age_days", "%lld days ago"), min / (24 * 60));
}

/* The end of a path, which tells more than its start, in at most cols columns. */
static void path_tail(const char *path, int cols, char *out, size_t n)
{
    int skip = hw_text_cols(path) - cols;
    if (skip <= 0) {
        snprintf(out, n, "%s", path);
        return;
    }
    for (skip += 3; skip > 0 && *path; skip--) (void)hw_utf8_next(&path);
    snprintf(out, n, "...%s", path);
}

/* Where a backup came from, when and why.  The list has the date. */
static void backup_text(const SaveEntry *e, int brief, int path_cols, char *out, size_t n)
{
    char label[300], date[32], age[40], full[HOST_PATH_MAX], dir[HOST_PATH_MAX];
    save_entry_label(e, label, sizeof label);
    file_date(e->when, date, sizeof date);
    age_text(e->when, age, sizeof age);
    if (brief) {
        snprintf(out, n, "%s (%s)", date, age);
        return;
    }
    if (e->origin && host_path_dir(e->origin, full, sizeof full))
        path_tail(full, path_cols, dir, sizeof dir);
    else
        snprintf(dir, sizeof dir, "%s", host_text("saves.not_known", "not known"));
    snprintf(out, n, host_text("saves.backup_facts",
             "Backup of %s\nMade %s, %lu KB\n%s\nFrom: %s"), label, age,
             (unsigned long)((e->size + 1023) / 1024),
             e->why == SAVE_BACKUP_SAVED ? host_text("saves.why_saved", "A save replaced it.") :
             e->why == SAVE_BACKUP_RESTORED ? host_text("saves.why_restored",
                                                        "Restoring replaced it.") :
             host_text("saves.why_unknown", "Made by an older Lovelock."), dir);
}

/* How many backups there are of a planet. */
static int backups_of(const SaveEntry *e)
{
    char full[HOST_PATH_MAX];
    int n = 0;
    if (!host_path_abs(e->path, full, sizeof full)) return 0;
    for (int i = 0; i < save_catalog_count(); i++) {
        const SaveEntry *b = save_catalog_at(i);
        /* DOS names: the game may have written the same file in capitals. */
        n += b->kind == SAVE_KIND_BACKUP && b->origin && !compare_text(b->origin, full);
    }
    return n;
}

/* What is known about a file, in lines of cols columns.  Short texts keep to two of
 * them.  A folder is cut to path_cols. */
static HwColor describe(const SaveEntry *e, int brief, int cols, int path_cols, char *out,
                        size_t n)
{
    char clock[64], date[32], full[HOST_PATH_MAX], dir[HOST_PATH_MAX];
    char more[HOST_PATH_MAX + 500];
    int backup = e->kind == SAVE_KIND_BACKUP;
    file_date(e->mtime, date, sizeof date);
    if (backup) backup_text(e, brief, path_cols, more, sizeof more);
    save_entry_clock(e, clock, sizeof clock);
    if (!e->read) {
        snprintf(out, n, "%s", host_text("saves.reading", "Reading..."));
        return HW_COL_TEXT_MUTED;
    }
    if (e->online_only) {
        snprintf(out, n, "%s", host_text("saves.online", "Stored online only.  Loading "
                 "it downloads it first."));
        return HW_COL_TEXT_MUTED;
    }
    if (e->errors) {
        const char *why = save_entry_problem(e);
        int room = !brief || hw_text_wrap_count(why, cols) < 2;
        snprintf(out, n, "%s%s%s", why, backup && room ? "\n" : "",
                 backup && room ? more : "");
        return HW_COL_TEXT_ERROR;
    }
    /* A planet can be named after its type. */
    const char *name = planet_name(e), *type = save_entry_scenario(e);
    int same = !strcmp(name, type);
    if (brief) {
        snprintf(out, n, "%s%s%s\n%s", name, same ? "" : ", ", same ? "" : type,
                 backup ? more : clock);
        return HW_COL_TEXT;
    }
    if (!host_path_dir(e->path, full, sizeof full) || !strcmp(full, "."))
        snprintf(full, sizeof full, "%s", host_text("saves.save_folder", "Save folder"));
    path_tail(full, path_cols, dir, sizeof dir);
    int k = snprintf(out, n, "%s\n%s%s%s\n%s", name, same ? "" : type, same ? "" : "\n",
                     clock, backup ? "" : "\n");
    if (k < 0 || (size_t)k >= n) return HW_COL_TEXT;
    if (backup) {
        snprintf(out + k, n - (size_t)k, "%s", more);
        return HW_COL_TEXT;
    }
    int copies = e->kind == SAVE_KIND_PLANET ? backups_of(e) : 0;
    if (copies) {
        int m = snprintf(out + k, n - (size_t)k, host_text("saves.backup_count",
                         "Backups: %d\n"), copies);
        if (m > 0 && (size_t)m < n - (size_t)k) k += m;
    }
    snprintf(out + k, n - (size_t)k, host_text("saves.file_facts",
             "File date: %s\nIn: %s%s"), date, dir,
             is_current(e) ? host_text("saves.playing", "\nYou are playing this file.")
                           : "");
    return HW_COL_TEXT;
}

/* describe() for a box of cols x lines: a long folder loses its start. */
static HwColor describe_in(const SaveEntry *e, int brief, int cols, int lines, char *out,
                           size_t n)
{
    int room = HOST_PATH_MAX;
    HwColor col = describe(e, brief, cols, room, out, n);
    while (!brief && hw_text_wrap_count(out, cols) > lines && room > cols) {
        room = room > 5 * cols ? 5 * cols : room - cols;
        if (room <= cols) room = cols - 7;      /* after "From: " */
        col = describe(e, brief, cols, room, out, n);
    }
    /* "From: " is longer in some languages. */
    while (!brief && hw_text_wrap_count(out, cols) > lines && room > 12) {
        if (room > cols - 7) room = cols - 7;
        else room -= 2;
        col = describe(e, brief, cols, room, out, n);
    }
    /* Still too long: the folder, in the last line, matters least. */
    char *last = strrchr(out, '\n');
    if (!brief && last && hw_text_wrap_count(out, cols) > lines) *last = '\0';
    return col;
}

/* ---- layout (logical px) ------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, tabs, list, side, hint;
    HwRect area[SAVES_AREAS];           /* SAVES_SEARCH and up */
    HwFont font;
    int compact, brief;                 /* side is two lines below the list */
    int short_names;                    /* of the buttons */
    int line;
} Layout;

static void layout(HwView v, Layout *lo)
{
    memset(lo, 0, sizeof *lo);
    int compact = v.w < 560 || v.h < 300;
    int margin = compact ? 4 : 10, pad = compact ? 5 : 8, gap = 4;
    lo->compact = compact;
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->line = (int)lo->font + 2;
    int bar = (int)lo->font + (compact ? 4 : 6);
    int w = v.w - 2 * margin, h = v.h - 2 * margin;
    if (w > 760) w = 760;
    if (h > 520) h = 520;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect in = hw_rect_inset(p, pad, compact ? 4 : 6);
    lo->panel = p;
    HwRect title = { in.x, in.y, in.w, (int)lo->font };
    HwRect tabs = { in.x, title.y + lo->line + 2, in.w, compact ? 14 : HW_TAB_H };
    lo->title = title;
    lo->tabs = tabs;

    int y = tabs.y + tabs.h + gap, x = in.x + in.w;
    for (int a = SAVES_VIEW; a >= SAVES_SORT; a--) {
        /* Wide enough for every name, so that they stay in place. */
        int cols = 0;
        for (int i = 0; i < (a == SAVES_SORT ? 3 : 2); i++) {
            int n = hw_text_cols(a == SAVES_SORT ? sort_name(i) : view_name(i));
            if (n > cols) cols = n;
        }
        int bw = cols * HW_FONT_W + (compact ? 6 : 16);
        HwRect b = { x - bw, y, bw, bar };
        lo->area[a] = b;
        x = b.x - gap;
    }
    HwRect find = { in.x, y, x - in.x, bar };
    lo->area[SAVES_SEARCH] = find;

    HwRect hint = { in.x, in.y + in.h - (int)lo->font, in.w, (int)lo->font };
    lo->hint = hint;
    int by = hint.y - gap - bar, n = SAVES_AREAS - FIRST_BUTTON;
    int between = compact ? 2 : gap, spare = 0;
    for (lo->short_names = compact; ; lo->short_names = 1) {
        spare = in.w - (n - 1) * between;
        for (int a = FIRST_BUTTON; a < SAVES_AREAS; a++)
            spare -= hw_text_cols(button_name(a, lo->short_names)) * HW_FONT_W + 4;
        if (spare >= 0 || lo->short_names) break;
    }
    int extra = spare > 0 ? spare / n : 0;
    if (extra > 20) extra = 20;
    x = in.x;
    for (int a = FIRST_BUTTON; a < SAVES_AREAS; a++) {
        HwRect b = { x, by, hw_text_cols(button_name(a, lo->short_names)) * HW_FONT_W +
                     4 + extra, bar };
        lo->area[a] = b;
        x += b.w + between;
    }

    int top = y + bar + gap, room = by - gap - top;
    lo->brief = compact || g.grid;
    HwRect list = { in.x, top, in.w, room }, side = list;
    if (lo->brief) {
        int lines = 2, most = (room - gap) / lo->line - 1;
        if (g.message[0] && !g.ask) lines = hw_text_wrap_count(g.message, in.w / HW_FONT_W);
        if (lines > most) lines = most;         /* one row of the list stays */
        if (lines < 2) lines = 2;
        side.h = lines * lo->line;
        list.h -= side.h + gap;
        side.y = list.y + list.h + gap;
        if (g.grid && list.h < TILE_LOW_H && !g.message[0]) {
            list.h += side.h + gap;     /* room for a whole tile instead */
            side.h = 0;
        }
    } else {
        side.w = SIDE_W;
        side.x = in.x + in.w - side.w;
        list.w -= side.w + gap;
    }
    if (list.h < 10) list.h = 10;
    lo->list = list;
    lo->side = side;
    g.cols = g.grid ? (list.w - HW_SCROLLBAR_W) / TILE_W : 1;
    if (g.cols < 1) g.cols = 1;
    g.tile_h = list.h < TILE_H ? TILE_LOW_H : TILE_H;
    hw_list_layout(&g.list, list, (g.rows + g.cols - 1) / g.cols,
                   g.grid ? g.tile_h : lo->line + (compact ? 1 : 2));
    if (v.w != g.view.w || v.h != g.view.h) {
        g.view = v;
        show_selected();
    }
}

/* The rect of entry i.  Returns 1 if any of it is visible. */
static int entry_rect(int i, HwRect *out)
{
    int visible = hw_list_row(&g.list, i / g.cols, out);
    if (g.grid) {
        out->x += i % g.cols * TILE_W;
        out->w = TILE_W - 4;
        out->h = g.tile_h - (g.tile_h == TILE_H ? 4 : 2);
    }
    return visible;
}

static int entry_hit(int x, int y)
{
    int line = hw_list_hit(&g.list, x, y);
    for (int i = line * g.cols; line >= 0 && i < g.rows && i < (line + 1) * g.cols; i++) {
        HwRect r;
        if (entry_rect(i, &r) && hw_rect_contains(&r, x, y)) return i;
    }
    return -1;
}

typedef struct AskLayout {
    HwRect panel, title, body, field, button[3];    /* see g.ask_focus */
    HwFont font;
    char text[HOST_PATH_MAX + 700];
} AskLayout;

static const char *ask_title(void)
{
    return g.ask == SAVES_ASK_NAME ? host_text("saves.ask_name", "New name") :
           g.ask == SAVES_ASK_TRASH ? host_text("saves.ask_trash", "Move to trash?") :
           g.ask == SAVES_ASK_RESTORE ? host_text("saves.ask_restore", "Restore and load?") :
           g.ask == SAVES_ASK_CLEAN ? host_text("saves.ask_clean", "Clean up?") :
           g.ask == SAVES_ASK_CLEAN_NONE ? host_text("saves.clean", "Clean up") :
                                      host_text("saves.ask_delete", "Delete for good?");
}

/* The file a backup came from, if Restore may put it back there. */
static const char *restore_place(const SaveEntry *e)
{
    char why[300];
    return e && e->origin && save_path_check(e->origin, g.host.game_dir, why, sizeof why)
        ? e->origin : NULL;
}

/* Buttons from left to right. */
static int ask_order(int out[3])
{
    int n = 0;
    if (g.ask != SAVES_ASK_CLEAN_NONE &&
        (g.ask != SAVES_ASK_RESTORE || restore_place(selected()))) out[n++] = 1;
    if (g.ask == SAVES_ASK_RESTORE) out[n++] = 2;
    out[n++] = 0;
    return n;
}

static void ask_move(int dir)
{
    int order[3], n = ask_order(order), at = 0;
    for (int i = 0; i < n; i++) if (order[i] == g.ask_focus) at = i;
    g.ask_focus = order[(at + dir + n) % n];
}

static const char *ask_button(int which)
{
    if (which == 0)
        return g.ask == SAVES_ASK_CLEAN_NONE ? host_text("saves.close", "Close")
                                             : host_text("saves.cancel", "Cancel");
    if (which == 2) return host_text("saves.new_file", "New file");
    if (g.ask == SAVES_ASK_RESTORE) return host_text("saves.put_back", "Put it back");
    return g.ask == SAVES_ASK_NAME ? host_text("saves.rename", "Rename") :
           g.ask == SAVES_ASK_TRASH ? host_text("saves.trash", "Move to trash") :
                                      host_text("saves.delete", "Delete");
}

/* The path is cut to path_cols. */
static void ask_body(int path_cols, char *out, size_t n)
{
    const SaveEntry *e = selected();
    char label[300] = "";
    const char *playing = "";
    if (g.ask == SAVES_ASK_CLEAN || g.ask == SAVES_ASK_CLEAN_NONE) {
        snprintf(out, n, "%s", g.clean_text);
        return;
    }
    if (e) {
        save_entry_label(e, label, sizeof label);
        if (is_current(e))
            playing = host_text("saves.ask_playing", "  You are playing this file.  The "
                                "planet stays in the game until you leave it.");
    }
    if (g.ask == SAVES_ASK_NAME) {
        const char *note = host_text_field_note(&g.rename);
        snprintf(out, n, "%s", g.is_error && g.message[0] ? g.message :
                 *note ? note : host_text("saves.name_hint",
                 "The file stays in its folder and keeps its contents."));
    } else if (g.ask == SAVES_ASK_RESTORE) {
        const char *place = restore_place(e);
        char shown[HOST_PATH_MAX];
        if (place) path_tail(place, path_cols, shown, sizeof shown);
        if (!place)
            snprintf(out, n, "%s", host_text("saves.restore_new", "New file: a copy in "
                     "your save folder.  Nothing is replaced."));
        else
            snprintf(out, n, host_text("saves.restore_body", "Put it back: %s\n%s\n"
                     "New file: a copy in your save folder.  Nothing is replaced."), shown,
                     host_path_kind(place) == HOST_PATH_ABSENT ?
                     host_text("saves.restore_gone", "There is no such file now.") :
                     host_text("saves.restore_kept", "The file there now becomes a backup "
                               "first."));
    } else if (g.ask == SAVES_ASK_TRASH) {
        snprintf(out, n, host_text("saves.trash_body", "%s%s"), label, playing);
    } else {
        snprintf(out, n, host_text("saves.delete_body", "There is no trash for this "
                 "file, so it cannot be brought back: %s%s"), label, playing);
    }
}

static void ask_layout(HwView v, AskLayout *lo)
{
    int small = v.w < 380 || v.h < 240;
    int pad = small ? 6 : 14, bh = small ? 14 : 20, w = v.w - 16;
    memset(lo, 0, sizeof *lo);
    lo->font = small ? HW_FONT_8 : HW_FONT_14;
    if (w > 440) w = 440;
    int line = (int)lo->font + 2, inner = w - 2 * pad, cols = inner / HW_FONT_W;
    int max = (v.h - 2 * pad - 2 * bh - 2 * line - 20) / line, room = HOST_PATH_MAX, lines;
    for (;;) {
        ask_body(room, lo->text, sizeof lo->text);
        lines = hw_text_wrap_count(lo->text, cols);
        if (lines <= max || room <= cols) break;
        room = room > 12 * cols ? 12 * cols : room - cols;
    }
    while (g.ask == SAVES_ASK_CLEAN && lines > max && strrchr(lo->text, '\n')) {
        *strrchr(lo->text, '\n') = '\0';        /* the last ones matter least */
        lines = hw_text_wrap_count(lo->text, cols);
    }
    if (lines > max) lines = max;
    if (lines < 1) lines = 1;
    int field = g.ask == SAVES_ASK_NAME ? bh + 6 : 0;
    int h = pad + line + 4 + field + lines * line + 8 + bh + pad;
    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect r = { p.x + pad, p.y + pad, inner, (int)lo->font };
    lo->panel = p;
    lo->title = r;
    r.y += line + 4;
    r.h = bh;
    lo->field = r;
    r.y += field;
    r.h = lines * line;
    lo->body = r;
    int order[3], n = ask_order(order), bw = small ? 112 : 128, wide = 8 * (n - 1);
    if (bw > (inner - 8 * (n - 1)) / n) bw = (inner - 8 * (n - 1)) / n;
    /* A long name gets more room, if need be from the others. */
    for (int i = 0; i < n; i++) {
        int text = hw_text_cols(ask_button(order[i])) * HW_FONT_W + 4;
        wide += text > bw ? text : bw;
    }
    if (wide > inner) bw = 0;
    HwRect b = { p.x + w - pad, p.y + h - pad - bh, 0, bh };
    for (int i = n - 1; i >= 0; i--) {
        int text = hw_text_cols(ask_button(order[i])) * HW_FONT_W + 4;
        b.w = text > bw ? text : bw;
        b.x -= b.w;
        lo->button[order[i]] = b;
        b.x -= 8;
    }
}

/* ---- actions ------------------------------------------------------------- */

static void ask(SavesAsk what)
{
    g.ask = what;
    g.ask_focus = what == SAVES_ASK_NAME;
    if (what == SAVES_ASK_RESTORE && !restore_place(selected())) g.ask_focus = 2;
    g.ask_hover = -1;
    host_pages_question(g.pages);
}

static int do_load(const char *from, const char *label)
{
    char path[HOST_PATH_MAX];
    snprintf(path, sizeof path, "%s", from);
    log_file("load", path);
    /* Queued before a pause held for the pages ends, so that no time passes and
     * the question about unsaved progress stays honest. */
    if (g.host.load) g.host.load(g.host.user, path, label);
    return host_pages_close_all(g.pages);
}

static void do_copy(const SaveEntry *e)
{
    char name[300], dir[HOST_PATH_MAX], path[HOST_PATH_MAX], err[400], text[400];
    if (!save_dir_path(SAVE_DIR_PLAYER, dir, sizeof dir)) return;
    if (e->kind == SAVE_KIND_PLANET) {
        snprintf(name, sizeof name, "%s", host_path_base(e->path));
        name[strlen(name) - 4] = '\0';                  /* always .pla */
        (void)host_path_dir(e->path, dir, sizeof dir);
    } else {
        snprintf(name, sizeof name, "%s", planet_name(e));
    }
    if (!save_file_copy(e->path, dir, name, g.host.game_dir, path, sizeof path, err,
                        sizeof err)) {
        say(1, err);
        return;
    }
    log_file("copied", path);
    g.tab = SAVE_KIND_PLANET;
    g.search[0] = '\0';
    hw_field_init(&g.find, g.search, sizeof g.search, 0);
    rescan();
    for (int i = 0; i < g.rows; i++)
        if (!strcmp(host_path_base(g.row[i]->path), host_path_base(path)))
            g.selected = g.row[i]->id;
    g.view.w = 0;
    snprintf(text, sizeof text, host_text("saves.copied", "Copied to %s"),
             host_path_base(path));
    say(0, text);
}

static int do_restore(const SaveEntry *e, int as_new)
{
    char label[300], dir[HOST_PATH_MAX], path[HOST_PATH_MAX], err[HOST_PATH_MAX + 400];
    const char *place = restore_place(e);
    int ok;
    save_entry_label(e, label, sizeof label);
    if (as_new || !place) {
        size_t n = strlen(label);
        if (n > 4 && !compare_text(label + n - 4, ".pla")) label[n - 4] = '\0';
        if (!save_dir_path(SAVE_DIR_PLAYER, dir, sizeof dir)) return HOST_UI_EVENT_HANDLED;
        ok = save_file_copy(e->path, dir, label, g.host.game_dir, path, sizeof path, err,
                            sizeof err);
        snprintf(label, sizeof label, "%.299s", ok ? host_path_base(path) : "");
    } else {
        snprintf(path, sizeof path, "%s", place);
        ok = save_restore(e->path, path, g.host.game_dir, err, sizeof err);
    }
    if (!ok) {
        say(1, err);
        rescan();
        return HOST_UI_EVENT_HANDLED;
    }
    log_file("restored", path);
    return do_load(path, label);
}

static void start_rename(const SaveEntry *e)
{
    if (is_current(e)) {
        /* Save Planet would bring the old name back. */
        say(1, host_text("saves.rename_playing", "You are playing this file.  To rename "
                         "it, use Save planet as..."));
        return;
    }
    const char *base = host_path_base(e->path);
    snprintf(g.name, sizeof g.name, "%.*s", (int)strlen(base) - 4, base);
    hw_field_init(&g.rename, g.name, sizeof g.name, 0);
    g.rename.anchor = 0;                                /* typing replaces it */
    ask(SAVES_ASK_NAME);
}

static void do_reveal(const SaveEntry *e)
{
    char full[HOST_PATH_MAX], err[300] = "";
    if (!g.host.reveal || !host_path_abs(e->path, full, sizeof full) ||
        g.host.reveal(g.host.user, full, err, sizeof err) != 0)
        say(1, err[0] ? err : host_text("saves.no_reveal",
                                        "The folder cannot be shown on this system."));
    else log_file("revealed", full);
}

/* Add a line to clean_text. */
static void clean_line(const char *form, int count)
{
    size_t at = strlen(g.clean_text);
    snprintf(g.clean_text + at, sizeof g.clean_text - at, "%s", at ? "\n" : "");
    at = strlen(g.clean_text);
    snprintf(g.clean_text + at, sizeof g.clean_text - at, form, count);
}

static void clean_end(void)
{
    save_archive_free(&g.clean);
    memset(&g.clean, 0, sizeof g.clean);
}

/* Show what would go and why the rest stays.  Nothing is changed. */
static void ask_clean(void)
{
    SaveRetentionReport r;
    int fate[SAVE_FATE_RECENT + 1] = { 0 }, backups = 0;
    clean_end();
    g.clean_text[0] = '\0';
    if (g.tab == SAVE_KIND_BACKUP && !save_retention_backups_limited()) {
        snprintf(g.clean_text, sizeof g.clean_text, "%s", host_text("saves.clean_no_limit",
                 "There is no limit for backups, so all of them stay.\nTo set one, open the "
                 "settings, Saves tab: \"keep\" below Save backups, or \"Limit on copies\"."));
        ask(SAVES_ASK_CLEAN_NONE);
        return;
    }
    if (!save_retention_preview(&g.clean, &r)) {
        say(1, host_text("saves.clean_memory", "There is not enough memory to clean up."));
        return;
    }
    for (int i = 0; i < g.clean.n; i++) {
        const SaveArchiveItem *it = &g.clean.items[i];
        fate[it->fate]++;
        backups += it->fate == SAVE_FATE_REMOVE && it->kind == SAVE_ARCHIVE_BACKUP;
    }
    if (r.files) {
        /* Rounded up, as save_retention_text() does. */
        unsigned long long t = (r.bytes * 10 + (1u << 20) - 1) >> 20;
        snprintf(g.clean_text, sizeof g.clean_text, host_text("saves.clean_files",
                 "To delete for good: %d (%llu.%llu MB)"), r.files, t / 10, t % 10);
        if (backups) clean_line(host_text("saves.clean_backups", "- backups: %d"), backups);
        if (r.files > backups)
            clean_line(host_text("saves.clean_autosaves", "- autosaves: %d"),
                       r.files - backups);
    } else {
        snprintf(g.clean_text, sizeof g.clean_text, "%s",
                 host_text("saves.clean_nothing", "There is nothing to remove."));
    }
    if (r.over)
        clean_line(host_text("saves.clean_over", "Still over your limit of %d MB."),
                   save_retention_max_mb());
    if (r.left) clean_line(host_text("saves.clean_left", "These stay: %d"), r.left);
    if (fate[SAVE_FATE_KEEP])
        clean_line(host_text("saves.stay_limit", "- within the limits: %d"),
                   fate[SAVE_FATE_KEEP]);
    if (fate[SAVE_FATE_LATEST])
        clean_line(host_text("saves.stay_latest", "- newest good ones: %d"),
                   fate[SAVE_FATE_LATEST]);
    if (fate[SAVE_FATE_RECENT])
        clean_line(host_text("saves.stay_recent", "- too new to remove: %d"),
                   fate[SAVE_FATE_RECENT]);
    if (fate[SAVE_FATE_NEEDED])
        clean_line(host_text("saves.stay_needed", "- their planet is damaged: %d"),
                   fate[SAVE_FATE_NEEDED]);
    if (fate[SAVE_FATE_IN_USE])
        clean_line(host_text("saves.stay_playing", "- being played: %d"),
                   fate[SAVE_FATE_IN_USE]);
    if (fate[SAVE_FATE_FOREIGN])
        clean_line(host_text("saves.stay_foreign", "- not recorded, or changed: %d"),
                   fate[SAVE_FATE_FOREIGN]);
    ask(r.files ? SAVES_ASK_CLEAN : SAVES_ASK_CLEAN_NONE);
}

static void do_clean(void)
{
    SaveRetentionReport r;
    char text[200];
    if (!save_retention_clean_shown(&g.clean, &r)) {
        say(1, host_text("saves.clean_memory", "There is not enough memory to clean up."));
        return;
    }
    rescan();
    save_retention_text(&r, text, sizeof text);
    say(r.failed > 0, text);
}

static int activate(int area)
{
    const SaveEntry *e = selected();
    int row = row_of(g.selected);
    if (area == SAVES_LIST) area = SAVES_LOAD;
    say(0, "");
    if (!enabled(area)) {
        if (!e) return HOST_UI_EVENT_HANDLED;
        if (area == SAVES_RENAME)
            say(1, host_text("saves.rename_only", "Only your own planets can be renamed.  "
                             "Copy it to Planets first."));
        else say(1, e->read ? save_entry_problem(e)
                            : host_text("saves.reading", "Reading..."));
        return HOST_UI_EVENT_HANDLED;
    }
    switch (area) {
    case SAVES_SORT: g.sort = (Sort)((g.sort + 1) % SORTS); rebuild(row); break;
    case SAVES_VIEW: g.grid = !g.grid; g.view.w = 0; break;
    case SAVES_LOAD: {
        char label[300];
        save_entry_label(e, label, sizeof label);
        return do_load(e->path, label);
    }
    case SAVES_COPY:
        if (e->kind == SAVE_KIND_BACKUP) ask(SAVES_ASK_RESTORE);
        else do_copy(e);
        break;
    case SAVES_RENAME:
        if (can_clean()) ask_clean();
        else start_rename(e);
        break;
    case SAVES_TRASH: ask(SAVES_ASK_TRASH); break;
    case SAVES_REVEAL: do_reveal(e); break;
    case SAVES_CLOSE: return host_pages_close(g.pages, HOST_PAGE_SAVES);
    default: break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static void remove_file(const SaveEntry *e, int for_good)
{
    char err[400] = "", path[HOST_PATH_MAX];
    snprintf(path, sizeof path, "%s", e->path);
    if (for_good) {
        if (!save_file_delete(path, g.host.game_dir, err, sizeof err)) {
            say(1, err);
            rescan();
            return;
        }
        log_file("deleted", path);
        say(0, host_text("saves.deleted", "Deleted"));
    } else {
        SaveTrashResult r = save_file_trash(path, g.host.game_dir, g.host.trash,
                                            g.host.trash_user, err, sizeof err);
        if (r == SAVE_TRASH_NONE) {
            ask(SAVES_ASK_DELETE);
            return;
        }
        if (r == SAVE_TRASH_FAILED) {
            say(1, err);
            rescan();
            return;
        }
        log_file("trashed", path);
        say(0, host_text("saves.trashed", "Moved to the trash"));
    }
    rescan();
}

static void answer(int accept)
{
    char err[400], path[HOST_PATH_MAX];
    const SaveEntry *e = selected();
    SavesAsk what = g.ask;
    if (what == SAVES_ASK_CLEAN || what == SAVES_ASK_CLEAN_NONE) {
        g.ask = SAVES_ASK_NOTHING;
        say(0, "");
        if (accept && what == SAVES_ASK_CLEAN) do_clean();
        clean_end();
        return;
    }
    if (!accept || !e) {
        g.ask = SAVES_ASK_NOTHING;
        say(0, "");
        return;
    }
    if (what == SAVES_ASK_NAME) {
        if (!save_file_rename(e->path, g.name, g.host.game_dir, path, sizeof path,
                              err, sizeof err)) {
            g.rename.note = HW_FIELD_NOTE_NONE;
            say(1, err);                /* let the player fix it */
            return;
        }
        g.ask = SAVES_ASK_NOTHING;
        log_file("renamed", path);
        uint32_t old = g.selected;
        rescan();
        for (int i = 0; i < save_catalog_count(); i++) {
            const SaveEntry *k = save_catalog_at(i);
            if (k->id != old && k->kind == SAVE_KIND_PLANET && !strcmp(k->path, path) &&
                row_of(k->id) >= 0) g.selected = k->id;
        }
        g.view.w = 0;
        say(0, host_text("saves.renamed", "Renamed"));
        return;
    }
    g.ask = SAVES_ASK_NOTHING;
    if (what == SAVES_ASK_RESTORE) (void)do_restore(e, accept == 2);
    else remove_file(e, what == SAVES_ASK_DELETE);
}

/* ---- input --------------------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    g.area = SAVES_LIST;
    g.tab = SAVE_KIND_PLANET;
    g.selected = 0;
    g.hover = g.hover_tab = -1;
    g.ask = SAVES_ASK_NOTHING;
    g.skip_space = 0;
    g.search[0] = '\0';
    hw_field_init(&g.find, g.search, sizeof g.search, 0);
    g.list.scroll.offset = g.list.scroll.dragging = 0;
    say(0, "");
    if (g.host.log) g.host.log(g.host.user, "[UI] saves_open");
    rescan();
}

static void page_close(void *user)
{
    (void)user;
    g.ask = SAVES_ASK_NOTHING;
    clean_end();
    if (g.host.log) g.host.log(g.host.user, "[UI] saves_close");
}

static void set_tab(int tab)
{
    if (tab == (int)g.tab) return;
    g.tab = (SaveKind)tab;
    g.selected = 0;
    g.list.scroll.offset = 0;
    say(0, "");
    rebuild(0);
}

static void searched(void)
{
    say(0, "");
    g.selected = 0;             /* the best match is the first one */
    g.list.scroll.offset = 0;
    rebuild(0);
}

/* Returns 1 if the key moved the selection. */
static int list_key(HostUiKey key)
{
    int i = row_of(g.selected), n = g.rows, page = g.list.rect.h / g.list.row_h - 1;
    if (i < 0) return 0;
    if (page < 1) page = 1;
    switch (key) {
    case HOST_UI_KEY_LEFT: i = i ? i - 1 : n - 1; break;
    case HOST_UI_KEY_RIGHT: i = i + 1 < n ? i + 1 : 0; break;
    case HOST_UI_KEY_UP: i = i >= g.cols ? i - g.cols : g.cols > 1 ? i : n - 1; break;
    case HOST_UI_KEY_DOWN:
        if (i + g.cols < n) i += g.cols;
        else if (g.cols == 1) i = 0;
        else if (i / g.cols < (n - 1) / g.cols) i = n - 1;
        break;
    case HOST_UI_KEY_HOME: i = 0; break;
    case HOST_UI_KEY_END: i = n - 1; break;
    case HOST_UI_KEY_PAGE_UP: i = i > page * g.cols ? i - page * g.cols : 0; break;
    case HOST_UI_KEY_PAGE_DOWN: i = i + page * g.cols < n ? i + page * g.cols : n - 1; break;
    default: return 0;
    }
    g.selected = g.row[i]->id;
    say(0, "");
    show_selected();
    return 1;
}

static int ask_key(HostUiKey key, unsigned mods)
{
    switch (key) {
    case HOST_UI_KEY_ESCAPE: case HOST_UI_KEY_F9:
        answer(0);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_ENTER:
        answer(g.ask_focus);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_TAB: case HOST_UI_KEY_DOWN:
        ask_move(1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_BACKTAB: case HOST_UI_KEY_UP:
        ask_move(-1);
        return HOST_UI_EVENT_HANDLED;
    default: break;
    }
    if (g.ask == SAVES_ASK_NAME) {
        say(0, "");
        hw_field_key(&g.rename, key, mods, host_clipboard());
    } else if (key == HOST_UI_KEY_LEFT || key == HOST_UI_KEY_RIGHT) {
        ask_move(key == HOST_UI_KEY_LEFT ? -1 : 1);
    } else if (key == HOST_UI_KEY_SPACE) {
        g.skip_space = 1;
        answer(g.ask_focus);
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user;
    g.skip_space = 0;
    if (g.ask) return ask_key(key, mods);
    layout(view, &lo);
    if (key == HOST_UI_KEY_TAB || key == HOST_UI_KEY_BACKTAB) {
        g.area = (g.area + (key == HOST_UI_KEY_TAB ? 1 : SAVES_AREAS - 1)) % SAVES_AREAS;
        return HOST_UI_EVENT_HANDLED;
    }
    if (g.area == SAVES_SEARCH) {
        if (key == HOST_UI_KEY_ESCAPE && g.search[0]) {
            g.search[0] = '\0';
            hw_field_init(&g.find, g.search, sizeof g.search, 0);
            searched();
            return HOST_UI_EVENT_HANDLED;
        }
        if (key == HOST_UI_KEY_ENTER || key == HOST_UI_KEY_DOWN) {
            g.area = SAVES_LIST;
            return HOST_UI_EVENT_HANDLED;
        }
        if (key != HOST_UI_KEY_ESCAPE && key != HOST_UI_KEY_F9) {
            char before[sizeof g.search];
            strcpy(before, g.search);
            hw_field_key(&g.find, key, mods, host_clipboard());
            if (strcmp(before, g.search)) searched();
            return HOST_UI_EVENT_HANDLED;
        }
    }
    switch (key) {
    case HOST_UI_KEY_ESCAPE: case HOST_UI_KEY_F9:
        return HOST_UI_EVENT_IGNORED;               /* closes the page */
    case HOST_UI_KEY_DELETE:
        return activate(SAVES_TRASH);
    case HOST_UI_KEY_SPACE:
        g.skip_space = 1;
        if (g.area == SAVES_LIST) break;            /* loading takes an Enter */
        /* fall through */
    case HOST_UI_KEY_ENTER:
        if (g.area != SAVES_TABS) return activate(g.area);
        g.area = SAVES_LIST;
        break;
    case HOST_UI_KEY_LEFT: case HOST_UI_KEY_RIGHT: {
        int dir = key == HOST_UI_KEY_LEFT ? -1 : 1;
        if (g.area == SAVES_LIST && g.grid) list_key(key);
        else if (g.area == SAVES_LIST || g.area == SAVES_TABS)
            set_tab(hw_tabs_step(g.tab, SAVE_KINDS, dir));
        else if (g.area + dir >= SAVES_SORT && g.area + dir < SAVES_AREAS) g.area += dir;
        break;
    }
    default:
        if (list_key(key)) g.area = SAVES_LIST;
        break;
    }
    return HOST_UI_EVENT_HANDLED;
}

static int page_char(void *user, uint32_t cp)
{
    (void)user;
    int skip = g.skip_space && cp == ' ';
    g.skip_space = 0;
    if (skip) return HOST_UI_EVENT_HANDLED;
    if (g.ask) {
        if (g.ask == SAVES_ASK_NAME) {
            say(0, "");
            hw_field_char(&g.rename, cp);
        }
        return HOST_UI_EVENT_HANDLED;
    }
    if (g.area != SAVES_SEARCH && cp <= ' ') return HOST_UI_EVENT_HANDLED;
    g.area = SAVES_SEARCH;                          /* typing searches */
    if (hw_field_char(&g.find, cp)) searched();
    return HOST_UI_EVENT_HANDLED;
}

static int ask_mouse(const HwMouse *m, HwView view)
{
    AskLayout lo;
    ask_layout(view, &lo);
    if (g.ask == SAVES_ASK_NAME && hw_field_mouse(&g.rename, lo.field, m))
        return HOST_UI_EVENT_HANDLED;
    g.ask_hover = -1;
    for (int i = 0; i < 3; i++)
        if (hw_rect_contains(&lo.button[i], m->x, m->y)) g.ask_hover = i;
    if (m->type == HW_MOUSE_DOWN && m->button == 0 && g.ask_hover >= 0)
        answer(g.ask_hover);
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    const char *names[SAVE_KINDS];
    Layout lo;
    (void)user;
    if (g.ask) return ask_mouse(m, view);
    layout(view, &lo);
    tab_names(names, lo.compact);
    if (hw_field_mouse(&g.find, lo.area[SAVES_SEARCH], m)) {
        g.area = SAVES_SEARCH;
        return HOST_UI_EVENT_HANDLED;
    }
    if (hw_list_mouse(&g.list, m)) return HOST_UI_EVENT_HANDLED;
    g.hover_tab = hw_tabs_hit(lo.tabs, names, SAVE_KINDS, m->x, m->y);
    g.hover = -1;
    for (int a = SAVES_SORT; a < SAVES_AREAS; a++)
        if (hw_rect_contains(&lo.area[a], m->x, m->y)) g.hover = a;
    if (m->type != HW_MOUSE_DOWN || m->button != 0) return HOST_UI_EVENT_HANDLED;
    if (g.hover_tab >= 0) {
        g.area = SAVES_TABS;
        set_tab(g.hover_tab);
        return HOST_UI_EVENT_HANDLED;
    }
    if (g.hover >= 0) {
        g.area = g.hover;
        return activate(g.area);
    }
    int i = entry_hit(m->x, m->y);
    if (i >= 0) {
        g.area = SAVES_LIST;
        g.selected = g.row[i]->id;
        say(0, "");
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- rendering ----------------------------------------------------------- */

static void draw_map(HwCtx *c, const SaveEntry *e, int x, int y)
{
    HwRect frame = { x - 1, y - 1, SAVE_MAP_W + 2, SAVE_MAP_H + 2 };
    hw_fill(c, frame, hw_color(c, HW_COL_FIELD));
    hw_frame(c, frame, hw_color(c, HW_COL_PANEL_BORDER));
    if (!e->map) return;
    for (int j = 0; j < SAVE_MAP_H; j++) {
        const uint8_t *row = e->map + j * SAVE_MAP_W;
        for (int i = 0, k; i < SAVE_MAP_W; i = k) {
            for (k = i + 1; k < SAVE_MAP_W && row[k] == row[i]; k++) { }
            HwRect r = { x + i, y + j, k - i, 1 };
            hw_fill(c, r, map_palette_style(GUEST_LAYER_TERRAIN, row[i]).color);
        }
    }
}

static unsigned row_state(int sel)
{
    return !sel ? 0 : HW_SELECTED | (g.area == SAVES_LIST ? 0 : HW_INACTIVE);
}

static void draw_row(HwCtx *c, const Layout *lo, const SaveEntry *e, HwRect r)
{
    char label[300], date[32];
    int sel = e->id == g.selected, bad = e->read && e->errors;
    int y = r.y + (r.h - (int)lo->font) / 2, cols = (r.w - 6) / HW_FONT_W;
    int dc = cols >= 34 ? 16 : cols >= 24 ? 10 : 0;     /* without the time */
    HwColor col = bad ? HW_COL_TEXT_WARN : HW_COL_TEXT;
    save_entry_label(e, label, sizeof label);
    file_date(e->when, date, sizeof date);
    date[dc < (int)sizeof date ? dc : 0] = '\0';
    hw_list_draw_row(c, r, row_state(sel));
    hw_text(c, r.x + 3, y, lo->font, label, cols - dc - 1,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : col));
    hw_text(c, r.x + 3 + (cols - dc) * HW_FONT_W, y, lo->font,
            bad && dc ? host_text("saves.damaged", "damaged") : date, dc,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : bad ? HW_COL_TEXT_WARN :
                                                           HW_COL_TEXT_MUTED));
}

static void draw_tile(HwCtx *c, const SaveEntry *e, HwRect r)
{
    char label[300], date[32];
    int sel = e->id == g.selected, bad = e->read && e->errors;
    save_entry_label(e, label, sizeof label);
    file_date(e->when, date, sizeof date);
    hw_list_draw_row(c, r, row_state(sel));
    draw_map(c, e, r.x + 4, r.y + 4);
    int low = g.tile_h != TILE_H, y = r.y + SAVE_MAP_H + (low ? 6 : 8);
    hw_text(c, r.x + 4, y, HW_FONT_8, label, SAVE_MAP_W / HW_FONT_W,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : bad ? HW_COL_TEXT_WARN : HW_COL_TEXT));
    if (low) return;
    hw_text(c, r.x + 4, y + 9, HW_FONT_8,
            bad ? host_text("saves.damaged", "damaged") : date, SAVE_MAP_W / HW_FONT_W,
            hw_color(c, sel ? HW_COL_TEXT_SELECTED : bad ? HW_COL_TEXT_WARN :
                                                           HW_COL_TEXT_MUTED));
}

static void draw_ask(HwCtx *c)
{
    AskLayout lo;
    ask_layout(c->view, &lo);
    hw_dim(c);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font, ask_title(), lo.title.w / HW_FONT_W,
            hw_color(c, HW_COL_TITLE));
    if (g.ask == SAVES_ASK_NAME) hw_field_draw(c, lo.field, &g.rename, HW_FOCUSED);
    hw_clip_push(c, lo.body);
    hw_text_box(c, lo.body, lo.font, lo.text, 2,
                hw_color(c, g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT));
    hw_clip_pop(c);
    for (int i = 0; i < 3; i++)
        if (lo.button[i].w)
            hw_button(c, lo.button[i], ask_button(i), (g.ask_focus == i ? HW_FOCUSED : 0) |
                      (g.ask_hover == i ? HW_HOVERED : 0));
}

static void page_render(void *user, HwCtx *c)
{
    const char *names[SAVE_KINDS];
    char text[HOST_PATH_MAX + 1200];
    Layout lo;
    (void)user;
    layout(c->view, &lo);
    tab_names(names, lo.compact);
    const SaveEntry *e = selected();
    hw_panel(c, lo.panel);
    int cols = lo.title.w / HW_FONT_W;
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("saves.title", "Saved planets"),
            cols, hw_color(c, HW_COL_TITLE));
    snprintf(text, sizeof text, save_catalog_full() ?
             host_text("saves.count_full", "%d, not all shown") :
             g.rows == 1 ? host_text("saves.count_one", "%d file") :
                           host_text("saves.count", "%d files"), g.rows);
    int tc = hw_text_cols(text);
    hw_text(c, lo.title.x + (cols - tc) * HW_FONT_W, lo.title.y, lo.font, text, tc,
            hw_color(c, HW_COL_TEXT_MUTED));
    hw_tabs_draw(c, lo.tabs, names, SAVE_KINDS, g.tab, g.hover_tab,
                 g.area == SAVES_TABS ? HW_FOCUSED : 0);

    HwRect find = lo.area[SAVES_SEARCH];
    hw_field_draw(c, find, &g.find, g.area == SAVES_SEARCH ? HW_FOCUSED : 0);
    if (!g.search[0] && g.area != SAVES_SEARCH)
        hw_text(c, find.x + 4, find.y + (find.h - (int)lo.font) / 2, lo.font,
                host_text("saves.search", "Type to search"), (find.w - 8) / HW_FONT_W,
                hw_color(c, HW_COL_TEXT_MUTED));

    if (!g.rows) {
        hw_clip_push(c, lo.list);
        hw_text_box(c, hw_rect_inset(lo.list, 4, 4), lo.font, empty_text(), 2,
                    hw_color(c, HW_COL_TEXT_MUTED));
        hw_clip_pop(c);
        if (g.area == SAVES_LIST)
            hw_focus_ring(c, lo.list, hw_color(c, HW_COL_SELECTION_BORDER));
    } else {
        hw_clip_push(c, lo.list);
        for (int i = 0; i < g.rows; i++) {
            HwRect r;
            if (!entry_rect(i, &r)) continue;
            if (g.grid) draw_tile(c, g.row[i], r);
            else draw_row(c, &lo, g.row[i], r);
        }
        hw_clip_pop(c);
        hw_list_draw_scrollbar(c, &g.list);
    }

    int hint_cols = lo.hint.w / HW_FONT_W;
    int message = g.message[0] && !g.ask;
    HwColor said = g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK;
    if (message && hw_text_cols(g.message) > hint_cols) {
        HwRect r = lo.side;                 /* needs more than that line */
        if (!lo.brief) {
            hw_frame(c, r, hw_color(c, HW_COL_PANEL_BORDER));
            r = hw_rect_inset(r, 6, 6);
        }
        hw_clip_push(c, r);
        hw_text_box(c, r, lo.font, g.message, 2, hw_color(c, said));
        hw_clip_pop(c);
        message = 0;
    } else if (e) {
        HwRect r = lo.side;
        int inset = lo.brief ? 0 : 6;
        HwColor col = describe_in(e, lo.brief, (r.w - 2 * inset) / HW_FONT_W,
                                  (r.h - 2 * inset - SAVE_MAP_H - 6) / lo.line, text,
                                  sizeof text);
        hw_clip_push(c, r);
        if (!lo.brief) {
            hw_frame(c, r, hw_color(c, HW_COL_PANEL_BORDER));
            r = hw_rect_inset(r, 6, 6);
            draw_map(c, e, r.x + (r.w - SAVE_MAP_W) / 2, r.y + 1);
            r.y += SAVE_MAP_H + 8;
            r.h -= SAVE_MAP_H + 8;
        }
        hw_text_box(c, r, lo.font, text, 2, hw_color(c, col));
        hw_clip_pop(c);
    }

    for (int a = SAVES_SORT; a < SAVES_AREAS; a++)
        hw_button(c, lo.area[a], button_name(a, lo.short_names),
                  (g.area == a ? HW_FOCUSED : 0) | (g.hover == a ? HW_HOVERED : 0) |
                  (enabled(a) ? 0 : HW_DISABLED));
    const char *note = g.area == SAVES_SEARCH ? host_text_field_note(&g.find) : "";
    hw_text(c, lo.hint.x, lo.hint.y, lo.font, message ? g.message : *note ? note :
            lo.compact ?
            host_text("saves.hint.short", "Enter load  Tab next  Esc back") :
            host_text("saves.hint", "Enter load  Left/Right kind  Tab next  Esc back"),
            hint_cols,
            hw_color(c, message ? said :
                        *note ? HW_COL_TEXT_WARN : HW_COL_TEXT_MUTED));
    if (g.ask) draw_ask(c);
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_SAVES, .layer = HOST_PAGE_MODAL, .open = page_open,
    .close = page_close, .render = page_render, .key = page_key, .chr = page_char,
    .mouse = page_mouse,
};

/* ---- public -------------------------------------------------------------- */

int host_saves_register(HostPages *pages, const HostSavesHost *host)
{
    memset(&g, 0, sizeof g);
    g.pages = pages;
    if (host) g.host = *host;
    g.hover = g.hover_tab = -1;
    hw_field_init(&g.find, g.search, sizeof g.search, 0);
    return host_pages_register(pages, &g_page, NULL);
}

void host_saves_poll(void)
{
    if (!g.unread || !g.pages || !host_pages_is_open(g.pages, HOST_PAGE_SAVES)) return;
    /* Only what was read can change the order or the matches. */
    int at = g.list.scroll.offset;
    int read = save_catalog_step(READ_PER_POLL), sorted = g.sort == SORT_PLANET;
    if (!read) g.unread = 0;
    else if (sorted || g.search[0]) {
        rebuild(row_of(g.selected));
        g.view = host_pages_view(g.pages);          /* do not scroll meanwhile */
        g.list.scroll.offset = at;
    }
    host_pages_invalidate(g.pages);
}

int host_saves_count(void) { return g.rows; }
const SaveEntry *host_saves_row(int row)
{
    return row >= 0 && row < g.rows ? g.row[row] : NULL;
}
const SaveEntry *host_saves_selected(void) { return selected(); }
SaveKind host_saves_tab(void) { return g.tab; }
int host_saves_grid(void) { return g.grid; }
SavesAsk host_saves_asking(void) { return g.ask; }
const char *host_saves_message(void) { return g.message; }

static int to_client(HwRect r, HwRect *out)
{
    int k = host_pages_view(g.pages).scale;
    HwRect c = { r.x * k, r.y * k, r.w * k, r.h * k };
    *out = c;
    return r.w > 0 && r.h > 0;
}

int host_saves_row_rect(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    layout(host_pages_view(g.pages), &lo);
    return row >= 0 && row < g.rows && entry_rect(row, &r) &&
           to_client(hw_rect_intersect(r, lo.list), out);
}

int host_saves_tab_rect(SaveKind kind, HwRect *out)
{
    const char *names[SAVE_KINDS];
    Layout lo;
    layout(host_pages_view(g.pages), &lo);
    tab_names(names, lo.compact);
    return to_client(hw_tab_rect(lo.tabs, names, SAVE_KINDS, (int)kind), out);
}

int host_saves_area_rect(SavesArea area, HwRect *out)
{
    Layout lo;
    if (area < SAVES_SEARCH || area >= SAVES_AREAS) return 0;
    layout(host_pages_view(g.pages), &lo);
    return to_client(lo.area[area], out);
}

int host_saves_answer_rect(int which, HwRect *out)
{
    AskLayout lo;
    if (!g.ask || which < 0 || which > 2) return 0;
    ask_layout(host_pages_view(g.pages), &lo);
    return to_client(lo.button[which], out);
}
