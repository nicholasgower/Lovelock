/* page_setup.c - see page_setup.h. */
#include "page_setup.h"
#include "host_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define GAP 6
#define STALE_TICKS 8           /* 0.4 s after the last key */
#define T(key, english) host_text("setup." key, english)

static const char *const g_files[] = { LOVELOCK_GAME_FILES };
typedef char files_match[sizeof g_files / sizeof g_files[0] == PAGE_SETUP_FILES ? 1 : -1];

static void say(PageSetup *ps, const char *fmt, ...)
{
    char line[4 * PAGE_SETUP_PATH];
    va_list ap;
    if (!ps->host.log) return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    ps->host.log(ps->host.user, line);
}

/* A typed or pasted folder without the quotes that Explorer's "Copy as path"
 * adds, or spaces around it. */
static void clean(const char *text, char *out)
{
    while (*text == ' ' || *text == '"') text++;
    size_t n = strlen(text);
    while (n > 0 && (text[n - 1] == ' ' || text[n - 1] == '"')) n--;
    memmove(out, text, n);
    out[n] = '\0';
}

static int count(const PageSetup *ps, PageSetupFile what)
{
    int n = 0;
    for (int i = 0; i < PAGE_SETUP_FILES; i++) n += ps->file[i] == what;
    return n;
}

/* ---- layout -------------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, intro, list, note, text2, status;
    HwRect item[PAGE_SETUP_ITEMS];      /* w == 0: not shown */
    HwFont font;
} Layout;

static const char *label(const PageSetup *ps, int item)
{
    switch (item) {
    case PAGE_SETUP_CHOOSE: return T("choose", "Choose...");
    case PAGE_SETUP_SAVES: return T("copy_saves", "Copy old saves...");
    case PAGE_SETUP_NO_SAVES: return T("no_saves", "Don't copy");
    case PAGE_SETUP_QUIT: return T("quit", "Quit");
    case PAGE_SETUP_BACK: return T("back", "Back");
    case PAGE_SETUP_NEXT:
        return ps->screen ? T("start", "Start SimEarth") : T("next", "Next");
    default: return "";
    }
}

static const char *intro(const PageSetup *ps)
{
    return ps->screen
        ? T("intro_data", "Folder for your planets.  It can be a synced one:")
        : T("intro_game", "Choose the folder with your copy of SimEarth for DOS, or "
                          "drop it on this window.  Lovelock only reads it.");
}

/* Below the save folder. */
#define NOTE_SIZE (PAGE_SETUP_PATH + 512)
static void data_note(const PageSetup *ps, char out[NOTE_SIZE])
{
    if (ps->only_saves) snprintf(out, NOTE_SIZE, "%s", ps->why);
    else if (ps->data_fixed) snprintf(out, NOTE_SIZE, "%s", ps->data_fixed);
    else snprintf(out, NOTE_SIZE, "%s %s", T("game_is", "SimEarth folder:"), ps->game);
}

static void layout(const PageSetup *ps, HwView v, Layout *lo)
{
    memset(lo, 0, sizeof *lo);
    int roomy = v.w >= 560 && v.h >= 300, m = roomy ? 8 : 0;
    lo->font = roomy ? HW_FONT_14 : HW_FONT_8;
    int lh = (int)lo->font + 2, bh = lh + (roomy ? 6 : 4), pad = roomy ? 12 : 4;
    int pw = v.w - 2 * m;
    if (pw > 720) pw = 720;
    int ix = (v.w - pw) / 2 + pad, iw = pw - 2 * pad;
    int top = m + pad / 2, bottom = v.h - m - pad / 2, gap = roomy ? GAP : 2;
    lo->panel = (HwRect){ ix - pad, m, pw, v.h - 2 * m };
    lo->title = (HwRect){ ix, top, iw, lh };
    int y = top + lh + gap;
    int ih = hw_text_wrap_count(intro(ps), iw / HW_FONT_W) * lh;
    lo->intro = (HwRect){ ix, y, iw, ih };
    y += ih + gap;

    int wide[PAGE_SETUP_ITEMS];
    for (int i = 0; i < PAGE_SETUP_ITEMS; i++)
        wide[i] = (hw_text_cols(label(ps, i)) + (roomy ? 3 : 1)) * HW_FONT_W;
    int cw = ps->screen && ps->data_fixed ? 0 : wide[PAGE_SETUP_CHOOSE];
    lo->item[PAGE_SETUP_FIELD] = (HwRect){ ix, y, iw - (cw ? cw + GAP : 0), bh };
    if (cw) lo->item[PAGE_SETUP_CHOOSE] = (HwRect){ ix + iw - cw, y, cw, bh };
    y += bh + gap;

    /* From the bottom up: buttons, two status lines. */
    int by = bottom - bh, x = ix;
    for (int i = PAGE_SETUP_QUIT; i <= PAGE_SETUP_NEXT; i++) {
        if (i == PAGE_SETUP_BACK && (!ps->screen || ps->only_saves)) continue;
        lo->item[i] = (HwRect){ x, by, wide[i], bh };
        x += wide[i] + GAP;
    }
    lo->status = (HwRect){ ix, by - gap - 2 * lh, iw, 2 * lh };
    int end = lo->status.y - gap;

    if (!ps->screen) {
        lo->list = (HwRect){ ix, y, iw, lh * ((PAGE_SETUP_FILES + 1) / 2) };
        y += lo->list.h + gap;
        lo->note = (HwRect){ ix, y, iw, end > y ? end - y : 0 };
        return;
    }
    char text[NOTE_SIZE];
    data_note(ps, text);
    int nh = hw_text_wrap_count(text, iw / HW_FONT_W) * lh, most = end - y - bh - 3 * gap;
    if (nh > most) nh = most > 0 ? most : 0;            /* a very long path */
    lo->note = (HwRect){ ix, y, iw, nh };
    y += nh + 2 * gap;
    lo->item[PAGE_SETUP_SAVES] = (HwRect){ ix, y, wide[PAGE_SETUP_SAVES], bh };
    if (ps->saves[0])
        lo->item[PAGE_SETUP_NO_SAVES] = (HwRect){
            ix + wide[PAGE_SETUP_SAVES] + GAP, y, wide[PAGE_SETUP_NO_SAVES], bh };
    y += bh + gap;
    lo->text2 = (HwRect){ ix, y, iw, end > y ? end - y : 0 };
}

static unsigned item_flags(const PageSetup *ps, int item)
{
    if (item == PAGE_SETUP_NEXT && !ps->screen && !ps->usable) return HW_DISABLED;
    if (item == PAGE_SETUP_FIELD && ps->screen && ps->data_fixed) return HW_DISABLED;
    return 0;
}

static void add_items(const PageSetup *ps, const Layout *lo, HwItems *it,
                      HwItem *storage)
{
    hw_items_init(it, storage, PAGE_SETUP_ITEMS);
    for (int i = 0; i < PAGE_SETUP_ITEMS; i++)
        if (lo->item[i].w) hw_items_add(it, i, lo->item[i], item_flags(ps, i));
}

int page_setup_item_rect(const PageSetup *ps, HwView v, PageSetupItem item,
                         HwRect *out)
{
    Layout lo;
    layout(ps, v, &lo);
    if ((int)item < 0 || item >= PAGE_SETUP_ITEMS || !lo.item[item].w) return 0;
    *out = lo.item[item];
    return 1;
}

/* ---- drawing ------------------------------------------------------------- */

static void draw_files(PageSetup *ps, HwCtx *c, const Layout *lo)
{
    int lh = (int)lo->font + 2, half = (PAGE_SETUP_FILES + 1) / 2;
    for (int i = 0; i < PAGE_SETUP_FILES; i++) {
        char line[64];
        const char *word = "-";
        int small = lo->font == HW_FONT_8;      /* 19 columns */
        HwColor col = HW_COL_TEXT_MUTED;
        switch (ps->file[i]) {
        case PAGE_SETUP_FOUND: word = T("found", "found"); col = HW_COL_TEXT_OK; break;
        case PAGE_SETUP_MISSING:
            word = small ? T("missing.short", "ABSENT") : T("missing", "MISSING"); col = HW_COL_TEXT_ERROR; break;
        case PAGE_SETUP_DAMAGED:
            word = small ? T("damaged.short", "BROKEN") : T("damaged", "DAMAGED"); col = HW_COL_TEXT_ERROR; break;
        default: break;
        }
        snprintf(line, sizeof line, "%-*s %s", small ? 12 : 13, g_files[i], word);
        hw_text(c, lo->list.x + (i / half) * (lo->list.w / 2),
                lo->list.y + (i % half) * lh, lo->font, line,
                lo->list.w / 2 / HW_FONT_W - !small, hw_color(c, col));
    }
}

static void page_render(void *user, HwCtx *c)
{
    PageSetup *ps = (PageSetup *)user;
    Layout lo;
    char text[NOTE_SIZE];
    layout(ps, c->view, &lo);
    hw_panel(c, lo.panel);
    hw_text(c, lo.title.x, lo.title.y, lo.font,
            ps->only_saves ? T("title_only_data", "Choose a folder for saves") :
            ps->screen ? T("title_data", "Set up Lovelock (2 of 2): saves")
                       : lo.font == HW_FONT_8 ?
                         T("title_game.short", "Set up Lovelock (1 of 2): game folder")
                       : T("title_game", "Set up Lovelock (1 of 2): your SimEarth folder"),
            lo.title.w / HW_FONT_W, hw_color(c, HW_COL_TITLE));
    hw_text_box(c, lo.intro, lo.font, intro(ps), 2, hw_color(c, HW_COL_TEXT));
    hw_field_draw(c, lo.item[PAGE_SETUP_FIELD], &ps->field,
                  item_flags(ps, PAGE_SETUP_FIELD) |
                  (ps->focus == PAGE_SETUP_FIELD ? HW_FOCUSED : 0));
    if (!ps->screen) {
        /* A small view has no room for both. */
        int small = lo.font == HW_FONT_8, known = PAGE_SETUP_FILES - count(ps, 0);
        if (!small || known) draw_files(ps, c, &lo);
        if (small && !known) {
            lo.note.h += lo.note.y - lo.list.y;
            lo.note.y = lo.list.y;
        }
        if (!small || !known)
            hw_text_box(c, lo.note, lo.font, ps->skip_hint, 2,
                        hw_color(c, HW_COL_TEXT_MUTED));
    } else {
        data_note(ps, text);
        hw_text_box(c, lo.note, lo.font, text, 2,
                    hw_color(c, ps->only_saves ? HW_COL_TEXT : HW_COL_TEXT_MUTED));
        hw_text_box(c, lo.text2, lo.font, ps->save_note[0] ? ps->save_note :
                    ps->old_note[0] ? ps->old_note :
                    T("saves_help", "Optional: copy the .pla files of planets you saved "
                      "before into the folder above.  You can also drop one or its "
                      "folder here.  The originals stay where they are."),
                    2, hw_color(c, ps->save_note[0] || ps->old_note[0] ? HW_COL_TEXT : HW_COL_TEXT_MUTED));
    }
    const char *note = ps->focus == PAGE_SETUP_FIELD ? host_text_field_note(&ps->field) : "";
    hw_text_box(c, lo.status, lo.font, *note ? note : ps->status, 2,
                hw_color(c, *note || ps->status_is_error ? HW_COL_TEXT_ERROR
                                                         : HW_COL_TEXT_OK));
    for (int i = PAGE_SETUP_CHOOSE; i < PAGE_SETUP_ITEMS; i++)
        if (lo.item[i].w)
            hw_button(c, lo.item[i], label(ps, i), item_flags(ps, i) |
                      (ps->focus == i ? HW_FOCUSED : 0) |
                      (ps->hover == i ? HW_HOVERED : 0));
}

/* ---- work ---------------------------------------------------------------- */

static void check_game(PageSetup *ps)
{
    char folder[PAGE_SETUP_PATH];
    clean(ps->game, folder);
    memset(ps->file, 0, sizeof ps->file);
    ps->status[0] = '\0';
    ps->usable = 0;
    if (folder[0] && ps->host.check)
        ps->usable = ps->host.check(ps->host.user, folder, ps->file, ps->status,
                                    sizeof ps->status) == 1;
    ps->status_is_error = !ps->usable;
    int missing = count(ps, PAGE_SETUP_MISSING), bad = count(ps, PAGE_SETUP_DAMAGED);
    if (!ps->status[0] && ps->usable)
        snprintf(ps->status, sizeof ps->status, "%s",
                 T("all_found", "All files are there."));
    else if (!ps->status[0] && missing == PAGE_SETUP_FILES)
        snprintf(ps->status, sizeof ps->status, "%s",
                 T("none_found", "SimEarth is not in this folder.  Choose the folder that "
                                 "has SIMEARTH.EXE in it."));
    else if (!ps->status[0] && missing)
        snprintf(ps->status, sizeof ps->status,
                 T("some_missing", "Files are missing: %d.  Copy them from your original "
                                   "game, or choose another folder."), missing);
    if (!ps->usable && ps->focus == PAGE_SETUP_NEXT) ps->focus = PAGE_SETUP_CHOOSE;
    if (folder[0]) {
        say(ps, "[SETUP] check usable=%d missing=%d damaged=%d folder=%s", ps->usable,
            missing, bad, folder);
        for (int i = 0; i < PAGE_SETUP_FILES; i++)
            if (ps->file[i] > PAGE_SETUP_FOUND && missing < PAGE_SETUP_FILES)
                say(ps, "[SETUP] %s %s", g_files[i],
                    ps->file[i] == PAGE_SETUP_MISSING ? "missing" : "damaged");
        say(ps, "[SETUP] status %s", ps->status);
    }
}

static void scan_saves(PageSetup *ps)
{
    char data[PAGE_SETUP_PATH];
    ps->save_note[0] = '\0';
    if (!ps->saves[0] || !ps->host.scan_saves) return;
    clean(ps->data, data);
    int n = ps->host.scan_saves(ps->host.user, ps->saves, data, ps->save_note,
                                sizeof ps->save_note);
    say(ps, "[SETUP] saves=%d %s", n, ps->save_note);
}

/* Look at a folder that was typed. */
static void refresh(PageSetup *ps)
{
    ps->stale = 0;
    if (ps->screen) scan_saves(ps);
    else check_game(ps);
    host_pages_invalidate(ps->pages);
}

static void edited(PageSetup *ps)
{
    ps->stale = STALE_TICKS;
    ps->status[0] = '\0';
    if (ps->screen) ps->data_edited = 1;
    else ps->usable = 0;
}

static void set_field(PageSetup *ps, const char *text)
{
    char *buf = ps->screen ? ps->data : ps->game;
    snprintf(buf, PAGE_SETUP_PATH, "%s", text);
    hw_field_init(&ps->field, buf, PAGE_SETUP_PATH, 0);
}

static void set_folder(PageSetup *ps, PageSetupFolder what, const char *folder)
{
    ps->status[0] = '\0';
    if (what == PAGE_SETUP_PICK_SAVES) {
        snprintf(ps->saves, sizeof ps->saves, "%s", folder);
        ps->focus = PAGE_SETUP_SAVES;
    } else {
        set_field(ps, folder);
        if (what == PAGE_SETUP_PICK_DATA) ps->data_edited = 1;
        ps->focus = what == PAGE_SETUP_PICK_DATA ? PAGE_SETUP_CHOOSE : PAGE_SETUP_NEXT;
    }
    refresh(ps);
}

static void show(PageSetup *ps, int screen)
{
    ps->screen = screen;
    ps->status[0] = '\0';
    ps->hover = -1;
    if (screen) {
        char game[PAGE_SETUP_PATH];
        clean(ps->game, game);
        snprintf(ps->game, sizeof ps->game, "%s", game);
        if (!ps->data_fixed && !ps->data_edited && ps->host.suggest_data)
            ps->host.suggest_data(ps->host.user, ps->game, ps->data, sizeof ps->data);
        ps->focus = PAGE_SETUP_NEXT;
    } else {
        ps->focus = ps->usable ? PAGE_SETUP_NEXT : PAGE_SETUP_CHOOSE;
    }
    hw_field_init(&ps->field, screen ? ps->data : ps->game, PAGE_SETUP_PATH, 0);
    say(ps, "[SETUP] screen=%d data=%s", screen + 1, screen ? ps->data : "-");
    refresh(ps);
}

static void choose(PageSetup *ps, PageSetupFolder what)
{
    char folder[PAGE_SETUP_PATH] = "", from[PAGE_SETUP_PATH];
    clean(what == PAGE_SETUP_PICK_DATA ? ps->data :
          what != PAGE_SETUP_PICK_SAVES ? ps->game :
          ps->saves[0] ? ps->saves : ps->old_folder[0] ? ps->old_folder : ps->game, from);
    if (!ps->host.choose) return;
    ps->status[0] = '\0';
    ps->busy = 1;
    int rc = ps->host.choose(ps->host.user, what, from, folder, sizeof folder,
                             ps->status, sizeof ps->status);
    ps->busy = 0;
    say(ps, "[SETUP] choose what=%d result=%d", (int)what, rc);
    if (rc == 1 && folder[0]) { set_folder(ps, what, folder); return; }
    ps->status_is_error = 1;
    if (ps->status[0]) say(ps, "[SETUP] status %s", ps->status);
}

static int finish(PageSetup *ps)
{
    char data[PAGE_SETUP_PATH];
    clean(ps->data, data);
    ps->status[0] = '\0';
    int ok = ps->host.finish && ps->host.finish(ps->host.user, ps->game, data, ps->saves,
                                                ps->status, sizeof ps->status) == 1;
    say(ps, "[SETUP] finish result=%d", ok);
    if (ok) {
        ps->done = 1;
        return host_pages_close(ps->pages, HOST_PAGE_SETUP);
    }
    ps->status_is_error = 1;
    say(ps, "[SETUP] status %s", ps->status);
    return HOST_UI_EVENT_HANDLED;
}

static int activate(PageSetup *ps, int item)
{
    if (ps->busy || (item_flags(ps, item) & HW_DISABLED)) return HOST_UI_EVENT_HANDLED;
    if (item == PAGE_SETUP_QUIT) return host_pages_close(ps->pages, HOST_PAGE_SETUP);
    ps->focus = item;
    if (ps->stale) {
        refresh(ps);            /* what was typed may not be usable */
        if (item_flags(ps, item) & HW_DISABLED) return HOST_UI_EVENT_HANDLED;
    }
    switch (item) {
    case PAGE_SETUP_CHOOSE:
        choose(ps, ps->screen ? PAGE_SETUP_PICK_DATA : PAGE_SETUP_PICK_GAME);
        break;
    case PAGE_SETUP_SAVES: choose(ps, PAGE_SETUP_PICK_SAVES); break;
    case PAGE_SETUP_NO_SAVES:
        ps->saves[0] = ps->save_note[0] = '\0';
        ps->focus = PAGE_SETUP_SAVES;
        break;
    case PAGE_SETUP_BACK: show(ps, 0); break;
    case PAGE_SETUP_NEXT:
        if (ps->screen) return finish(ps);
        show(ps, 1);
        break;
    default: break;
    }
    return HOST_UI_EVENT_HANDLED;
}

/* ---- input --------------------------------------------------------------- */

static void move_focus(PageSetup *ps, HwView v, int dir)
{
    Layout lo;
    HwItem storage[PAGE_SETUP_ITEMS];
    HwItems it;
    if (ps->stale) refresh(ps);         /* Next may become available */
    layout(ps, v, &lo);
    add_items(ps, &lo, &it, storage);
    ps->focus = hw_items_focus_step(&it, ps->focus, dir);
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView v)
{
    PageSetup *ps = (PageSetup *)user;
    int in_field = ps->focus == PAGE_SETUP_FIELD;
    if (ps->busy) return HOST_UI_EVENT_HANDLED;
    switch (key) {
    case HOST_UI_KEY_F9: return HOST_UI_EVENT_HANDLED;  /* would close the page */
    case HOST_UI_KEY_ESCAPE:
        if (!ps->screen || ps->only_saves)
            return host_pages_close(ps->pages, HOST_PAGE_SETUP);
        show(ps, 0);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_TAB: case HOST_UI_KEY_DOWN:
        move_focus(ps, v, 1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_BACKTAB: case HOST_UI_KEY_UP:
        move_focus(ps, v, -1);
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_ENTER:
        if (!in_field) return activate(ps, ps->focus);
        refresh(ps);
        if (ps->screen || ps->usable) ps->focus = PAGE_SETUP_NEXT;
        return HOST_UI_EVENT_HANDLED;
    case HOST_UI_KEY_SPACE:
        if (in_field) return HOST_UI_EVENT_HANDLED;     /* comes as a character */
        return activate(ps, ps->focus);
    default: break;
    }
    if (in_field) {
        char before[PAGE_SETUP_PATH];
        snprintf(before, sizeof before, "%s", ps->field.buf);
        if (!hw_field_key(&ps->field, key, mods, host_clipboard()))
            return HOST_UI_EVENT_IGNORED;
        if (strcmp(before, ps->field.buf)) edited(ps);
        return HOST_UI_EVENT_HANDLED;
    }
    if (key == HOST_UI_KEY_RIGHT || key == HOST_UI_KEY_LEFT) {
        move_focus(ps, v, key == HOST_UI_KEY_RIGHT ? 1 : -1);
        return HOST_UI_EVENT_HANDLED;
    }
    return HOST_UI_EVENT_IGNORED;
}

static int page_char(void *user, uint32_t cp)
{
    PageSetup *ps = (PageSetup *)user;
    if (ps->busy || ps->focus != PAGE_SETUP_FIELD) return HOST_UI_EVENT_IGNORED;
    if (hw_field_char(&ps->field, cp)) edited(ps);
    return HOST_UI_EVENT_HANDLED;
}

static int page_mouse(void *user, const HwMouse *m, HwView v)
{
    PageSetup *ps = (PageSetup *)user;
    Layout lo;
    HwItem storage[PAGE_SETUP_ITEMS];
    HwItems it;
    if (ps->busy) return HOST_UI_EVENT_HANDLED;
    layout(ps, v, &lo);
    add_items(ps, &lo, &it, storage);
    ps->hover = hw_items_hit(&it, m->x, m->y);
    if (!(item_flags(ps, PAGE_SETUP_FIELD) & HW_DISABLED) &&
        hw_field_mouse(&ps->field, lo.item[PAGE_SETUP_FIELD], m)) {
        ps->focus = PAGE_SETUP_FIELD;
        return HOST_UI_EVENT_HANDLED;
    }
    if (m->type == HW_MOUSE_DOWN && m->button == 0 && ps->hover > PAGE_SETUP_FIELD)
        return activate(ps, ps->hover);
    return HOST_UI_EVENT_HANDLED;
}

void page_setup_tick(void *page)
{
    PageSetup *ps = (PageSetup *)page;
    if (!ps->busy && ps->stale && --ps->stale == 0) refresh(ps);
}

void page_setup_drop(PageSetup *ps, const char *folder)
{
    if (ps->busy || !host_pages_is_open(ps->pages, HOST_PAGE_SETUP)) return;
    say(ps, "[SETUP] drop %s", folder);
    if (strlen(folder) >= PAGE_SETUP_PATH) {
        snprintf(ps->status, sizeof ps->status, "%s",
                 T("too_long", "The folder's path is too long."));
        ps->status_is_error = 1;
        host_pages_invalidate(ps->pages);
        return;
    }
    set_folder(ps, ps->screen ? PAGE_SETUP_PICK_SAVES : PAGE_SETUP_PICK_GAME, folder);
}

static void page_closed(void *user)
{
    PageSetup *ps = (PageSetup *)user;
    say(ps, "[SETUP] page_close done=%d", ps->done);
}

static const HostPageDef g_def = {
    .id = HOST_PAGE_SETUP, .layer = HOST_PAGE_MODAL, .close = page_closed,
    .render = page_render, .key = page_key, .chr = page_char, .mouse = page_mouse,
};

/* ---- setup --------------------------------------------------------------- */

int page_setup_init(PageSetup *ps, const PageSetupHost *host, HostPages *pages,
                    const char *prefs, const char *data, const char *data_fixed)
{
    memset(ps, 0, sizeof *ps);
    ps->host = *host;
    ps->pages = pages;
    ps->data_fixed = data_fixed;
    if (data) snprintf(ps->data, sizeof ps->data, "%s", data);
    snprintf(ps->skip_hint, sizeof ps->skip_hint, "%s%s%s%s",
             T("skip", "To set this up yourself, press Quit and start Lovelock with "
                       "--game-dir FOLDER, or set the variable SIMEARTH_DIR"),
             prefs && *prefs ? T("skip_prefs", ", or add game_dir = FOLDER to ") : "",
             prefs ? prefs : "", ".");
    return host_pages_register(pages, &g_def, ps);
}

void page_setup_only_saves(PageSetup *ps, const char *game, const char *why,
                           const char *old_note, const char *old_folder)
{
    ps->only_saves = 1;
    snprintf(ps->game, sizeof ps->game, "%s", game);
    snprintf(ps->why, sizeof ps->why, "%s", why);
    snprintf(ps->old_note, sizeof ps->old_note, "%s", old_note);
    snprintf(ps->old_folder, sizeof ps->old_folder, "%s", old_folder);
}

void page_setup_open(PageSetup *ps)
{
    say(ps, "[SETUP] page_open");
    if (ps->only_saves) say(ps, "[SETUP] only saves: %s %s", ps->why, ps->old_note);
    host_pages_open(ps->pages, HOST_PAGE_SETUP);
    show(ps, ps->only_saves);
}
