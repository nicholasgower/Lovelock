/* guide_checklist.c - see guide_checklist.h. */
#include "guide_checklist.h"
#include "guest_windows.h"
#include "guide_seen.h"
#include "host_text.h"
#include "recomp_symbols.h"

#include <string.h>

#define BIT(w) ((uint64_t)1 << (w))
#define GRAPHS (BIT(GUEST_WIN_AIR_SAMPLE) | BIT(GUEST_WIN_BIOMES) | \
                BIT(GUEST_WIN_LIFE) | BIT(GUEST_WIN_TECHNOLOGY) | \
                BIT(GUEST_WIN_HISTORY) | BIT(GUEST_WIN_REPORT))

static const struct {
    const char *id;             /* saved, so permanent */
    const char *key, *title;
    const char *help_key, *help;
} g_step[GUIDE_STEPS] = {
    { "step.planet", "checklist.planet", "Start a planet",
      "checklist.planet.help",
      "Open File > New Planet and choose one, or load a planet you saved." },
    { "step.speed", "checklist.speed", "Change the speed of time",
      "checklist.speed.help",
      "Choose another speed in the Speed menu, or pause the planet there." },
    { "step.graph", "checklist.graph", "Open a graph or report",
      "checklist.graph.help",
      "Choose one in the Graphs menu, or History or Report in the Windows menu." },
    { "step.land", "checklist.land", "Change the land",
      "checklist.land.help",
      "Open Windows > Edit, choose a tool on the left and use it on the map.  Most "
      "tools cost energy." },
    { "step.save", "checklist.save", "Save your planet",
      "checklist.save.help",
      "Choose File > Save Planet and give the file a name." },
};

static struct {
    void (*show)(int on);
    int shown;
    int have;                   /* last is from the planet that runs now */
    GuideSample last;
    int speed;                  /* that planet's speed when not paused, or -1 */
} g;

void guide_sample_read(const uint8_t *mem, size_t mem_size, GuideSample *out)
{
    memset(out, 0, sizeof *out);
    if (!guest_state_read(mem, mem_size, &out->state)) return;
    out->windows = guest_windows_open(mem, mem_size);
    out->edited = mem[SIMEARTH_SYM_WORLD_DIRTY_FLAG_LINEAR] != 0;
}

const char *guide_checklist_id(GuideStep step) { return g_step[step].id; }
int guide_checklist_done(GuideStep step) { return guide_seen_has(g_step[step].id); }
int guide_checklist_shown(void) { return g.shown; }

static int next_step(void)
{
    int i = 0;
    while (i < GUIDE_STEPS && guide_checklist_done((GuideStep)i)) i++;
    return i;
}

unsigned guide_checklist_watch(const GuideSample *now)
{
    unsigned did = 0, fresh = 0;
    if (!now->state.planet_loaded) {
        g.have = 0;
        return 0;
    }
    did |= 1u << GUIDE_STEP_PLANET;
    /* Another planet brings its own speed, windows and flags: start from them. */
    if (g.have && guest_state_same_planet(&g.last.state, &now->state)) {
        /* Lovelock pauses too, for example while a page is open.  That is not the
         * player's doing, and the old speed comes back after it. */
        if (now->state.paused ? now->user_pause && !g.last.user_pause :
            g.speed >= 0 && now->state.speed_mode != g.speed)
            did |= 1u << GUIDE_STEP_SPEED;
        if (now->windows & ~g.last.windows & GRAPHS) did |= 1u << GUIDE_STEP_GRAPH;
        if (now->edited && !g.last.edited) did |= 1u << GUIDE_STEP_LAND;
        if (now->saves != g.last.saves) did |= 1u << GUIDE_STEP_SAVE;
    } else {
        g.speed = -1;
    }
    if (!now->state.paused) g.speed = now->state.speed_mode;
    g.last = *now;
    g.have = 1;
    for (int i = 0; i < GUIDE_STEPS; i++)
        if ((did >> i & 1) && !guide_checklist_done((GuideStep)i)) {
            guide_seen_set(g_step[i].id, 1);
            fresh |= 1u << i;
        }
    if (fresh) guide_panel_refresh();
    return fresh;
}

void guide_checklist_show(int on)
{
    if (on && !g.shown) g.have = 0;     /* nobody was watching until now */
    g.shown = on != 0;
    guide_panel_refresh();
}

/* ---- the panel ---------------------------------------------------------- */

static int panel_content(void *user, GuideContent *out)
{
    (void)user;
    if (!g.shown) return 0;
    int now = next_step();
    out->title = host_text("checklist.title", "Your first planet");
    out->lines = GUIDE_STEPS;
    for (int i = 0; i < GUIDE_STEPS; i++) {
        out->line[i].text = host_text(g_step[i].key, g_step[i].title);
        out->line[i].mark = guide_checklist_done((GuideStep)i) ? GUIDE_MARK_DONE :
                            i == now ? GUIDE_MARK_NOW : GUIDE_MARK_OPEN;
    }
    out->body = now < GUIDE_STEPS ? host_text(g_step[now].help_key, g_step[now].help) :
        host_text("checklist.all_done", "All done.  Now make the planet your own.");
    out->button[0] = now < GUIDE_STEPS ? host_text("checklist.hide", "Hide") :
                                         host_text("checklist.close", "Close");
    return 1;
}

static void panel_press(void *user, int button)
{
    (void)user;
    (void)button;
    if (g.show) g.show(0);
}

/* ---- the Guide page ----------------------------------------------------- */

enum { ROW_SHOW = GUIDE_STEPS, ROW_RESTART, ROWS };

static int page_count(void *user) { (void)user; return ROWS; }

static void page_row(void *user, int i, GuideRow *out)
{
    (void)user;
    if (i < GUIDE_STEPS) {
        out->label = host_text(g_step[i].key, g_step[i].title);
        out->help = host_text(g_step[i].help_key, g_step[i].help);
        out->mark = guide_checklist_done((GuideStep)i) ? GUIDE_MARK_DONE : GUIDE_MARK_OPEN;
    } else if (i == ROW_SHOW) {
        out->action = 1;
        out->label = g.shown ?
            host_text("checklist.page.hide", "Hide the checklist") :
            host_text("checklist.page.show", "Show the checklist over the game");
        out->help = host_text("checklist.page.show.help",
            "A small panel ticks off each step as you do it.  It never stops the "
            "game, and it steps aside for menus and dialogs.");
    } else {
        out->action = 1;
        out->label = host_text("checklist.page.restart", "Start the checklist again");
        out->help = host_text("checklist.page.restart.help",
            "Clear every tick.  Your planet does not change.");
    }
}

static void page_activate(void *user, int i)
{
    (void)user;
    if (i == ROW_SHOW) {
        if (g.show) g.show(!g.shown);
    } else if (i == ROW_RESTART) {
        for (int k = 0; k < GUIDE_STEPS; k++) guide_seen_set(g_step[k].id, 0);
        g.have = 0;
        if (g.show && !g.shown) g.show(1);
        guide_panel_refresh();
    }
}

static const char *page_title(void *user)
{
    (void)user;
    return host_text("checklist.title", "Your first planet");
}

int guide_checklist_init(void (*show)(int on))
{
    static const GuideSource source = { panel_content, panel_press, NULL };
    static const GuideSection section = { page_title, page_count, page_row,
                                          page_activate, NULL };
    memset(&g, 0, sizeof g);
    g.speed = -1;
    g.show = show;
    return guide_panel_add(&source) == 0 && guide_page_add(&section) == 0 ? 0 : -1;
}
