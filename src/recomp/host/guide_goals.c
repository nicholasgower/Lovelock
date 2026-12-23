/* guide_goals.c - see guide_goals.h. */
#include "guide_goals.h"
#include "guest_history.h"
#include "guide_seen.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

static const struct {
    const char *id;             /* saved, so permanent */
    const char *key, *title;
    const char *hint_key, *hint;
} g_goal[GUIDE_GOALS] = {
    { "goal.random.life", "goals.life", "Fill the planet with life",
      "goals.life.hint",
      "Just let time run: first the oceans form, then life forms and spreads.  A "
      "faster speed in the Speed menu helps." },
    { "goal.random.evolution", "goals.evolution", "Reach the Evolution time scale",
      "goals.evolution.hint",
      "Simple life must develop first.  Keep time running, and look at Life-Forms "
      "in the Graphs menu to see what lives there." },
    { "goal.random.civilization", "goals.civilization", "Grow a civilization",
      "goals.civilization.hint",
      "When a kind of life becomes intelligent, it builds cities.  The first ones "
      "may die out, and another kind can try again." },
};

static struct {
    void (*show)(int on);
    int shown, hint;
    int have;                   /* last is from the planet that runs now */
    GoalSample last;
    char text[512], drawn[512]; /* body of the panel, and as last shown */
} g;

void guide_goals_read(const uint8_t *mem, size_t mem_size, GoalSample *out)
{
    GuestHistory h;
    memset(out, 0, sizeof *out);
    if (!guest_state_read(mem, mem_size, &out->state)) return;
    guest_history_read(mem, mem_size, &h);
    if (h.has_now[GUEST_HISTORY_BIOMASS]) out->biomass = h.now[GUEST_HISTORY_BIOMASS];
    if (h.has_now[GUEST_HISTORY_POPULATION])
        out->population = h.now[GUEST_HISTORY_POPULATION];
}

const char *guide_goals_id(GuideGoal goal) { return g_goal[goal].id; }
int guide_goals_done(GuideGoal goal) { return guide_seen_has(g_goal[goal].id); }
int guide_goals_shown(void) { return g.shown; }

static int next_goal(void)
{
    int i = 0;
    while (i < GUIDE_GOALS && guide_goals_done((GuideGoal)i)) i++;
    return i;
}

static void clear_goals(void)
{
    for (int i = 0; i < GUIDE_GOALS; i++) guide_seen_set(g_goal[i].id, 0);
}

static int here(void)
{
    return g.have && g.last.state.scenario_id == GUIDE_GOAL_SCENARIO;
}

static int reached(int goal, const GoalSample *s)
{
    unsigned t = s->state.timescale;
    int civilized = t == GUEST_TIMESCALE_CIVILIZED || t == GUEST_TIMESCALE_TECHNOLOGY;
    switch (goal) {
    case GUIDE_GOAL_LIFE: return s->biomass >= GUIDE_GOAL_BIOMASS;
    case GUIDE_GOAL_EVOLUTION: return t == GUEST_TIMESCALE_EVOLUTION || civilized;
    default: return civilized && s->population >= GUIDE_GOAL_POPULATION;
    }
}

/* What the panel says below the goals. */
static void body(char *out, size_t n)
{
    int now = next_goal();
    char at[160];
    if (now == GUIDE_GOALS) {
        snprintf(out, n, "%s", host_text("goals.all_done",
            "You did it: your planet has a living civilization.  See how far it goes."));
        return;
    }
    if (!here()) {
        snprintf(out, n, "%s", host_text("goals.no_planet",
            "Open File > New Planet and choose Random World."));
        return;
    }
    if (now == GUIDE_GOAL_LIFE)
        snprintf(at, sizeof at, "%s %d / %d", host_text("goals.biomass", "BioMass:"),
                 (int)g.last.biomass, GUIDE_GOAL_BIOMASS);
    else if (now == GUIDE_GOAL_EVOLUTION)
        snprintf(at, sizeof at, "%s", host_text("goals.evolution.now",
                                                "Now: Geologic time scale"));
    else
        snprintf(at, sizeof at, "%s %d / %d", host_text("goals.population", "Population:"),
                 (int)g.last.population, GUIDE_GOAL_POPULATION);
    if (g.hint)
        snprintf(out, n, "%s\n%s", at, host_text(g_goal[now].hint_key, g_goal[now].hint));
    else
        snprintf(out, n, "%s", at);
}

unsigned guide_goals_watch(const GoalSample *now)
{
    unsigned did = 0;
    int had = here();
    if (!g.shown) return 0;
    if (!now->state.planet_loaded) {
        g.have = 0;
    } else {
        int same = g.have && guest_state_same_planet(&g.last.state, &now->state);
        g.last = *now;
        g.have = 1;
        if (here()) {
            /* A planet without life is a new start, unless all is done already. */
            if (!same && next_goal() < GUIDE_GOALS && now->biomass == 0 &&
                !reached(GUIDE_GOAL_EVOLUTION, now)) clear_goals();
            /* In order, so that a later one is not ticked before its turn. */
            for (int i = next_goal(); i < GUIDE_GOALS && reached(i, now); i = next_goal()) {
                guide_seen_set(g_goal[i].id, 1);
                if (!guide_goals_done((GuideGoal)i)) break;     /* the list is full */
                did |= 1u << i;
                g.hint = 0;
            }
        }
    }
    body(g.text, sizeof g.text);
    if (did || had != here() || strcmp(g.text, g.drawn)) guide_panel_refresh();
    return did;
}

void guide_goals_show(int on)
{
    if (on && !g.shown) g.have = g.hint = 0;
    g.shown = on != 0;
    guide_panel_refresh();
}

/* ---- the panel ---------------------------------------------------------- */

static int panel_content(void *user, GuideContent *out)
{
    (void)user;
    int now = next_goal();
    /* Other planets have no goals: stay out of the way there. */
    if (!g.shown || (g.have && !here() && now < GUIDE_GOALS)) return 0;
    out->title = host_text("goals.title", "Goals: Random World");
    out->lines = GUIDE_GOALS;
    for (int i = 0; i < GUIDE_GOALS; i++) {
        out->line[i].text = host_text(g_goal[i].key, g_goal[i].title);
        out->line[i].mark = guide_goals_done((GuideGoal)i) ? GUIDE_MARK_DONE :
                            i == now ? GUIDE_MARK_NOW : GUIDE_MARK_OPEN;
    }
    body(g.drawn, sizeof g.drawn);
    out->body = g.drawn;
    out->button[0] = now < GUIDE_GOALS ? host_text("goals.hide", "Hide") :
                                         host_text("goals.close", "Close");
    if (here() && now < GUIDE_GOALS)
        out->button[1] = g.hint ? host_text("goals.no_hint", "Hide hint") :
                                  host_text("goals.hint", "Hint");
    return 1;
}

static void panel_press(void *user, int button)
{
    (void)user;
    if (button == 1) g.hint = !g.hint;
    else if (g.show) g.show(0);
}

/* ---- the Guide page ----------------------------------------------------- */

enum { ROW_SHOW = GUIDE_GOALS, ROW_RESTART, ROWS };

static int page_count(void *user) { (void)user; return ROWS; }

static void page_row(void *user, int i, GuideRow *out)
{
    (void)user;
    if (i < GUIDE_GOALS) {
        out->label = host_text(g_goal[i].key, g_goal[i].title);
        out->help = host_text(g_goal[i].hint_key, g_goal[i].hint);
        out->mark = guide_goals_done((GuideGoal)i) ? GUIDE_MARK_DONE : GUIDE_MARK_OPEN;
        return;
    }
    out->action = 1;
    if (i == ROW_SHOW) {
        out->label = g.shown ? host_text("goals.page.hide", "Stop following the goals") :
                               host_text("goals.page.show", "Follow the goals");
        out->help = host_text("goals.page.show.help",
            "Start a Random World and try to reach three goals.  A small panel shows "
            "how far you are.  It changes nothing in the game.");
    } else {
        out->label = host_text("goals.page.restart", "Start the goals again");
        out->help = host_text("goals.page.restart.help",
            "Clear every tick.  Goals that your planet has already reached are ticked "
            "again at once, so start a new Random World as well.");
    }
}

static void page_activate(void *user, int i)
{
    (void)user;
    if (i == ROW_SHOW) {
        if (g.show) g.show(!g.shown);
    } else if (i == ROW_RESTART) {
        clear_goals();
        g.have = g.hint = 0;
        if (g.show && !g.shown) g.show(1);
        guide_panel_refresh();
    }
}

static const char *page_title(void *user)
{
    (void)user;
    return host_text("goals.title", "Goals: Random World");
}

int guide_goals_init(void (*show)(int on))
{
    static const GuideSource source = { panel_content, panel_press, NULL };
    static const GuideSection section = { page_title, page_count, page_row,
                                          page_activate, NULL };
    memset(&g, 0, sizeof g);
    g.show = show;
    return guide_panel_add(&source) == 0 && guide_page_add(&section) == 0 ? 0 : -1;
}
