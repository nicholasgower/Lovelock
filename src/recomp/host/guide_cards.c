/* guide_cards.c - see guide_cards.h.
 *
 * The texts are original.  A statement about the game needs evidence in docs/;
 * the comment on each card names it. */
#include "guide_cards.h"
#include "guest_windows.h"
#include "guide_seen.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

static const struct {
    const char *id;             /* saved, so permanent */
    int window[3];              /* the same card for all; ends with -1 */
    const char *key, *title;
    const char *body_key, *body;
} g_card[] = {
    /* PLAYTEST.md, map_paint: tools, painting, energy, time scales */
    { "card.edit", { GUEST_WIN_EDIT, -1 }, "cards.edit", "Edit",
      "cards.edit.body",
      "Change the planet here.  Choose a tool on the left, then click or drag on "
      "the map.  Most tools cost omega energy, and some work only in certain "
      "time scales." },
    /* PLAYTEST.md, model_views and energy_controls */
    { "card.models", { GUEST_WIN_MODELS, -1 }, "cards.models", "Models",
      "cards.models.body",
      "Set how one part of the planet works: its ground, air, life or people.  "
      "Click a control to change it.  Changes cost omega energy." },
    /* GUEST_UI.md, windows 14 to 16; PLAYTEST.md, graph_views */
    { "card.graphs", { GUEST_WIN_AIR_SAMPLE, GUEST_WIN_BIOMES, GUEST_WIN_LIFE },
      "cards.graphs", "Graphs", "cards.graphs.body",
      "See what the planet is made of right now.  The Graphs menu has one graph "
      "each for the air, the biomes, the kinds of life and technology." },
    /* reference topic "civilization" */
    { "card.technology", { GUEST_WIN_TECHNOLOGY, -1 },
      "cards.technology", "Technology", "cards.technology.body",
      "Compare the levels of technology on the planet.  Technology begins when "
      "intelligent life builds its first cities." },
    /* PLAYTEST.md, history_graph */
    { "card.history", { GUEST_WIN_HISTORY, -1 }, "cards.history", "History",
      "cards.history.body",
      "See how the planet has changed.  The buttons below the graph choose the "
      "value: gases, temperatures, life, fuels, war and more." },
    /* reference topic "graphs" */
    { "card.report", { GUEST_WIN_REPORT, -1 }, "cards.report", "Report",
      "cards.report.body",
      "A summary of your planet in words and numbers.  Look here when you want "
      "to know how it is doing." },
    /* PLAYTEST.md, window_globe */
    { "card.globe", { GUEST_WIN_GLOBE, -1 }, "cards.globe", "Globe",
      "cards.globe.body",
      "Watch your planet turn in space.  To change something, go back to the map "
      "or open Edit in the Windows menu." },
};
#define CARDS ((int)(sizeof g_card / sizeof g_card[0]))

static struct {
    void (*show)(int on);
    void (*replay_chosen)(void);
    int shown;                  /* the setting */
    int current;                /* card for the window in front, or -1 */
    int replay;                 /* card chosen on the Guide page, or -1 */
    char text[512];
} g = { .current = -1, .replay = -1 };

int guide_cards_count(void) { return CARDS; }
const char *guide_cards_id(int card) { return g_card[card].id; }
int guide_cards_shown(void) { return g.shown; }

int guide_cards_current(void)
{
    return g.replay >= 0 ? g.replay : g.shown ? g.current : -1;
}

int guide_cards_of_window(int window)
{
    for (int i = 0; i < CARDS && window >= 0; i++)
        for (int k = 0; k < 3 && g_card[i].window[k] >= 0; k++)
            if (g_card[i].window[k] == window) return i;
    return -1;
}

const char *guide_cards_watch(int front, int dialog)
{
    if (!g.shown || dialog) return NULL;
    int card = guide_cards_of_window(front);
    if (card == g.current) return NULL;
    if (card >= 0 && guide_seen_has(g_card[card].id)) card = -1;
    if (card == g.current) return NULL;
    g.current = card;
    /* Counts as seen at once, so closing the window is enough to dismiss it. */
    if (card >= 0) guide_seen_set(g_card[card].id, 1);
    guide_panel_refresh();
    return card >= 0 ? g_card[card].id : NULL;
}

void guide_cards_show(int on)
{
    if (!on) g.replay = -1;
    if (!on || !g.shown) g.current = -1;
    g.shown = on != 0;
    guide_panel_refresh();
}

/* ---- the panel ---------------------------------------------------------- */

static int panel_content(void *user, GuideContent *out)
{
    (void)user;
    int i = guide_cards_current();
    if (i < 0) return 0;
    snprintf(g.text, sizeof g.text, "%s\n%s",
             host_text(g_card[i].body_key, g_card[i].body),
             host_text("cards.close_window",
                       "The box in the window's top left corner closes it."));
    out->title = host_text(g_card[i].key, g_card[i].title);
    out->body = g.text;
    out->button[0] = host_text("cards.got_it", "Got it");
    if (g.shown) out->button[1] = host_text("cards.no_more", "No more cards");
    return 1;
}

static void panel_press(void *user, int button)
{
    (void)user;
    if (g.replay >= 0) g.replay = -1;
    else g.current = -1;
    if (button == 1 && g.show) g.show(0);
}

/* ---- the Guide page ----------------------------------------------------- */

enum { ROW_SHOW = CARDS, ROW_AGAIN, ROWS };

static int page_count(void *user) { (void)user; return ROWS; }

static void page_row(void *user, int i, GuideRow *out)
{
    (void)user;
    out->action = 1;
    if (i < CARDS) {
        out->label = host_text(g_card[i].key, g_card[i].title);
        out->help = host_text(g_card[i].body_key, g_card[i].body);
        out->mark = guide_seen_has(g_card[i].id) ? GUIDE_MARK_DONE : GUIDE_MARK_OPEN;
    } else if (i == ROW_SHOW) {
        out->label = g.shown ?
            host_text("cards.page.hide", "Stop explaining new windows") :
            host_text("cards.page.show", "Explain each window the first time");
        out->help = host_text("cards.page.show.help",
            "A small card says what a game window is for when you first open it.  "
            "It never stops the game.");
    } else {
        out->label = host_text("cards.page.again", "Explain every window again");
        out->help = host_text("cards.page.again.help",
            "Each card comes up once more when you open its window.");
    }
}

static void page_activate(void *user, int i)
{
    (void)user;
    if (i < CARDS) {
        g.replay = i;
        guide_panel_refresh();
        if (g.replay_chosen) g.replay_chosen();
    } else if (i == ROW_SHOW) {
        if (g.show) g.show(!g.shown);
    } else if (i == ROW_AGAIN) {
        for (int k = 0; k < CARDS; k++) guide_seen_set(g_card[k].id, 0);
        g.current = -1;
        if (g.show && !g.shown) g.show(1);
        guide_panel_refresh();
    }
}

static const char *page_title(void *user)
{
    (void)user;
    return host_text("cards.title", "What the game's windows are for");
}

int guide_cards_init(void (*show)(int on), void (*replay)(void))
{
    static const GuideSource source = { panel_content, panel_press, NULL };
    static const GuideSection section = { page_title, page_count, page_row,
                                          page_activate, NULL };
    memset(&g, 0, sizeof g);
    g.current = g.replay = -1;
    g.show = show;
    g.replay_chosen = replay;
    return guide_panel_add(&source) == 0 && guide_page_add(&section) == 0 ? 0 : -1;
}
