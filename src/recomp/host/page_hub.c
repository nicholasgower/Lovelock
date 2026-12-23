/* page_hub.c - see page_hub.h. */
#include "page_hub.h"

#include "assist.h"
#include "guest_command.h"
#include "guest_speed.h"
#include "host_actions.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

/* How long a command waits for the game before the hub says that it cannot. */
#define WAIT_MS 1500ul
#define POLL_MS 200ul

typedef enum HubKind {
    HUB_BACK = 0,
    HUB_PAUSE,
    HUB_COMMAND,                /* a File menu command: arg */
    HUB_LOAD,
    HUB_PAGE,                   /* opens page */
    HUB_RESTART,
    HUB_QUIT
} HubKind;

typedef struct HubEntry {
    const char *id;             /* text keys "hub.<id>" and "hub.<id>.help" */
    const char *label, *help;
    const char *action;         /* host action whose shortcut is shown, or NULL */
    HubKind kind;
    const char *page;
    unsigned command;
    int needs_planet;
} HubEntry;

/* To link another page, add one HUB_PAGE line where it belongs. */
static const HubEntry g_entries[] = {
    { "back", "Back to the game", "Close this menu.", "overlay", HUB_BACK, 0, 0, 0 },
    { "pause", "Pause the planet", "Stop time, or let it run again.  Menus and tools "
      "still work while the planet is paused.", "pause", HUB_PAUSE, 0, 0, 1 },
    { "save", "Save planet...", "Save with the game's own Save Planet.", NULL,
      HUB_COMMAND, 0, GUEST_CMD_SAVE_PLANET, 1 },
    { "save_as", "Save planet as...", "Save under another name, with the game's own "
      "Save As.", NULL, HUB_COMMAND, 0, GUEST_CMD_SAVE_AS, 1 },
    { "load", "Load planet...", "Choose a saved planet.", NULL, HUB_LOAD, 0, 0, 0 },
    { "saves", "Saved planets", "See what is in your saves, quick saves and backups.  "
      "Load, copy, rename or remove them.", NULL, HUB_PAGE, "saves", 0, 0 },
    { "recents", "Recent planets", "Load a planet that you saved or loaded before.",
      NULL, HUB_PAGE, "recents", 0, 0 },
    { "bundle", "Import and export", "Put planets into one file for another computer or "
      "to share them, or copy planets from such a file.", NULL, HUB_PAGE, "bundle", 0, 0 },
    { "settings", "Settings", "Picture, sound, keys, saves and extras.", "settings",
      HUB_PAGE, "settings", 0, 0 },
    { "reference", "Reference", "Look up how Lovelock and SimEarth work.",
      "reference", HUB_PAGE, "reference", 0, 0 },
    { "guide", "Guide", "Things to try, goals for a planet, and what each window is for.",
      NULL, HUB_PAGE, "guide", 0, 0 },
    { "mapview", "Map viewer", "Look at the planet's map layers in full window detail "
      "and save them as PNG.", NULL, HUB_PAGE, "mapview", 0, 0 },
    { "dashboard", "Planet dashboard", "Chart the planet's recorded history and save "
      "it as CSV or PNG.", NULL, HUB_PAGE, "dashboard", 0, 0 },
    { "events", "Event log", "Read what has happened on the planet, with dates.",
      NULL, HUB_PAGE, "events", 0, 0 },
    { "packs", "Extension packs", "Topics, shortcuts and picture settings made by other "
      "players.", NULL, HUB_PAGE, "packs", 0, 0 },
    { "assist", "Assists", "Make this planet easier: fewer disasters, or energy that "
      "comes back.  Off unless you turn them on here, and never saved.", NULL,
      HUB_PAGE, "assist", 0, 1 },
    { "restart", "Restart game...", "Close the game and start it again.  Asks first "
      "if you would lose progress.", NULL, HUB_RESTART, 0, 0, 0 },
    { "quit", "Quit...", "Leave SimEarth.  Asks first if you would lose progress.",
      NULL, HUB_QUIT, 0, GUEST_CMD_QUIT, 0 },
};
#define ENTRIES ((int)(sizeof g_entries / sizeof g_entries[0]))

static struct {
    HostPages *pages;
    HostHubHost host;
    HwList list;
    int row, hover;
    GuestState state;
    unsigned long now_ms, next_ms;
    GuestCmdTicket ticket;      /* the entry being carried out */
    char message[256];
    int is_error;
} g;

/* ---- entries ------------------------------------------------------------ */

static const HubEntry *entry_at(int row)
{
    for (int i = 0; i < ENTRIES; i++) {
        if (g_entries[i].kind == HUB_PAGE &&
            !host_pages_has(g.pages, g_entries[i].page)) continue;
        if (row-- == 0) return &g_entries[i];
    }
    return NULL;
}

int host_hub_count(void)
{
    int n = 0;
    while (entry_at(n)) n++;
    return n;
}

const char *host_hub_id(int row)
{
    const HubEntry *e = row >= 0 ? entry_at(row) : NULL;
    return e ? e->id : NULL;
}

int host_hub_selected(void) { return g.row; }
const char *host_hub_message(void) { return g.message; }

static const char *entry_text(const HubEntry *e, int help)
{
    char key[48];
    if (e->kind == HUB_PAUSE && !help && guest_speed_pause_held(GUEST_PAUSE_USER))
        return host_text("hub.unpause", "Unpause the planet");
    if (!help && !strcmp(e->id, "assist") && assist_active()) {
        static char on[160];
        char what[128];
        snprintf(on, sizeof on, host_text("hub.assist.on", "Assists on: %s"),
                 assist_summary(what, sizeof what));
        return on;
    }
    snprintf(key, sizeof key, "hub.%s%s", e->id, help ? ".help" : "");
    return host_text(key, help ? e->help : e->label);
}

static const char *shortcut(const HubEntry *e, char *buf, size_t bufsz)
{
    int i = e->action ? host_action_find(e->action) : -1;
    buf[0] = '\0';
    for (int s = 0; i >= 0 && s < HOST_ACTION_SLOTS && !buf[0]; s++) {
        HostBinding b = host_action_binding(i, s);
        if (b.kind != HOST_BIND_NONE) host_binding_label(b, buf, bufsz);
    }
    return buf;
}

int host_hub_shows_action(const char *action)
{
    for (int i = 0; i < ENTRIES; i++)
        if (g_entries[i].action && !strcmp(g_entries[i].action, action)) return 1;
    return 0;
}

static int unavailable(const HubEntry *e)
{
    return e->needs_planet && !g.state.planet_loaded;
}

static void say(int is_error, const char *text)
{
    snprintf(g.message, sizeof g.message, "%s", text);
    g.is_error = is_error;
    if (is_error && g.host.log) {
        char line[sizeof g.message + 32];
        snprintf(line, sizeof line, "[UI] menu_message %s", g.message);
        g.host.log(g.host.user, line);
    }
    host_pages_invalidate(g.pages);
}

static const char *no_planet(void)
{
    return host_text("hub.no_planet", "No planet is loaded.");
}

/* ---- what they do ------------------------------------------------------- */

/* At the game's safe point.  Closing first gives the game's dialogs the input.
 * The command is queued before a pause held for this menu ends, and resuming
 * waits its turn, so time stands still until the dialog is done. */
static int run_entry(void *user, struct CPU *cpu)
{
    const HubEntry *e = (const HubEntry *)user;
    const char *why = NULL;
    int ok = 1;
    g.ticket = 0;
    if (e->kind == HUB_COMMAND || e->kind == HUB_QUIT)
        ok = guest_command_submit(e->command, GUEST_CMD_FIRST |
                                  (e->needs_planet ? GUEST_CMD_NEEDS_PLANET : 0),
                                  0) != 0;
    if (!ok) {
        say(1, host_text("hub.busy", "The game is busy.  Try again."));
        return 1;
    }
    host_pages_close_all(g.pages);
    if (e->kind == HUB_LOAD && g.host.load) why = g.host.load(g.host.user, cpu);
    if (why) {
        host_pages_open(g.pages, HOST_PAGE_HUB);
        say(1, why);
    }
    return why != NULL;
}

static int activate(int row)
{
    const HubEntry *e = entry_at(row);
    if (!e || g.ticket) return HOST_UI_EVENT_HANDLED;
    say(0, "");
    if (unavailable(e)) {
        say(1, no_planet());
        return HOST_UI_EVENT_HANDLED;
    }
    switch (e->kind) {
        case HUB_BACK:
            return host_pages_close_all(g.pages);
        case HUB_PAUSE:
            guest_speed_toggle_pause(g.now_ms);
            break;
        case HUB_PAGE:
            return host_pages_open(g.pages, e->page);
        case HUB_RESTART:
            if (g.host.restart) g.host.restart(g.host.user);
            break;
        case HUB_QUIT:
            if (g.host.quit && g.host.quit(g.host.user)) break;
            /* fall through */
        case HUB_COMMAND:
        case HUB_LOAD:
            g.ticket = guest_command_submit_call(run_entry, (void *)e,
                e->needs_planet ? GUEST_CMD_NEEDS_PLANET : 0, WAIT_MS);
            say(!g.ticket, g.ticket ?
                host_text("hub.waiting", "Waiting for the game...") :
                host_text("hub.busy", "The game is busy.  Try again."));
            break;
    }
    return HOST_UI_EVENT_HANDLED;
}

void host_hub_notice(const char *text, int is_error)
{
    if (g.pages && host_pages_is_open(g.pages, HOST_PAGE_HUB)) say(is_error, text);
}

void host_hub_poll(unsigned long now_ms)
{
    GuestState now;
    GuestCmdReason why;
    g.now_ms = now_ms;
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_HUB)) return;
    if (g.ticket && guest_command_state(g.ticket, &why) == GUEST_CMD_REJECTED) {
        g.ticket = 0;
        say(1, why == GUEST_CMD_NO_PLANET || why == GUEST_CMD_OTHER_PLANET ?
            no_planet() :
            host_text("hub.blocked", "The game is showing a message, menu or window.  "
                      "Close this menu, finish there, then try again."));
    }
    if ((long)(now_ms - g.next_ms) < 0) return;
    g.next_ms = now_ms + POLL_MS;
    memset(&now, 0, sizeof now);
    if (g.host.state) g.host.state(g.host.user, &now);
    if (guest_state_equal(&now, &g.state)) return;
    g.state = now;
    host_pages_invalidate(g.pages);
}

/* ---- layout ------------------------------------------------------------- */

typedef struct Layout {
    HwRect panel, title, status, help, hint;    /* help.h == 0: no room */
    HwFont font;
    int line;
} Layout;

static void layout(HwView v, HwList *list, Layout *lo)
{
    int compact = v.w < 380 || v.h < 240;
    int margin = compact ? 4 : 10, rows = host_hub_count();
    memset(lo, 0, sizeof *lo);
    lo->font = compact ? HW_FONT_8 : HW_FONT_14;
    lo->line = compact ? 9 : 16;
    int w = v.w - 2 * margin, max_h = v.h - 2 * margin;
    if (w > 460) w = 460;
    int rest = 5 + 3 * lo->line + 4 + 4 + lo->line + 4;     /* title, status, hint */
    int help_h = 3 * lo->line + 4;
    if (rest + help_h + 4 * 10 > max_h) help_h = 0;
    int row_h = (max_h - rest - help_h) / rows;
    if (row_h > 20) row_h = 20;
    if (row_h < 10) row_h = 10;                 /* the list scrolls instead */
    int rows_h = rows * row_h;
    if (rows_h > max_h - rest - help_h) rows_h = max_h - rest - help_h;
    if (rows_h < row_h) rows_h = row_h;
    int h = rest + help_h + rows_h;

    HwRect p = { (v.w - w) / 2, (v.h - h) / 2, w, h };
    HwRect r = { p.x + 8, p.y + 5, w - 16, lo->line };
    lo->panel = p;
    lo->title = r;
    r.y += lo->line;
    r.h = 2 * lo->line;
    lo->status = r;
    r.y += r.h + 4;
    r.h = rows_h;
    hw_list_layout(list, r, rows, row_h);
    r.y += rows_h + 4;
    r.h = help_h ? help_h - 4 : 0;
    lo->help = r;
    r.y += help_h;
    r.h = lo->line;
    lo->hint = r;
}

int host_hub_row(int row, HwRect *out)
{
    Layout lo;
    HwRect r;
    if (!g.pages || !host_pages_is_open(g.pages, HOST_PAGE_HUB)) return 0;
    HwView v = host_pages_view(g.pages);
    HwList l = g.list;
    layout(v, &l, &lo);
    if (row < 0 || row >= l.count || !hw_list_row(&l, row, &r)) return 0;
    r = hw_rect_intersect(r, l.rect);
    HwRect c = { r.x * v.scale, r.y * v.scale, r.w * v.scale, r.h * v.scale };
    *out = c;
    return r.w > 0 && r.h > 0;
}

/* ---- page callbacks ----------------------------------------------------- */

static void page_open(void *user)
{
    (void)user;
    if (g.host.log) g.host.log(g.host.user, "[UI] menu_open");
    g.row = 0;
    g.hover = -1;
    g.list.scroll.offset = 0;
    g.list.scroll.dragging = 0;
    g.message[0] = '\0';
    memset(&g.state, 0, sizeof g.state);
    if (g.host.state) g.host.state(g.host.user, &g.state);
    g.next_ms = g.now_ms + POLL_MS;
}

/* Leaving takes back what the game has not started. */
static void page_close(void *user)
{
    (void)user;
    if (g.ticket) guest_command_cancel(g.ticket);
    g.ticket = 0;
    if (g.host.log) g.host.log(g.host.user, "[UI] menu_close");
}

static int page_key(void *user, HostUiKey key, unsigned mods, HwView view)
{
    Layout lo;
    (void)user; (void)mods;
    layout(view, &g.list, &lo);
    if (key == HOST_UI_KEY_TAB) key = HOST_UI_KEY_DOWN;
    if (key == HOST_UI_KEY_BACKTAB) key = HOST_UI_KEY_UP;
    if (hw_list_key(&g.list, &g.row, key)) return HOST_UI_EVENT_HANDLED;
    if (key == HOST_UI_KEY_ENTER || key == HOST_UI_KEY_SPACE) return activate(g.row);
    return HOST_UI_EVENT_IGNORED;       /* Esc and F9 close */
}

static int page_mouse(void *user, const HwMouse *m, HwView view)
{
    Layout lo;
    (void)user;
    layout(view, &g.list, &lo);
    int scrolled = hw_list_mouse(&g.list, m);
    g.hover = hw_list_hit(&g.list, m->x, m->y);
    if (scrolled || m->type != HW_MOUSE_DOWN || m->button != 0 || g.hover < 0)
        return HOST_UI_EVENT_HANDLED;
    g.row = g.hover;
    return activate(g.row);
}

static const char *time_text(void)
{
    int menu = guest_speed_pause_held(GUEST_PAUSE_OVERLAY);
    if (!g.state.planet_loaded) return "";
    if (g.state.paused && menu && !guest_speed_pause_held(GUEST_PAUSE_USER))
        return host_text("hub.time.menu", "Paused while this menu is open.");
    if (g.state.paused) return host_text("hub.time.paused", "The planet is paused.");
    return menu ? host_text("hub.time.pausing", "Pausing...") :
                  host_text("hub.time.running", "Time keeps running.");
}

static void page_render(void *user, HwCtx *c)
{
    Layout lo;
    char s[256], key[64];
    (void)user;
    layout(c->view, &g.list, &lo);
    if (g.row >= g.list.count) g.row = g.list.count - 1;
    hw_panel(c, lo.panel);
    int cols = lo.title.w / HW_FONT_W;
    hw_text(c, lo.title.x, lo.title.y, lo.font, host_text("hub.title", "Lovelock menu"),
            cols, hw_color(c, HW_COL_TITLE));
    if (!guest_state_format_planet(&g.state, s, sizeof s))
        snprintf(s, sizeof s, "%s", no_planet());
    hw_text(c, lo.status.x, lo.status.y, lo.font, s, cols, hw_color(c, HW_COL_TEXT));
    hw_text(c, lo.status.x, lo.status.y + lo.line, lo.font, time_text(), cols,
            hw_color(c, HW_COL_TEXT_VALUE));

    hw_clip_push(c, g.list.rect);
    for (int i = 0; i < g.list.count; i++) {
        const HubEntry *e = entry_at(i);
        HwRect r;
        if (!hw_list_row(&g.list, i, &r)) continue;
        int sel = i == g.row, off = unavailable(e);
        HwFont f = hw_font_for_height(r.h);
        int y = r.y + (r.h - (int)f) / 2, n = (r.w - 8) / HW_FONT_W;
        hw_list_draw_row(c, r, (sel ? HW_SELECTED : 0) | (off ? HW_DISABLED : 0) |
                               (i == g.hover ? HW_HOVERED : 0));
        shortcut(e, key, sizeof key);
        int k = hw_text_cols(key);
        hw_text(c, r.x + 4, y, f, entry_text(e, 0), k ? n - k - 1 : n,
                hw_color(c, off ? (sel ? HW_COL_TEXT_SELECTED_DISABLED :
                                         HW_COL_TEXT_DISABLED) :
                            sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT));
        hw_text(c, r.x + 4 + (n - k) * HW_FONT_W, y, f, key, k,
                hw_color(c, sel ? HW_COL_TEXT_SELECTED : HW_COL_TEXT_MUTED));
    }
    hw_clip_pop(c);
    hw_list_draw_scrollbar(c, &g.list);

    /* A message matters more than the description or, without room for that,
     * the hint. */
    const HubEntry *e = entry_at(g.hover >= 0 ? g.hover : g.row);
    HwColor mc = g.is_error ? HW_COL_TEXT_ERROR : HW_COL_TEXT_OK;
    if (lo.help.h) {
        hw_clip_push(c, lo.help);
        hw_text_box(c, lo.help, lo.font, g.message[0] ? g.message : entry_text(e, 1),
                    lo.line - (int)lo.font, hw_color(c, g.message[0] ? mc : HW_COL_TEXT));
        hw_clip_pop(c);
    }
    int in_hint = g.message[0] && !lo.help.h;
    hw_text(c, lo.hint.x, lo.hint.y, lo.font, in_hint ? g.message :
            host_text("hub.hint", "Enter: choose   Esc: back to the game"), cols,
            hw_color(c, in_hint ? mc : HW_COL_TEXT_MUTED));
}

static const HostPageDef g_page = {
    .id = HOST_PAGE_HUB, .layer = HOST_PAGE_MODAL, .open = page_open,
    .close = page_close, .render = page_render, .key = page_key, .mouse = page_mouse,
};

int host_hub_register(HostPages *pages, const HostHubHost *host)
{
    memset(&g, 0, sizeof g);
    if (!pages || host_pages_register(pages, &g_page, NULL) != 0) return -1;
    g.pages = pages;
    if (host) g.host = *host;
    return 0;
}
