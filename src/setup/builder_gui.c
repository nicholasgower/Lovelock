/*
 * builder_gui.c - Lovelock graphical builder menu (640x400 pixel UI).
 *
 * Opened when the shipped Lovelock bootstrap is started outside a terminal
 * (or with --gui).  The user selects their SimEarth DOS folder and a data
 * folder; the required-file checklist validates the selection live.  Build
 * runs in a worker thread (reusing builder_prepare_game) and streams setup
 * progress and tool output into the log pane.  Once built, the Play button
 * hides the menu, launches the built game, and restores the menu when the
 * game exits.
 *
 * Test-only `LOVELOCK_BUILDER_UI_SCRIPT` drives the real UI state machine with
 * semicolon-separated commands (click/move/text/key/wait/wait-idle/wait-job/
 * pick/drop/dump-state/snap/quit) without opening a visible window.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../recomp/bios_font.h"
#include "builder.h"
#include "builder_gui.h"

/* ---- palette ----------------------------------------------------------- */

#define RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

enum {
    COL_BG = 0, COL_BG_DARK, COL_PANEL, COL_FIELD, COL_LOG, COL_BORDER,
    COL_BORDER_DIM, COL_TEXT, COL_DIM, COL_ACCENT, COL_GREEN, COL_RED,
    COL_BTN, COL_BTN_HOVER, COL_BTN_PRESS, COL_PLAY, COL_PLAY_HOVER,
    COL_PLAY_PRESS, COL_QUIT, COL_QUIT_HOVER, COL_QUIT_PRESS,
    COL_DISABLED, COL_DISABLED_TEXT, COL_STEP, COL_COUNT
};

static const uint32_t k_colors[COL_COUNT] = {
    [COL_BG] = RGB(4, 12, 44),
    [COL_BG_DARK] = RGB(1, 6, 24),
    [COL_PANEL] = RGB(2, 22, 62),
    [COL_FIELD] = RGB(1, 9, 28),
    [COL_LOG] = RGB(1, 7, 18),
    [COL_BORDER] = RGB(0, 150, 170),
    [COL_BORDER_DIM] = RGB(0, 78, 100),
    [COL_TEXT] = RGB(236, 242, 246),
    [COL_DIM] = RGB(138, 158, 178),
    [COL_ACCENT] = RGB(255, 228, 92),
    [COL_GREEN] = RGB(92, 240, 112),
    [COL_RED] = RGB(255, 96, 96),
    [COL_BTN] = RGB(0, 122, 146),
    [COL_BTN_HOVER] = RGB(0, 166, 194),
    [COL_BTN_PRESS] = RGB(0, 86, 106),
    [COL_PLAY] = RGB(0, 132, 56),
    [COL_PLAY_HOVER] = RGB(0, 182, 76),
    [COL_PLAY_PRESS] = RGB(0, 96, 42),
    [COL_QUIT] = RGB(68, 80, 104),
    [COL_QUIT_HOVER] = RGB(94, 110, 140),
    [COL_QUIT_PRESS] = RGB(46, 56, 74),
    [COL_DISABLED] = RGB(8, 34, 50),
    [COL_DISABLED_TEXT] = RGB(96, 120, 136),
    [COL_STEP] = RGB(120, 214, 232),
};

/* ---- UI state ---------------------------------------------------------- */

#define GUI_LOG_VISIBLE 7
#define GUI_MAX_LOG 512
#define GUI_LOG_TEXT 240
#define GUI_MAX_SCRIPT 256

enum {
    W_NONE = -1,
    W_GAME_FIELD = 0, W_GAME_BROWSE, W_DATA_FIELD, W_DATA_BROWSE,
    W_BUILD, W_PLAY, W_QUIT, W_LOG,
    W_FIND,                                     /* opens the search panel */
    W_FIND_LIST, W_FIND_USE, W_FIND_BROWSE, W_FIND_CLOSE,
    W_COUNT
};

typedef struct Rect {
    int x, y, w, h;
} Rect;

static const Rect k_game_field = {16, 66, 392, 24};
static const Rect k_game_find = {416, 66, 80, 24};
static const Rect k_game_browse = {504, 66, 120, 24};
static const Rect k_checklist = {16, 96, 608, 78};
static const Rect k_data_field = {16, 208, 480, 24};
static const Rect k_data_browse = {504, 208, 120, 24};
static const Rect k_progress = {16, 254, 520, 14};
static const Rect k_log_panel = {16, 288, 608, 64};
static const Rect k_build_btn = {16, 358, 160, 24};
static const Rect k_play_btn = {188, 358, 160, 24};
static const Rect k_quit_btn = {524, 358, 100, 24};

/* Search panel, drawn over the main controls while open. */
#define FIND_ROWS 5
#define FIND_ROW_H 28
static const Rect k_find_panel = {16, 38, 608, 346};
static const Rect k_find_list = {28, 92, 584, FIND_ROWS * FIND_ROW_H + 4};
static const Rect k_find_use = {28, 350, 180, 24};
static const Rect k_find_browse = {220, 350, 120, 24};
static const Rect k_find_close = {512, 350, 100, 24};

static const int k_focus_order[] = {
    W_GAME_FIELD, W_FIND, W_GAME_BROWSE, W_DATA_FIELD, W_DATA_BROWSE,
    W_BUILD, W_PLAY, W_QUIT, W_FIND_LIST, W_FIND_USE, W_FIND_BROWSE,
    W_FIND_CLOSE
};

typedef struct TextField {
    char text[BUILDER_PATH_MAX];
    int cursor;
    int scroll;
} TextField;

typedef struct LogEntry {
    char text[GUI_LOG_TEXT];
    unsigned char kind; /* 0 normal, 1 progress step, 2 error, 3 success */
} LogEntry;

typedef struct SharedJob {
    int running;
    int kind; /* 1 build, 2 play */
    int result;
    int play_exit;
    int progress; /* 0..1000 */
    char status[256];
    char fail_status[256];
    int log_start;
    int log_n;
    int log_total;
    int log_dirty;
    LogEntry log[GUI_MAX_LOG];
    char hook_line[1024];
    size_t hook_len;
} SharedJob;

static uint32_t g_fb[GUI_W * GUI_H];

static TextField g_game_field;
static TextField g_data_field;
static unsigned g_game_mask;
static int g_game_ok;
static char g_game_msg[256];
static int g_data_ok;
static int g_build_ready;
static int g_validation_dirty = 1;

static int g_focus = W_GAME_FIELD;
static int g_hover = W_NONE;
static int g_pressed = W_NONE;
static int g_mouse_x = -1, g_mouse_y = -1;
static int g_log_scroll; /* lines scrolled up from the bottom */
static char g_ui_notice[256];
static int g_has_job_result;
static int g_last_job_kind;
static int g_last_job_result;
static int g_window_visible = 1;
static int g_quit_requested;
static int g_script_code;
static int g_redraw = 1;

static SharedJob g_job;
static PlatMutex g_lock;
static PlatThread g_worker;
static int g_worker_kind; /* 0 none, 1 build, 2 play, 3 folder search */
static int g_play_hidden;

/* Folder search.  g_find belongs to the worker while g_worker_kind == 3. */
static InstallDetectResult g_find;
static char g_find_root[BUILDER_PATH_MAX]; /* dropped folder, or empty */
static volatile int g_find_cancel;
static int g_find_open;
static int g_find_sel = -1; /* nothing is selected until the user does it */
static int g_find_top;

/* main-thread snapshots of shared job state */
static int g_job_running;
static int g_job_kind;
static int g_job_result;
static int g_job_play_exit;
static int g_job_progress;
static char g_job_status[256];
static LogEntry g_ui_log[GUI_MAX_LOG];
static int g_ui_log_n;

/* ---- scripted test backend -------------------------------------------- */

enum {
    SC_CLICK = 1, SC_MOVE, SC_TEXT, SC_KEY, SC_WAIT, SC_WAIT_IDLE,
    SC_WAIT_JOB, SC_PICK, SC_DROP, SC_DUMP_STATE, SC_SNAP, SC_QUIT
};

typedef struct ScriptCmd {
    int kind;
    int x, y;
    int ms;
    int code;
    char *arg;
    int wait_set;
    uint64_t wait_until;
} ScriptCmd;

static int g_script_active;
static ScriptCmd g_script[GUI_MAX_SCRIPT];
static int g_script_n;
static int g_script_pos;
static int g_pending_pick_valid;
static int g_pending_pick_cancel;
static char g_pending_pick[BUILDER_PATH_MAX];

/* ---- small utilities --------------------------------------------------- */

static char *gui_strdup(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static int gui_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static void copy_text(char *dst, size_t dstsz, const char *src)
{
    if (!dstsz) return;
    if (!src) src = "";
    snprintf(dst, dstsz, "%s", src);
}

static void trim_crlf(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
}

/* ---- config persistence ------------------------------------------------ */

static void config_parent_dir(const char *path, char *out, size_t outsz)
{
    const char *slash = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') slash = p;
    if (!slash) {
        copy_text(out, outsz, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n == 0) n = 1;
#ifdef _WIN32
    if (n == 2 && path[1] == ':') n = 3;
#endif
    if (n >= outsz) n = outsz - 1;
    memcpy(out, path, n);
    out[n] = '\0';
}

static void config_load(char *game, size_t gamesz, char *data, size_t datasz)
{
    game[0] = '\0';
    data[0] = '\0';
    char path[BUILDER_PATH_MAX];
    if (!builder_config_path(path, sizeof path)) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[BUILDER_PATH_MAX + 64];
    while (fgets(line, sizeof line, f)) {
        trim_crlf(line);
        if (!strncmp(line, "game_dir=", 9))
            copy_text(game, gamesz, line + 9);
        else if (!strncmp(line, "data_dir=", 9))
            copy_text(data, datasz, line + 9);
    }
    fclose(f);
}

static void config_save(void)
{
    char path[BUILDER_PATH_MAX];
    if (!builder_config_path(path, sizeof path)) return;
    char dir[BUILDER_PATH_MAX];
    config_parent_dir(path, dir, sizeof dir);
    builder_make_dirs(dir);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "game_dir=%s\ndata_dir=%s\n", g_game_field.text, g_data_field.text);
    fclose(f);
}

/* ---- shared job/output capture ---------------------------------------- */

static void job_log_locked(const char *text, int kind)
{
    SharedJob *j = &g_job;
    int idx;
    if (j->log_n < GUI_MAX_LOG) {
        idx = (j->log_start + j->log_n) % GUI_MAX_LOG;
        j->log_n++;
    } else {
        idx = j->log_start;
        j->log_start = (j->log_start + 1) % GUI_MAX_LOG;
    }
    copy_text(j->log[idx].text, sizeof j->log[idx].text, text);
    j->log[idx].kind = (unsigned char)kind;
    j->log_total++;
    j->log_dirty = 1;
}

static void flush_hook_line_locked(void)
{
    if (!g_job.hook_len) return;
    g_job.hook_line[g_job.hook_len] = '\0';
    g_job.hook_len = 0;
    char *line = g_job.hook_line;
    if (!strncmp(line, "progress ", 9)) {
        char *end = NULL;
        double frac = strtod(line + 9, &end);
        while (end && *end == ' ') end++;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        g_job.progress = (int)(frac * 1000.0 + 0.5);
        if (!end) end = line + 9;
        while (*end == ' ' || *end == '\t') end++;
        copy_text(g_job.status, sizeof g_job.status, end);
        int kind = 1;
        if (!strncmp(end, "Built Lovelock", 14) ||
            !strncmp(end, "Already built", 13))
            kind = 3;
        job_log_locked(end, kind);
    } else if (!strncmp(line, "error:", 6) ||
               !strncmp(line, "wrong-input", 11)) {
        copy_text(g_job.status, sizeof g_job.status, line);
        copy_text(g_job.fail_status, sizeof g_job.fail_status, line);
        job_log_locked(line, 2);
    } else {
        int kind = 0;
        if (!strncmp(line, "Built Lovelock", 14) ||
            !strncmp(line, "Already built", 13))
            kind = 3;
        else if (strstr(line, "error") || strstr(line, "ERROR") ||
                 strstr(line, "failed") || strstr(line, "FAILED"))
            kind = 2;
        job_log_locked(line, kind);
    }
}

static void gui_output_hook(const char *chunk, size_t len, void *user)
{
    (void)user;
    if (!g_lock) return;
    plat_mutex_lock(g_lock);
    for (size_t i = 0; i < len; i++) {
        char c = chunk[i];
        if (c == '\r') continue;
        if (c == '\n') {
            flush_hook_line_locked();
            continue;
        }
        if (g_job.hook_len + 1 < sizeof g_job.hook_line)
            g_job.hook_line[g_job.hook_len++] = c;
    }
    plat_mutex_unlock(g_lock);
}

typedef struct JobArg {
    char game[BUILDER_PATH_MAX];
    char data[BUILDER_PATH_MAX];
} JobArg;

static void build_thread(void *arg)
{
    JobArg *a = (JobArg *)arg;
    int rc = builder_prepare_game(a->game, a->data);
    free(a);
    plat_mutex_lock(g_lock);
    flush_hook_line_locked();
    if (rc == 0) {
        g_job.progress = 1000;
        copy_text(g_job.status, sizeof g_job.status, "Lovelock is ready to play!");
    } else if (!g_job.fail_status[0]) {
        copy_text(g_job.status, sizeof g_job.status, "Build failed. See the log below.");
    }
    g_job.result = rc;
    g_job.running = 0;
    plat_mutex_unlock(g_lock);
}

static void play_thread(void *arg)
{
    JobArg *a = (JobArg *)arg;
    int exit_code = 0;
    int rc = builder_play_game(a->data, &exit_code);
    free(a);
    plat_mutex_lock(g_lock);
    flush_hook_line_locked();
    g_job.result = rc;
    g_job.play_exit = exit_code;
    if (rc != 0) {
        copy_text(g_job.status, sizeof g_job.status, "Could not start Lovelock. See the log.");
        job_log_locked("error: could not start Lovelock", 2);
    } else if (exit_code == 0) {
        copy_text(g_job.status, sizeof g_job.status, "Lovelock exited.");
        job_log_locked("Lovelock exited.", 3);
    } else {
        snprintf(g_job.status, sizeof g_job.status,
                 "Lovelock exited (status %d).", exit_code);
        job_log_locked(g_job.status, exit_code == 3 ? 3 : 2);
    }
    g_job.running = 0;
    plat_mutex_unlock(g_lock);
}

static void sync_shared_state(void)
{
    plat_mutex_lock(g_lock);
    g_job_running = g_job.running;
    g_job_kind = g_job.kind;
    g_job_result = g_job.result;
    g_job_play_exit = g_job.play_exit;
    g_job_progress = g_job.progress;
    copy_text(g_job_status, sizeof g_job_status, g_job.status);
    if (g_job.log_dirty) {
        g_ui_log_n = g_job.log_n;
        for (int i = 0; i < g_job.log_n; i++)
            g_ui_log[i] = g_job.log[(g_job.log_start + i) % GUI_MAX_LOG];
        g_job.log_dirty = 0;
    }
    plat_mutex_unlock(g_lock);
    int max_scroll = g_ui_log_n > GUI_LOG_VISIBLE
                         ? g_ui_log_n - GUI_LOG_VISIBLE : 0;
    if (g_log_scroll > max_scroll) g_log_scroll = max_scroll;
    if (g_log_scroll < 0) g_log_scroll = 0;
}

/* ---- validation -------------------------------------------------------- */

static void refresh_validation(void)
{
    g_validation_dirty = 0;
    unsigned mask = 0;
    char reason[512];
    reason[0] = '\0';
    int ok = 0;
    if (g_game_field.text[0])
        ok = builder_validate_game(g_game_field.text, &mask,
                                   reason, sizeof reason) == 0;
    g_game_mask = mask;
    g_game_ok = ok && g_game_field.text[0] != '\0';
    if (g_game_ok)
        copy_text(g_game_msg, sizeof g_game_msg, "All 10 required files found.");
    else if (!g_game_field.text[0])
        copy_text(g_game_msg, sizeof g_game_msg,
                  "Choose the folder that contains SIMEARTH.EXE.");
    else if (reason[0])
        copy_text(g_game_msg, sizeof g_game_msg, reason);
    else
        copy_text(g_game_msg, sizeof g_game_msg, "The selected folder is not usable.");

    char resolved[BUILDER_PATH_MAX];
    g_data_ok = g_data_field.text[0] &&
                builder_abs_path(g_data_field.text, resolved, sizeof resolved) == 0;
    g_build_ready = builder_build_ready(g_data_field.text, NULL, 0);
}

static int widget_enabled(int id)
{
    if (g_worker_kind == 3) return id == W_FIND_CLOSE;
    if (g_worker_kind != 0) return 0;
    if (g_find_open != (id >= W_FIND_LIST)) return 0;
    switch (id) {
    case W_FIND_LIST:
        return g_find.count > 0;
    case W_FIND_USE:
        return g_find_sel >= 0;
    case W_FIND_BROWSE:
    case W_FIND_CLOSE:
    case W_FIND:
    case W_GAME_FIELD:
    case W_GAME_BROWSE:
    case W_DATA_FIELD:
    case W_DATA_BROWSE:
    case W_QUIT:
        return 1;
    case W_BUILD:
        return g_game_ok && g_data_ok;
    case W_PLAY:
        return g_build_ready;
    default:
        return 0;
    }
}

static Rect widget_rect(int id)
{
    switch (id) {
    case W_GAME_FIELD: return k_game_field;
    case W_GAME_BROWSE: return k_game_browse;
    case W_DATA_FIELD: return k_data_field;
    case W_DATA_BROWSE: return k_data_browse;
    case W_BUILD: return k_build_btn;
    case W_PLAY: return k_play_btn;
    case W_QUIT: return k_quit_btn;
    case W_LOG: return k_log_panel;
    case W_FIND: return k_game_find;
    case W_FIND_LIST: return k_find_list;
    case W_FIND_USE: return k_find_use;
    case W_FIND_BROWSE: return k_find_browse;
    case W_FIND_CLOSE: return k_find_close;
    default: {
        Rect r = {0, 0, 0, 0};
        return r;
    }
    }
}

static int rect_contains(Rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static int widget_at(int x, int y)
{
    static const int ids[] = {
        W_GAME_FIELD, W_FIND, W_GAME_BROWSE, W_DATA_FIELD, W_DATA_BROWSE,
        W_BUILD, W_PLAY, W_QUIT
    };
    if (g_find_open) {
        for (int id = W_FIND_LIST; id <= W_FIND_CLOSE; id++)
            if (rect_contains(widget_rect(id), x, y)) return id;
        return W_NONE;
    }
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        if (rect_contains(widget_rect(ids[i]), x, y)) return ids[i];
    }
    if (rect_contains(k_log_panel, x, y)) return W_LOG;
    return W_NONE;
}

/* ---- framebuffer drawing ---------------------------------------------- */

static void fb_fill(int x, int y, int w, int h, uint32_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GUI_W) w = GUI_W - x;
    if (y + h > GUI_H) h = GUI_H - y;
    for (int yy = 0; yy < h; yy++) {
        uint32_t *row = &g_fb[(y + yy) * GUI_W + x];
        for (int xx = 0; xx < w; xx++) row[xx] = color;
    }
}

static void fb_frame(int x, int y, int w, int h, uint32_t color)
{
    fb_fill(x, y, w, 1, color);
    fb_fill(x, y + h - 1, w, 1, color);
    fb_fill(x, y, 1, h, color);
    fb_fill(x + w - 1, y, 1, h, color);
}

static void fb_glyph(int x, int y, unsigned char ch, uint32_t color,
                     int scale, int clip_x, int clip_w)
{
    if (ch < 32 || ch == 127) ch = '?';
    const uint8_t *glyph = &bios_font_8x8[(unsigned)ch * 8];
    for (int gy = 0; gy < 8; gy++) {
        uint8_t bits = glyph[gy];
        for (int gx = 0; gx < 8; gx++) {
            if (!(bits & (0x80 >> gx))) continue;
            for (int sy = 0; sy < scale; sy++) {
                for (int sx = 0; sx < scale; sx++) {
                    int px = x + gx * scale + sx;
                    int py = y + gy * scale + sy;
                    if (px < clip_x || px >= clip_x + clip_w) continue;
                    if (px < 0 || py < 0 || px >= GUI_W || py >= GUI_H) continue;
                    g_fb[py * GUI_W + px] = color;
                }
            }
        }
    }
}

static int fb_text_width(const char *s, int scale)
{
    return (int)strlen(s) * 8 * scale;
}

static void fb_text(int x, int y, const char *s, uint32_t color)
{
    for (int i = 0; s[i]; i++)
        fb_glyph(x + i * 8, y, (unsigned char)s[i], color, 1, 0, GUI_W);
}

static void fb_text_scale(int x, int y, const char *s, uint32_t color, int scale)
{
    for (int i = 0; s[i]; i++)
        fb_glyph(x + i * 8 * scale, y, (unsigned char)s[i], color, scale, 0, GUI_W);
}

static void fb_text_clip(int x, int y, const char *s, uint32_t color,
                         int clip_x, int clip_w)
{
    for (int i = 0; s[i]; i++)
        fb_glyph(x + i * 8, y, (unsigned char)s[i], color, 1, clip_x, clip_w);
}

static void fb_text_centered(Rect r, int yoff, const char *s, uint32_t color)
{
    int w = fb_text_width(s, 1);
    fb_text(r.x + (r.w - w) / 2, r.y + yoff, s, color);
}

static void draw_globe(int x, int y)
{
    static const char *const art[16] = {
        "....bbbbbbbb....",
        "..bbggbbbbbbbb..",
        ".bbggggbbbbggbb.",
        "bbggggbbbbggggbb",
        "bgggbbbbbbgggggb",
        "bggbbbbbbbbggggb",
        "bbbbbbbbbbbbggbb",
        "bbbbggbbbbbbbbbb",
        "bbbbgggbbbbbbbbb",
        "bbbbggbbbbbbggbb",
        "bbbbbbbbbbbggggb",
        "bbbbbbbbbbgggggb",
        "bbggbbbbbbggggbb",
        ".bgggbbbbbbgggb.",
        "..bbggbbbbbbbb..",
        "....bbbbbbbb...."
    };
    for (int yy = 0; yy < 16; yy++) {
        for (int xx = 0; xx < 16; xx++) {
            char c = art[yy][xx];
            uint32_t col = 0;
            if (c == 'b') col = RGB(32, 110, 220);
            else if (c == 'g') col = RGB(70, 190, 110);
            else continue;
            g_fb[(y + yy) * GUI_W + (x + xx)] = col;
        }
    }
}

static void adjust_field_scroll(const TextField *f, int width)
{
    int visible = (width - 12) / 8;
    if (visible < 1) visible = 1;
    int len = (int)strlen(f->text);
    int scroll = f->scroll;
    if (f->cursor < scroll) scroll = f->cursor;
    if (f->cursor > scroll + visible - 1) scroll = f->cursor - visible + 1;
    if (scroll > len) scroll = len;
    if (scroll < 0) scroll = 0;
    if (scroll != f->scroll)
        ((TextField *)f)->scroll = scroll;
}

/* ---- rendering --------------------------------------------------------- */

static void draw_text_field(TextField *f, Rect r, int id, const char *placeholder)
{
    int enabled = widget_enabled(id);
    int focused = (g_focus == id) && enabled;
    fb_fill(r.x, r.y, r.w, r.h, k_colors[COL_FIELD]);
    fb_frame(r.x, r.y, r.w, r.h, focused ? k_colors[COL_ACCENT]
                                         : k_colors[COL_BORDER_DIM]);
    if (focused)
        fb_frame(r.x + 1, r.y + 1, r.w - 2, r.h - 2, k_colors[COL_BORDER_DIM]);
    int ty = r.y + (r.h - 8) / 2;
    int clip_x = r.x + 4, clip_w = r.w - 8;
    if (!f->text[0] && !focused) {
        fb_text_clip(r.x + 6, ty, placeholder, RGB(92, 114, 132), clip_x, clip_w);
        return;
    }
    adjust_field_scroll(f, r.w);
    fb_text_clip(r.x + 6 - f->scroll * 8, ty, f->text, k_colors[COL_TEXT],
                 clip_x, clip_w);
    if (focused) {
        int cx = r.x + 6 + (f->cursor - f->scroll) * 8;
        if (cx >= clip_x - 1 && cx < clip_x + clip_w)
            fb_fill(cx, r.y + 4, 2, r.h - 8, k_colors[COL_ACCENT]);
    }
}

static void draw_button(Rect r, int id, const char *label, int role)
{
    int enabled = widget_enabled(id);
    int hover = enabled && g_hover == id;
    int pressed = enabled && g_pressed == id && hover;
    int focused = enabled && g_focus == id;
    uint32_t fill, text;
    if (!enabled) {
        fill = k_colors[COL_DISABLED];
        text = k_colors[COL_DISABLED_TEXT];
    } else if (role == 1) {
        fill = pressed ? k_colors[COL_PLAY_PRESS]
                       : hover ? k_colors[COL_PLAY_HOVER] : k_colors[COL_PLAY];
        text = RGB(255, 255, 255);
    } else if (role == 2) {
        fill = pressed ? k_colors[COL_QUIT_PRESS]
                       : hover ? k_colors[COL_QUIT_HOVER] : k_colors[COL_QUIT];
        text = k_colors[COL_TEXT];
    } else {
        fill = pressed ? k_colors[COL_BTN_PRESS]
                       : hover ? k_colors[COL_BTN_HOVER] : k_colors[COL_BTN];
        text = RGB(255, 255, 255);
    }
    fb_fill(r.x, r.y, r.w, r.h, fill);
    fb_frame(r.x, r.y, r.w, r.h, focused ? k_colors[COL_ACCENT]
                                         : RGB(10, 30, 46));
    if (pressed)
        fb_frame(r.x + 1, r.y + 1, r.w - 2, r.h - 2, RGB(0, 0, 0));
    else if (enabled)
        fb_fill(r.x + 1, r.y + 1, r.w - 2, 1, RGB(255, 255, 255));
    fb_text_centered(r, (r.h - 8) / 2, label, text);
}

static uint32_t log_kind_color(unsigned char kind)
{
    switch (kind) {
    case 1: return k_colors[COL_STEP];
    case 2: return k_colors[COL_RED];
    case 3: return k_colors[COL_GREEN];
    default: return RGB(196, 210, 220);
    }
}

static const char *idle_status_text(void)
{
    if (g_ui_notice[0]) return g_ui_notice;
    if (g_has_job_result && g_job_status[0]) return g_job_status;
    if (g_build_ready) return "Lovelock is already built. Press Play.";
    if (g_game_ok && !g_data_ok) return "Enter a data folder.";
    if (g_game_ok) return "Press Build Lovelock to lift and compile your copy.";
    return "Press Find to search common folders, or Browse, or drop a folder here.";
}

/* Long paths keep their end, which is the part that tells them apart. */
static void fit_path(char *out, size_t outsz, const char *path, int cols)
{
    int n = (int)strlen(path);
    if (n <= cols) copy_text(out, outsz, path);
    else snprintf(out, outsz, "...%s", path + n - (cols - 3));
}

static uint32_t find_status_color(InstallStatus s)
{
    return s == INSTALL_READY ? k_colors[COL_GREEN]
           : s == INSTALL_SUSPECT ? k_colors[COL_ACCENT] : k_colors[COL_RED];
}

/* Word-wrap s into at most max_lines lines. */
static void draw_wrapped(int x, int y, const char *s, int cols, int max_lines,
                         uint32_t color)
{
    for (int line = 0; line < max_lines && *s; line++) {
        int n = (int)strlen(s);
        if (n > cols) {
            n = cols;
            while (n > 0 && s[n] != ' ') n--;
            if (n == 0) n = cols;
        }
        char buf[96];
        snprintf(buf, sizeof buf, "%.*s", n, s);
        fb_text(x, y + line * 10, buf, color);
        s += n;
        while (*s == ' ') s++;
    }
}

static void render_find_panel(void)
{
    const Rect p = k_find_panel, l = k_find_list;
    int searching = g_worker_kind == 3;
    char line[128];
    fb_fill(p.x, p.y, p.w, p.h, k_colors[COL_PANEL]);
    fb_frame(p.x, p.y, p.w, p.h, k_colors[COL_BORDER]);
    fb_text(28, 48, "FIND SIMEARTH FOLDERS", k_colors[COL_ACCENT]);
    if (searching)
        copy_text(line, sizeof line, "Searching local folders (a few seconds at most)...");
    else if (!g_find.count)
        copy_text(line, sizeof line, "No SimEarth folder found. Use Browse to pick it yourself.");
    else
        snprintf(line, sizeof line, "%d found, %d ready to build. Select one to see details.",
                 g_find.count, g_find.ready);
    fb_text(28, 62, line, k_colors[COL_TEXT]);
    if (!searching && g_find.stop != INSTALL_STOP_NONE) {
        snprintf(line, sizeof line, "Search stopped early (%s limit); some folders were not checked.",
                 install_stop_name(g_find.stop));
        fb_text(28, 76, line, k_colors[COL_DIM]);
    } else {
        fb_text(28, 76, "Files are only read. Network drives are skipped.", k_colors[COL_DIM]);
    }

    fb_fill(l.x, l.y, l.w, l.h, k_colors[COL_FIELD]);
    fb_frame(l.x, l.y, l.w, l.h, g_focus == W_FIND_LIST ? k_colors[COL_ACCENT]
                                                         : k_colors[COL_BORDER_DIM]);
    if (searching) {
        draw_button(k_find_close, W_FIND_CLOSE, "Cancel", 2);
        return;
    }
    for (int i = 0; i < FIND_ROWS && g_find_top + i < g_find.count; i++) {
        int idx = g_find_top + i;
        const InstallCandidate *c = &g_find.items[idx];
        int y = l.y + 2 + i * FIND_ROW_H;
        char path[96];
        if (idx == g_find_sel)
            fb_fill(l.x + 2, y, l.w - 4, FIND_ROW_H, k_colors[COL_BTN_PRESS]);
        fit_path(path, sizeof path, c->path, 70);
        fb_text(l.x + 8, y + 4, path, k_colors[COL_TEXT]);
        snprintf(line, sizeof line, "%s  %d/%d files  %s", install_status_name(c->status),
                 c->found, INSTALL_DETECT_FILES, c->source);
        fb_text_clip(l.x + 8, y + 16, line, find_status_color(c->status), l.x, l.w - 8);
    }
    if (g_find_sel >= 0) {
        const InstallCandidate *c = &g_find.items[g_find_sel];
        draw_wrapped(28, 246, c->path, 72, 3, k_colors[COL_TEXT]);
        draw_wrapped(28, 280, c->reason, 72, 5, find_status_color(c->status));
    }
    fb_text(28, 336, "Nothing is chosen until you press Use this folder.", k_colors[COL_DIM]);
    draw_button(k_find_use, W_FIND_USE, "Use this folder", 1);
    draw_button(k_find_browse, W_FIND_BROWSE, "Browse...", 0);
    draw_button(k_find_close, W_FIND_CLOSE, "Close", 2);
}

static void render_frame(void)
{
    fb_fill(0, 0, GUI_W, GUI_H, k_colors[COL_BG]);

    /* Title band */
    fb_fill(0, 0, GUI_W, 32, k_colors[COL_BG_DARK]);
    fb_fill(0, 31, GUI_W, 1, k_colors[COL_BORDER]);
    draw_globe(10, 8);
    fb_text_scale(34, 8, "LOVELOCK", RGB(255, 246, 190), 2);
    fb_text_scale(34 + 8 * 16 + 6, 8, "BUILDER", RGB(112, 224, 236), 2);
    char ver[64];
    snprintf(ver, sizeof ver, "v%s", LOVELOCK_VERSION);
    fb_text(GUI_W - 16 - fb_text_width(ver, 1), 12, ver, k_colors[COL_DIM]);

    fb_text(16, 38, "Build Lovelock from your own SimEarth DOS copy.",
            k_colors[COL_DIM]);

    /* Step 1: SimEarth folder */
    fb_text(16, 54, "1. SIMEARTH DOS FOLDER", k_colors[COL_ACCENT]);
    draw_text_field(&g_game_field, k_game_field, W_GAME_FIELD,
                    "Path to the folder containing SIMEARTH.EXE");
    draw_button(k_game_find, W_FIND, "Find...", 0);
    draw_button(k_game_browse, W_GAME_BROWSE, "Browse...", 0);

    fb_fill(k_checklist.x, k_checklist.y, k_checklist.w, k_checklist.h,
            k_colors[COL_PANEL]);
    fb_frame(k_checklist.x, k_checklist.y, k_checklist.w, k_checklist.h,
             k_colors[COL_BORDER_DIM]);
    for (int i = 0; i < BUILDER_REQUIRED_COUNT; i++) {
        int col = i / 5;
        int row = i % 5;
        int found = (g_game_mask >> i) & 1u;
        char line[48];
        snprintf(line, sizeof line, "[%c] %s", found ? '+' : ' ',
                 builder_required_files[i]);
        int x = k_checklist.x + 10 + col * 300;
        int y = k_checklist.y + 6 + row * 14;
        fb_text(x, y, line, found ? k_colors[COL_GREEN] : RGB(255, 124, 124));
    }

    uint32_t msg_color = g_game_ok ? k_colors[COL_GREEN]
                        : (!g_game_field.text[0] ? k_colors[COL_DIM]
                                                 : k_colors[COL_RED]);
    fb_text(16, 180, g_game_msg, msg_color);

    /* Step 2: data folder */
    fb_text(16, 196, "2. DATA FOLDER (builds, saves and logs)",
            k_colors[COL_ACCENT]);
    draw_text_field(&g_data_field, k_data_field, W_DATA_FIELD,
                    "Folder for the built game, saves and logs");
    draw_button(k_data_browse, W_DATA_BROWSE, "Browse...", 0);
    fb_text(16, 238, g_data_ok
                         ? "Builds, saves, logs and host.ini stay in this folder."
                         : "Enter a folder for the built game and saves.",
            g_data_ok ? k_colors[COL_DIM] : k_colors[COL_RED]);

    /* Progress bar + status */
    int progress;
    int prog_tone;
    if (g_job_running) {
        progress = g_job_progress;
        prog_tone = 0;
    } else if (g_build_ready) {
        progress = 1000;
        prog_tone = 1;
    } else if (g_has_job_result && g_last_job_kind == 1 &&
               g_last_job_result != 0) {
        progress = g_job_progress;
        prog_tone = 2;
    } else {
        progress = g_job_running ? g_job_progress : 0;
        prog_tone = 0;
    }
    if (progress < 0) progress = 0;
    if (progress > 1000) progress = 1000;
    fb_fill(k_progress.x, k_progress.y, k_progress.w, k_progress.h,
            k_colors[COL_FIELD]);
    fb_frame(k_progress.x, k_progress.y, k_progress.w, k_progress.h,
             k_colors[COL_BORDER_DIM]);
    int inner_w = k_progress.w - 4;
    int fill_w = (inner_w * progress) / 1000;
    uint32_t fill_col = prog_tone == 1 ? k_colors[COL_GREEN]
                        : prog_tone == 2 ? k_colors[COL_RED]
                                         : k_colors[COL_STEP];
    if (fill_w > 0)
        fb_fill(k_progress.x + 2, k_progress.y + 2, fill_w, k_progress.h - 4,
                fill_col);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", (progress + 5) / 10);
    fb_text(544, 257, pct, prog_tone == 1 ? k_colors[COL_GREEN]
                     : prog_tone == 2 ? k_colors[COL_RED]
                                      : k_colors[COL_TEXT]);

    const char *status = g_job_running ? g_job_status : idle_status_text();
    uint32_t status_col = k_colors[COL_TEXT];
    if (g_job_running) status_col = k_colors[COL_ACCENT];
    else if (g_ui_notice[0]) status_col = k_colors[COL_ACCENT];
    else if (g_has_job_result && g_last_job_kind == 1 &&
             g_last_job_result != 0) status_col = k_colors[COL_RED];
    else if (g_has_job_result && g_last_job_kind == 1 &&
             g_last_job_result == 0) status_col = k_colors[COL_GREEN];
    fb_text_clip(16, 274, status, status_col, 12, GUI_W - 24);

    /* Log pane */
    fb_fill(k_log_panel.x, k_log_panel.y, k_log_panel.w, k_log_panel.h,
            k_colors[COL_LOG]);
    fb_frame(k_log_panel.x, k_log_panel.y, k_log_panel.w, k_log_panel.h,
             k_colors[COL_BORDER_DIM]);
    int max_scroll = g_ui_log_n > GUI_LOG_VISIBLE
                         ? g_ui_log_n - GUI_LOG_VISIBLE : 0;
    if (g_log_scroll > max_scroll) g_log_scroll = max_scroll;
    int first = g_ui_log_n > GUI_LOG_VISIBLE
                    ? g_ui_log_n - GUI_LOG_VISIBLE - g_log_scroll : 0;
    int ty = k_log_panel.y + 6;
    int clip_x = k_log_panel.x + 5;
    int clip_w = k_log_panel.w - 14;
    if (g_ui_log_n == 0) {
        fb_text_clip(k_log_panel.x + 6, ty, "Build output will appear here.",
                     RGB(92, 114, 132), clip_x, clip_w);
    } else {
        for (int i = 0; i < GUI_LOG_VISIBLE; i++) {
            int idx = first + i;
            if (idx >= g_ui_log_n) break;
            fb_text_clip(k_log_panel.x + 6, ty + i * 8,
                         g_ui_log[idx].text, log_kind_color(g_ui_log[idx].kind),
                         clip_x, clip_w);
        }
    }
    if (max_scroll > 0) {
        int track_y = k_log_panel.y + 5;
        int track_h = k_log_panel.h - 10;
        fb_fill(k_log_panel.x + k_log_panel.w - 6, track_y, 3, track_h,
                RGB(16, 42, 58));
        int thumb_h = (track_h * GUI_LOG_VISIBLE) / g_ui_log_n;
        if (thumb_h < 5) thumb_h = 5;
        int top_line = first;
        int range = max_scroll > 0 ? max_scroll : 1;
        int thumb_y = track_y + ((track_h - thumb_h) * top_line) / range;
        fb_fill(k_log_panel.x + k_log_panel.w - 6, thumb_y, 3, thumb_h,
                k_colors[COL_BORDER]);
    }

    /* Buttons + footer */
    draw_button(k_build_btn, W_BUILD, "Build Lovelock", 0);
    draw_button(k_play_btn, W_PLAY, "Play Lovelock", 1);
    draw_button(k_quit_btn, W_QUIT, "Quit", 2);
    const char *hint = g_find_open
        ? "Up/Down: select   Tab: next control   Enter: activate   Esc: close"
        : "Tab: next control   Enter: activate   Esc: quit";
    fb_text((GUI_W - fb_text_width(hint, 1)) / 2, 390, hint,
            RGB(104, 124, 142));
    if (g_find_open) render_find_panel();
}

/* ---- actions ----------------------------------------------------------- */

static void set_field_text(TextField *f, const char *text)
{
    copy_text(f->text, sizeof f->text, text);
    f->cursor = (int)strlen(f->text);
    f->scroll = 0;
}

static void field_insert(TextField *f, const unsigned char *data, int len)
{
    if (!len) return;
    int n = (int)strlen(f->text);
    if (f->cursor < 0) f->cursor = 0;
    if (f->cursor > n) f->cursor = n;
    if (len > (int)sizeof f->text - 1 - n) len = (int)sizeof f->text - 1 - n;
    if (len <= 0) return;
    memmove(f->text + f->cursor + len, f->text + f->cursor,
            (size_t)(n - f->cursor + 1));
    memcpy(f->text + f->cursor, data, (size_t)len);
    f->cursor += len;
    g_validation_dirty = 1;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
}

static void field_backspace(TextField *f)
{
    int n = (int)strlen(f->text);
    if (f->cursor <= 0 || n <= 0) return;
    if (f->cursor > n) f->cursor = n;
    memmove(f->text + f->cursor - 1, f->text + f->cursor,
            (size_t)(n - f->cursor + 1));
    f->cursor--;
    g_validation_dirty = 1;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
}

static void field_delete(TextField *f)
{
    int n = (int)strlen(f->text);
    if (f->cursor >= n) return;
    memmove(f->text + f->cursor, f->text + f->cursor + 1,
            (size_t)(n - f->cursor));
    g_validation_dirty = 1;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
}

static void save_if_field_focus(int old_focus)
{
    if (old_focus == W_GAME_FIELD || old_focus == W_DATA_FIELD)
        config_save();
}

static void set_focus(int id)
{
    if (g_focus == id) return;
    save_if_field_focus(g_focus);
    g_focus = id;
}

static void cycle_focus(int dir)
{
    int n = (int)(sizeof k_focus_order / sizeof k_focus_order[0]);
    int cur = -1;
    for (int i = 0; i < n; i++)
        if (k_focus_order[i] == g_focus) cur = i;
    if (cur < 0) cur = dir > 0 ? -1 : 0;
    for (int step = 0; step < n; step++) {
        cur = (cur + dir + n) % n;
        int id = k_focus_order[cur];
        if (widget_enabled(id)) {
            set_focus(id);
            return;
        }
    }
}

static void apply_picked_folder(int which, const char *path)
{
    TextField *f = which == W_GAME_FIELD ? &g_game_field : &g_data_field;
    set_field_text(f, path);
    f->scroll = 0;
    g_validation_dirty = 1;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
    config_save();
}

static void ui_browse(int which)
{
    char out[BUILDER_PATH_MAX];
    out[0] = '\0';
    int r = 0;
    if (g_script_active) {
        if (!g_pending_pick_valid) {
            copy_text(g_ui_notice, sizeof g_ui_notice,
                      "Script has no pick: queued for this Browse click.");
            return;
        }
        g_pending_pick_valid = 0;
        if (!g_pending_pick_cancel) {
            copy_text(out, sizeof out, g_pending_pick);
            r = 1;
        }
    } else {
        TextField *f = which == W_GAME_FIELD ? &g_game_field : &g_data_field;
        const char *title = which == W_GAME_FIELD
                                ? "Choose your SimEarth DOS folder"
                                : "Choose Lovelock's data folder";
        r = plat_pick_folder(title, f->text, out, sizeof out);
        if (r < 0) {
            copy_text(g_ui_notice, sizeof g_ui_notice,
                      "Folder picker unavailable: type the folder path instead.");
            return;
        }
    }
    if (r > 0 && out[0]) {
        apply_picked_folder(which, out);
        g_focus = which;
    }
}

static void find_thread(void *arg)
{
    (void)arg;
    builder_detect_games(g_find_root[0] ? g_find_root : NULL, &g_find_cancel,
                         &g_find);
    plat_mutex_lock(g_lock);
    g_job.running = 0;
    plat_mutex_unlock(g_lock);
}

/* Search common locations, or only inside root when it is not NULL. */
static void start_find_job(const char *root)
{
    if (g_worker_kind != 0) return;
    copy_text(g_find_root, sizeof g_find_root, root);
    save_if_field_focus(g_focus);
    g_find.count = 0;
    g_find_cancel = 0;
    g_find_sel = -1;
    g_find_top = 0;
    g_ui_notice[0] = '\0';
    plat_mutex_lock(g_lock);
    g_job.running = 1;
    plat_mutex_unlock(g_lock);
    g_worker_kind = 3;
    g_worker = plat_thread_start(find_thread, NULL);
    if (!g_worker) {
        plat_mutex_lock(g_lock);
        g_job.running = 0;
        plat_mutex_unlock(g_lock);
        g_worker_kind = 0;
        copy_text(g_ui_notice, sizeof g_ui_notice,
                  "Could not start the search. Use Browse instead.");
        return;
    }
    g_find_open = 1;
    g_focus = W_FIND_CLOSE;
    g_pressed = W_NONE;
}

static void close_find(void)
{
    g_find_cancel = 1; /* harmless when no search is running */
    g_find_open = 0;
    g_find_sel = -1;
    g_focus = W_GAME_FIELD;
    g_redraw = 1;
}

static void find_select(int idx)
{
    if (idx < 0 || idx >= g_find.count) return;
    g_find_sel = idx;
    if (idx < g_find_top) g_find_top = idx;
    if (idx >= g_find_top + FIND_ROWS) g_find_top = idx - FIND_ROWS + 1;
    g_redraw = 1;
}

/* The user confirmed a candidate: same path as a Browse result, so the usual
 * validation and checklist decide whether it can be built. */
static void use_found_folder(void)
{
    if (g_find_sel < 0 || g_find_sel >= g_find.count) return;
    InstallCandidate c = g_find.items[g_find_sel];
    close_find();
    apply_picked_folder(W_GAME_FIELD, c.path);
    if (c.status != INSTALL_READY && c.truncated_mask)
        copy_text(g_ui_notice, sizeof g_ui_notice,
                  "Some files in this folder look truncated; the game may not start.");
}

static void handle_drop(const char *path)
{
    if (g_worker_kind != 0 || !path || !*path) return;
    if (g_find_open) close_find();
    char dir[BUILDER_PATH_MAX];
    copy_text(dir, sizeof dir, path);
    if (!builder_dir_exists(dir)) {
        const char *name = path;
        for (const char *p = path; *p; p++)
            if (*p == '/' || *p == '\\') name = p + 1;
        if (!gui_ieq(name, "SIMEARTH.EXE")) {
            copy_text(g_ui_notice, sizeof g_ui_notice,
                      "Drop a folder. If this is an archive, extract it first.");
            g_redraw = 1;
            return;
        }
        config_parent_dir(path, dir, sizeof dir);
    }
    unsigned mask = 0;
    if (builder_validate_game(dir, &mask, NULL, 0) == 0 || (mask & 1u)) {
        apply_picked_folder(W_GAME_FIELD, dir);
        g_focus = W_GAME_FIELD;
    } else {
        start_find_job(dir); /* the game may be in a subfolder */
    }
    g_redraw = 1;
}

static void start_build_job(void)
{
    if (g_validation_dirty) refresh_validation();
    if (g_worker_kind != 0) return;
    if (!g_game_ok || !g_data_ok) return;
    save_if_field_focus(g_focus);
    config_save();
    JobArg *arg = (JobArg *)calloc(1, sizeof *arg);
    if (!arg) {
        copy_text(g_ui_notice, sizeof g_ui_notice, "Out of memory.");
        return;
    }
    copy_text(arg->game, sizeof arg->game, g_game_field.text);
    copy_text(arg->data, sizeof arg->data, g_data_field.text);
    plat_mutex_lock(g_lock);
    g_job.kind = 1;
    g_job.running = 1;
    g_job.result = 0;
    g_job.play_exit = 0;
    g_job.progress = 0;
    copy_text(g_job.status, sizeof g_job.status, "Preparing to build...");
    g_job.fail_status[0] = '\0';
    g_job.hook_len = 0;
    g_job.log_dirty = 1;
    plat_mutex_unlock(g_lock);
    g_worker_kind = 1;
    g_play_hidden = 0;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
    g_focus = W_NONE;
    g_hover = W_NONE;
    g_pressed = W_NONE;
    g_worker = plat_thread_start(build_thread, arg);
    if (!g_worker) {
        plat_mutex_lock(g_lock);
        g_job.running = 0;
        copy_text(g_job.status, sizeof g_job.status, "Could not start build worker.");
        plat_mutex_unlock(g_lock);
        g_worker_kind = 0;
        free(arg);
        copy_text(g_ui_notice, sizeof g_ui_notice, "Could not start build worker.");
    }
    sync_shared_state();
}

static void start_play_job(void)
{
    if (g_validation_dirty) refresh_validation();
    if (g_worker_kind != 0) return;
    if (!g_build_ready) return;
    if (!builder_build_ready(g_data_field.text, NULL, 0)) {
        g_validation_dirty = 1;
        return;
    }
    save_if_field_focus(g_focus);
    config_save();
    JobArg *arg = (JobArg *)calloc(1, sizeof *arg);
    if (!arg) {
        copy_text(g_ui_notice, sizeof g_ui_notice, "Out of memory.");
        return;
    }
    copy_text(arg->data, sizeof arg->data, g_data_field.text);
    plat_mutex_lock(g_lock);
    g_job.kind = 2;
    g_job.running = 1;
    g_job.result = 0;
    g_job.play_exit = 0;
    copy_text(g_job.status, sizeof g_job.status, "Launching Lovelock...");
    g_job.fail_status[0] = '\0';
    g_job.hook_len = 0;
    g_job.log_dirty = 1;
    plat_mutex_unlock(g_lock);
    g_worker_kind = 2;
    g_play_hidden = 1;
    g_has_job_result = 0;
    g_ui_notice[0] = '\0';
    g_focus = W_NONE;
    g_hover = W_NONE;
    g_pressed = W_NONE;
    g_window_visible = 0;
    plat_set_visible(0);
    g_worker = plat_thread_start(play_thread, arg);
    if (!g_worker) {
        plat_mutex_lock(g_lock);
        g_job.running = 0;
        copy_text(g_job.status, sizeof g_job.status, "Could not start game worker.");
        plat_mutex_unlock(g_lock);
        g_worker_kind = 0;
        g_play_hidden = 0;
        g_window_visible = 1;
        plat_set_visible(1);
        free(arg);
        copy_text(g_ui_notice, sizeof g_ui_notice, "Could not start game worker.");
        return;
    }
    sync_shared_state();
}

static void activate_widget(int id)
{
    if (!widget_enabled(id)) return;
    switch (id) {
    case W_GAME_BROWSE:
        ui_browse(W_GAME_FIELD);
        break;
    case W_DATA_BROWSE:
        ui_browse(W_DATA_FIELD);
        break;
    case W_FIND:
        start_find_job(NULL);
        break;
    case W_FIND_LIST:
    case W_FIND_USE:
        use_found_folder();
        break;
    case W_FIND_BROWSE:
        close_find();
        ui_browse(W_GAME_FIELD);
        break;
    case W_FIND_CLOSE:
        close_find();
        break;
    case W_BUILD:
        start_build_job();
        break;
    case W_PLAY:
        start_play_job();
        break;
    case W_QUIT:
        if (g_worker_kind == 0) {
            config_save();
            g_quit_requested = 1;
        }
        break;
    default:
        break;
    }
}

/* ---- input handling ---------------------------------------------------- */

static void set_log_scroll(int delta)
{
    g_log_scroll += delta;
    int max_scroll = g_ui_log_n > GUI_LOG_VISIBLE
                         ? g_ui_log_n - GUI_LOG_VISIBLE : 0;
    if (g_log_scroll < 0) g_log_scroll = 0;
    if (g_log_scroll > max_scroll) g_log_scroll = max_scroll;
    g_redraw = 1;
}

static void update_hover(int x, int y)
{
    g_mouse_x = x;
    g_mouse_y = y;
    int id = (x >= 0 && y >= 0) ? widget_at(x, y) : W_NONE;
    if (id != g_hover) {
        g_hover = id;
        g_redraw = 1;
    }
}

static void mouse_down_at(int x, int y)
{
    if (g_validation_dirty) refresh_validation();
    update_hover(x, y);
    int id = widget_at(x, y);
    if (id == W_GAME_FIELD || id == W_DATA_FIELD) {
        if (!widget_enabled(id)) return;
        set_focus(id);
        TextField *f = id == W_GAME_FIELD ? &g_game_field : &g_data_field;
        Rect r = widget_rect(id);
        int visible = (r.w - 12) / 8;
        if (visible < 1) visible = 1;
        (void)visible;
        adjust_field_scroll(f, r.w);
        int col = (x - (r.x + 6)) / 8;
        if (col < 0) col = 0;
        int pos = f->scroll + col;
        int len = (int)strlen(f->text);
        if (pos > len) pos = len;
        if (pos < 0) pos = 0;
        f->cursor = pos;
        g_redraw = 1;
        return;
    }
    if (id == W_FIND_LIST) {
        if (!widget_enabled(id)) return;
        g_focus = id;
        find_select(g_find_top + (y - k_find_list.y - 2) / FIND_ROW_H);
        return;
    }
    if (id != W_NONE && id != W_LOG) {
        if (!widget_enabled(id)) return;
        set_focus(id);
        g_pressed = id;
        g_redraw = 1;
    }
}

static void mouse_up_at(int x, int y)
{
    if (g_validation_dirty) refresh_validation();
    update_hover(x, y);
    int id = widget_at(x, y);
    int pressed = g_pressed;
    g_pressed = W_NONE;
    if (pressed != W_NONE && pressed == id)
        activate_widget(pressed);
    g_redraw = 1;
}

static void handle_key(int key, int shift)
{
    if (key == PLAT_KEY_TAB) {
        cycle_focus(shift ? -1 : 1);
        g_redraw = 1;
        return;
    }
    if (g_find_open && key == PLAT_KEY_ESCAPE) {
        close_find();
        return;
    }
    if (g_find_open && g_worker_kind == 0 &&
        (key == PLAT_KEY_UP || key == PLAT_KEY_DOWN)) {
        if (g_find_sel < 0) find_select(0);
        else find_select(g_find_sel + (key == PLAT_KEY_UP ? -1 : 1));
        return;
    }
    if (key == PLAT_KEY_ESCAPE) {
        if (g_worker_kind == 0) {
            config_save();
            g_quit_requested = 1;
        }
        return;
    }
    if (key == PLAT_KEY_PAGEUP) {
        set_log_scroll(GUI_LOG_VISIBLE - 1);
        return;
    }
    if (key == PLAT_KEY_PAGEDOWN) {
        set_log_scroll(-(GUI_LOG_VISIBLE - 1));
        return;
    }
    if ((g_focus == W_GAME_FIELD || g_focus == W_DATA_FIELD) &&
        widget_enabled(g_focus)) {
        TextField *f = g_focus == W_GAME_FIELD ? &g_game_field : &g_data_field;
        int n = (int)strlen(f->text);
        int changed = 0;
        if (key == PLAT_KEY_LEFT) {
            if (f->cursor > 0) f->cursor--;
        } else if (key == PLAT_KEY_RIGHT) {
            if (f->cursor < n) f->cursor++;
        } else if (key == PLAT_KEY_HOME) {
            f->cursor = 0;
        } else if (key == PLAT_KEY_END) {
            f->cursor = n;
        } else if (key == PLAT_KEY_BACKSPACE) {
            field_backspace(f);
            changed = 1;
        } else if (key == PLAT_KEY_DELETE) {
            field_delete(f);
            changed = 1;
        } else if (key == PLAT_KEY_ENTER) {
            config_save();
            cycle_focus(1);
        }
        (void)changed;
        g_redraw = 1;
        return;
    }
    if (key == PLAT_KEY_ENTER) {
        if (g_focus != W_NONE) activate_widget(g_focus);
        g_redraw = 1;
    }
}

static void handle_event(const PlatEvent *ev)
{
    switch (ev->type) {
    case PLAT_EV_REDRAW:
        g_redraw = 1;
        break;
    case PLAT_EV_DROP:
        handle_drop(ev->path);
        free(ev->path);
        break;
    case PLAT_EV_QUIT:
        if (g_worker_kind == 3) {
            g_find_cancel = 1; /* the main loop exits once it has stopped */
            g_quit_requested = 1;
        }
        if (g_worker_kind == 0) {
            config_save();
            g_quit_requested = 1;
        }
        break;
    case PLAT_EV_MOUSE_MOVE:
        update_hover(ev->x, ev->y);
        break;
    case PLAT_EV_MOUSE_DOWN:
        if (ev->button == 1) mouse_down_at(ev->x, ev->y);
        break;
    case PLAT_EV_MOUSE_UP:
        if (ev->button == 1) mouse_up_at(ev->x, ev->y);
        break;
    case PLAT_EV_WHEEL:
        if (g_find_open) {
            if (g_worker_kind != 0) break;
            g_find_top -= ev->wheel;
            if (g_find_top > g_find.count - FIND_ROWS)
                g_find_top = g_find.count - FIND_ROWS;
            if (g_find_top < 0) g_find_top = 0;
            g_redraw = 1;
            break;
        }
        set_log_scroll(ev->wheel * 3);
        break;
    case PLAT_EV_KEY:
        handle_key(ev->key, ev->shift);
        break;
    case PLAT_EV_TEXT:
        if ((g_focus == W_GAME_FIELD || g_focus == W_DATA_FIELD) &&
            widget_enabled(g_focus)) {
            TextField *f = g_focus == W_GAME_FIELD ? &g_game_field
                                                   : &g_data_field;
            field_insert(f, ev->text, ev->text_len);
            g_redraw = 1;
        }
        break;
    default:
        break;
    }
}

/* ---- worker completion ------------------------------------------------- */

static void sync_shared_state(void);

static void poll_worker_completion(void)
{
    if (!g_worker) return;
    int running;
    plat_mutex_lock(g_lock);
    running = g_job.running;
    plat_mutex_unlock(g_lock);
    if (running) return;
    int kind = g_worker_kind;
    plat_thread_wait(g_worker);
    g_worker = NULL;
    g_worker_kind = 0;
    sync_shared_state();
    if (kind == 3) {
        if (g_find_open) g_focus = g_find.count ? W_FIND_LIST : W_FIND_BROWSE;
        g_redraw = 1;
        return;
    }
    g_last_job_kind = kind;
    g_last_job_result = g_job_result;
    g_has_job_result = 1;
    if (kind == 2) {
        g_play_hidden = 0;
        g_window_visible = 1;
        plat_set_visible(1);
    } else if (g_job_result == 0) {
        g_job_progress = 1000;
    }
    g_validation_dirty = 1;
    refresh_validation();
    g_focus = (kind == 1 && g_job_result != 0) ? W_GAME_FIELD : W_PLAY;
    g_redraw = 1;
}

/* ---- test-only scripted UI backend ------------------------------------ */

static int script_key_code(const char *name)
{
    if (gui_ieq(name, "left")) return PLAT_KEY_LEFT;
    if (gui_ieq(name, "right")) return PLAT_KEY_RIGHT;
    if (gui_ieq(name, "up")) return PLAT_KEY_UP;
    if (gui_ieq(name, "down")) return PLAT_KEY_DOWN;
    if (gui_ieq(name, "home")) return PLAT_KEY_HOME;
    if (gui_ieq(name, "end")) return PLAT_KEY_END;
    if (gui_ieq(name, "backspace")) return PLAT_KEY_BACKSPACE;
    if (gui_ieq(name, "delete")) return PLAT_KEY_DELETE;
    if (gui_ieq(name, "enter") || gui_ieq(name, "return")) return PLAT_KEY_ENTER;
    if (gui_ieq(name, "esc") || gui_ieq(name, "escape")) return PLAT_KEY_ESCAPE;
    if (gui_ieq(name, "tab")) return PLAT_KEY_TAB;
    if (gui_ieq(name, "pgup") || gui_ieq(name, "pageup")) return PLAT_KEY_PAGEUP;
    if (gui_ieq(name, "pgdn") || gui_ieq(name, "pagedown")) return PLAT_KEY_PAGEDOWN;
    return PLAT_KEY_NONE;
}

static void script_add(const char *cmd)
{
    if (g_script_n >= GUI_MAX_SCRIPT) return;
    const char *colon = strchr(cmd, ':');
    char name[64];
    const char *arg = "";
    if (colon) {
        size_t n = (size_t)(colon - cmd);
        if (n >= sizeof name) n = sizeof name - 1;
        memcpy(name, cmd, n);
        name[n] = '\0';
        arg = colon + 1;
    } else {
        copy_text(name, sizeof name, cmd);
    }
    ScriptCmd *c = &g_script[g_script_n];
    memset(c, 0, sizeof *c);
    if (gui_ieq(name, "click")) {
        if (sscanf(arg, "%d:%d", &c->x, &c->y) == 2) c->kind = SC_CLICK;
    } else if (gui_ieq(name, "move")) {
        if (sscanf(arg, "%d:%d", &c->x, &c->y) == 2) c->kind = SC_MOVE;
    } else if (gui_ieq(name, "text")) {
        c->kind = SC_TEXT;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "key")) {
        c->kind = SC_KEY;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "wait")) {
        c->kind = SC_WAIT;
        c->ms = atoi(arg);
    } else if (gui_ieq(name, "wait-idle")) {
        c->kind = SC_WAIT_IDLE;
    } else if (gui_ieq(name, "wait-job")) {
        c->kind = SC_WAIT_JOB;
    } else if (gui_ieq(name, "pick")) {
        c->kind = SC_PICK;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "drop")) {
        c->kind = SC_DROP;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "dump-state")) {
        c->kind = SC_DUMP_STATE;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "snap")) {
        c->kind = SC_SNAP;
        c->arg = gui_strdup(arg);
    } else if (gui_ieq(name, "quit")) {
        c->kind = SC_QUIT;
        c->code = *arg ? atoi(arg) : 0;
    }
    if (c->kind != 0) g_script_n++;
}

static void script_parse(void)
{
    const char *spec = getenv("LOVELOCK_BUILDER_UI_SCRIPT");
    if (!spec || !*spec) return;
    g_script_active = 1;
    char *copy = gui_strdup(spec);
    if (!copy) return;
    char *p = copy;
    while (*p && g_script_n < GUI_MAX_SCRIPT) {
        char *semi = strchr(p, ';');
        if (semi) *semi = '\0';
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == '\n' ||
                           p[len - 1] == ' ' || p[len - 1] == '\t'))
            p[--len] = '\0';
        if (*p) script_add(p);
        if (!semi) break;
        p = semi + 1;
    }
    free(copy);
}

static void put_u16le(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put_u32le(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

static int write_framebuffer_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int row_bytes = GUI_W * 3;
    int pad = (4 - (row_bytes % 4)) % 4;
    uint32_t image_size = (uint32_t)((row_bytes + pad) * GUI_H);
    unsigned char hdr[54];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B';
    hdr[1] = 'M';
    put_u32le(hdr + 2, 54 + image_size);
    put_u32le(hdr + 10, 54);
    put_u32le(hdr + 14, 40);
    put_u32le(hdr + 18, GUI_W);
    put_u32le(hdr + 22, GUI_H);
    put_u16le(hdr + 26, 1);
    put_u16le(hdr + 28, 24);
    put_u32le(hdr + 30, 0);
    put_u32le(hdr + 34, image_size);
    put_u32le(hdr + 38, 2835);
    put_u32le(hdr + 42, 2835);
    fwrite(hdr, 1, sizeof hdr, f);
    unsigned char row[GUI_W * 3 + 4];
    for (int y = GUI_H - 1; y >= 0; y--) {
        for (int x = 0; x < GUI_W; x++) {
            uint32_t c = g_fb[y * GUI_W + x];
            row[x * 3 + 0] = (unsigned char)(c & 0xff);
            row[x * 3 + 1] = (unsigned char)((c >> 8) & 0xff);
            row[x * 3 + 2] = (unsigned char)((c >> 16) & 0xff);
        }
        if (pad) memset(row + row_bytes, 0, (size_t)pad);
        fwrite(row, 1, (size_t)(row_bytes + pad), f);
    }
    fclose(f);
    return 0;
}

static void dump_state_file(const char *path)
{
    if (g_validation_dirty) refresh_validation();
    sync_shared_state();
    FILE *f = fopen(path, "wb");
    if (!f) return;
    const char *job = "idle";
    if (g_worker_kind == 1) job = "build";
    else if (g_worker_kind == 2) job = "play";
    else if (g_worker_kind == 3) job = "find";
    fprintf(f, "game=%s\n", g_game_field.text);
    fprintf(f, "data=%s\n", g_data_field.text);
    fprintf(f, "game_ok=%d\n", g_game_ok);
    fprintf(f, "game_mask=%u\n", g_game_mask);
    fprintf(f, "game_msg=%s\n", g_game_msg);
    fprintf(f, "data_ok=%d\n", g_data_ok);
    fprintf(f, "build_ready=%d\n", g_build_ready);
    fprintf(f, "build_enabled=%d\n", widget_enabled(W_BUILD));
    fprintf(f, "play_enabled=%d\n", widget_enabled(W_PLAY));
    fprintf(f, "job=%s\n", job);
    fprintf(f, "job_running=%d\n", g_job_running ? 1 : 0);
    fprintf(f, "job_kind=%d\n", g_job_kind);
    fprintf(f, "job_result=%d\n", g_job_result);
    fprintf(f, "play_exit=%d\n", g_job_play_exit);
    fprintf(f, "progress=%d\n", g_job_progress);
    fprintf(f, "status=%s\n", g_job_running ? g_job_status : idle_status_text());
    fprintf(f, "notice=%s\n", g_ui_notice);
    fprintf(f, "focus=%d\n", g_focus);
    fprintf(f, "window_visible=%d\n", g_window_visible);
    fprintf(f, "log_count=%d\n", g_ui_log_n);
    fprintf(f, "find_open=%d\n", g_find_open);
    if (g_worker_kind != 3) {
        fprintf(f, "find_count=%d\n", g_find.count);
        fprintf(f, "find_selected=%d\n", g_find_sel);
        fprintf(f, "find_stopped=%s\n", install_stop_name(g_find.stop));
        fprintf(f, "use_enabled=%d\n", widget_enabled(W_FIND_USE));
        for (int i = 0; i < g_find.count; i++)
            fprintf(f, "find_%d=%s|%d|%s\n", i,
                    install_status_name(g_find.items[i].status),
                    g_find.items[i].found, g_find.items[i].path);
    }
    fprintf(f, "---LOG---\n");
    for (int i = 0; i < g_ui_log_n; i++)
        fprintf(f, "%u:%s\n", (unsigned)g_ui_log[i].kind, g_ui_log[i].text);
    fclose(f);
}

static void script_tick(uint64_t now)
{
    if (!g_script_active) return;
    while (g_script_pos < g_script_n) {
        if (g_validation_dirty) refresh_validation();
        ScriptCmd *c = &g_script[g_script_pos];
        if (c->kind == SC_WAIT) {
            if (!c->wait_set) {
                c->wait_until = now + (uint64_t)c->ms;
                c->wait_set = 1;
            }
            if (now < c->wait_until) return;
            g_script_pos++;
            continue;
        }
        if (c->kind == SC_WAIT_IDLE) {
            if (g_worker) return;
            g_script_pos++;
            continue;
        }
        if (c->kind == SC_WAIT_JOB) {
            if (!g_worker) {
                if (!c->wait_set) {
                    c->wait_set = 1;
                    c->wait_until = now + 200;
                    return;
                }
                if (now < c->wait_until) return;
                /* No job started (e.g. the button was disabled): let the
                 * script continue so tests fail with a state diff instead of
                 * hanging forever. */
            }
            c->wait_set = 0;
            g_script_pos++;
            continue;
        }
        switch (c->kind) {
        case SC_CLICK:
            mouse_down_at(c->x, c->y);
            mouse_up_at(c->x, c->y);
            break;
        case SC_MOVE:
            update_hover(c->x, c->y);
            break;
        case SC_TEXT:
            if (c->arg && (g_focus == W_GAME_FIELD || g_focus == W_DATA_FIELD) &&
                widget_enabled(g_focus)) {
                TextField *f = g_focus == W_GAME_FIELD ? &g_game_field
                                                       : &g_data_field;
                field_insert(f, (const unsigned char *)c->arg,
                             (int)strlen(c->arg));
                g_redraw = 1;
            }
            break;
        case SC_KEY:
            if (c->arg) {
                int key = script_key_code(c->arg);
                if (key != PLAT_KEY_NONE) handle_key(key, 0);
            }
            break;
        case SC_PICK:
            g_pending_pick_valid = 1;
            if (!c->arg || !c->arg[0] || !strcmp(c->arg, "-")) {
                g_pending_pick_cancel = 1;
                g_pending_pick[0] = '\0';
            } else {
                g_pending_pick_cancel = 0;
                copy_text(g_pending_pick, sizeof g_pending_pick, c->arg);
            }
            break;
        case SC_DROP:
            if (c->arg) handle_drop(c->arg);
            break;
        case SC_DUMP_STATE:
            if (c->arg && c->arg[0]) dump_state_file(c->arg);
            break;
        case SC_SNAP:
            if (c->arg && c->arg[0]) {
                render_frame();
                write_framebuffer_bmp(c->arg);
            }
            break;
        case SC_QUIT:
            config_save();
            g_quit_requested = 1;
            g_script_code = c->code;
            break;
        default:
            break;
        }
        g_script_pos++;
    }
    if (g_script_pos >= g_script_n && !g_worker && !g_quit_requested) {
        config_save();
        g_quit_requested = 1;
    }
}

/* ---- main GUI loop ----------------------------------------------------- */

int builder_gui_run(const char *initial_game, const char *initial_data)
{
    char saved_game[BUILDER_PATH_MAX];
    char saved_data[BUILDER_PATH_MAX];
    config_load(saved_game, sizeof saved_game, saved_data, sizeof saved_data);

    const char *env_game = getenv("LOVELOCK_BUILDER_GAME");
    const char *env_data = getenv("LOVELOCK_BUILDER_DATA");
    char default_data[BUILDER_PATH_MAX];
    if (!builder_default_data_dir(default_data, sizeof default_data))
        copy_text(default_data, sizeof default_data, "LovelockData");

    const char *start_game = (initial_game && *initial_game) ? initial_game
                             : (env_game && *env_game) ? env_game
                             : saved_game;
    const char *start_data = (initial_data && *initial_data) ? initial_data
                             : (env_data && *env_data) ? env_data
                             : saved_data[0] ? saved_data
                             : default_data;
    set_field_text(&g_game_field, start_game);
    set_field_text(&g_data_field, start_data);

    script_parse();
    g_lock = plat_mutex_create();
    if (!g_lock) return 1;
    memset(&g_job, 0, sizeof g_job);
    builder_set_output_hook(gui_output_hook, NULL);
    if (plat_init("Lovelock Builder", g_script_active) != 0) {
        builder_set_output_hook(NULL, NULL);
        plat_mutex_destroy(g_lock);
        g_lock = NULL;
        return 1;
    }

    refresh_validation();
    sync_shared_state();
    render_frame();
    plat_present(g_fb, GUI_W, GUI_H);

    int exit_code = 0;
    while (!(g_quit_requested && !g_worker)) {
        PlatEvent ev;
        int got = 0;
        while (plat_poll_event(&ev, got ? 0 : 15) > 0) {
            got = 1;
            handle_event(&ev);
            if (g_quit_requested && !g_worker) break;
        }
        poll_worker_completion();
        script_tick(plat_ticks_ms());
        poll_worker_completion();
        if (g_validation_dirty) {
            refresh_validation();
            g_redraw = 1;
        }
        if (g_worker || g_redraw) {
            sync_shared_state();
            render_frame();
            plat_present(g_fb, GUI_W, GUI_H);
            g_redraw = 0;
        }
    }
    exit_code = g_script_active ? g_script_code : 0;
    builder_set_output_hook(NULL, NULL);
    plat_shutdown();
    plat_mutex_destroy(g_lock);
    g_lock = NULL;
    for (int i = 0; i < g_script_n; i++)
        free(g_script[i].arg);
    g_script_n = 0;
    return exit_code;
}
