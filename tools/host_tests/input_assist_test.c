/*
 * input_assist_test.c - sticky modifiers, held buttons, slow double-clicks and
 * key repeat (issue #63).
 *
 * host-test-sources: src/recomp/host/input_assist.c
 */
#include "host_test.h"
#include "recomp/host/input_assist.h"

enum { SHIFT, CTRL, ALT, KEY = ASSIST_KEY_OTHER, SKIP = ASSIST_KEY_IGNORED };

/* What the game has seen, as a real window would deliver it. */
typedef struct Game {
    InputAssist a;
    int down[256];
    int mods[ASSIST_MODS];      /* bit 1, 2: left, right key */
    int last[ASSIST_MODS];      /* the last one pressed */
    int button[8][2];
    char log[400];
    unsigned long ms;
    int can_double;
} Game;

static void note(Game *g, const char *s)
{
    size_t n = strlen(g->log);
    snprintf(g->log + n, sizeof g->log - n, "%s%s", n ? " " : "", s);
}

/* As in the window code, pressing a key that is down or releasing one that is up
 * does nothing. */
static void mod_to_game(Game *g, int m, int id, int down)
{
    static const char *const names[] = { "S", "C", "A" };
    char s[8];
    int was = g->mods[m];
    if (down) {
        g->last[m] = id;
        g->mods[m] |= id;
    } else
        g->mods[m] &= ~id;
    if (!was == !g->mods[m]) return;
    snprintf(s, sizeof s, "%s%s", down ? "+" : "-", names[m]);
    note(g, s);
}

static void flush(Game *g)
{
    unsigned r = input_assist_take_release(&g->a);
    for (int m = 0; m < ASSIST_MODS; m++)
        if (r >> m & 1) mod_to_game(g, m, g->last[m], 0);
}

static void key(Game *g, int kind, int id, int down)
{
    if (!input_assist_key(&g->a, kind, (uint32_t)id, down, 0)) {
        if (kind >= 0) {
            mod_to_game(g, kind, id, down);
        } else {
            char s[8];
            CHECK(g->down[id] != down);
            g->down[id] = down;
            snprintf(s, sizeof s, "%s%c", down ? "+" : "-", id);
            note(g, s);
        }
    }
    flush(g);
}

static void tap(Game *g, int kind, int id)
{
    key(g, kind, id, 1);
    key(g, kind, id, 0);
}

static void edges(Game *g, const AssistEdge *e, int n)
{
    CHECK(n <= ASSIST_EDGES_MAX);
    for (int i = 0; i < n; i++) {
        char s[8];
        if (g->button[e[i].source][e[i].button] == e[i].down) continue;
        g->button[e[i].source][e[i].button] = e[i].down;
        snprintf(s, sizeof s, "%s%s", e[i].down ? "+" : "-",
                 e[i].button ? "R" : "L");
        note(g, s);
    }
}

static void mouse(Game *g, int source, int button, int down, unsigned long ms)
{
    AssistEdge e[ASSIST_EDGES_MAX];
    g->ms += ms;
    edges(g, e, input_assist_button_due(&g->a, g->ms, e));
    edges(g, e, input_assist_button(&g->a, source, button, down, 100, 100,
                                    g->can_double, g->ms, e));
}

static void click(Game *g, int button, unsigned long wait)
{
    mouse(g, 0, button, 1, wait);
    mouse(g, 0, button, 0, 60);
}

static void later(Game *g, unsigned long ms)
{
    AssistEdge e[ASSIST_EDGES_MAX];
    g->ms += ms;
    edges(g, e, input_assist_button_due(&g->a, g->ms, e));
}

static void start(Game *g, InputAssistConfig cfg)
{
    memset(g, 0, sizeof *g);
    g->ms = 5000;
    g->can_double = 1;
    input_assist_config(&g->a, &cfg);
}

/* The log since the last call, and nothing left down. */
#define SAW(g, want) do { \
        CHECKF(!strcmp((g).log, want), "got \"%.90s\", want \"%s\"", (g).log, want); \
        (g).log[0] = '\0'; \
    } while (0)

static void all_up(Game *g)
{
    int n = 0;
    for (int i = 0; i < 256; i++) n += g->down[i];
    for (int i = 0; i < ASSIST_MODS; i++) n += g->mods[i];
    for (int i = 0; i < 8; i++) n += g->button[i][0] + g->button[i][1];
    CHECKF(n == 0, "%d still down", n);
}

static void sticky_cases(void)
{
    Game g;
    start(&g, (InputAssistConfig){ .sticky = 1 });
    tap(&g, CTRL, 1);
    CHECK(input_assist_mods(&g.a) == ASSIST_CTRL);
    CHECK(g.a.notice == ASSIST_NOTICE_NEXT_KEY && g.a.notice_mod == ASSIST_CTRL);
    tap(&g, KEY, 'e');
    SAW(g, "+C +e -e -C");
    tap(&g, KEY, 'e');                          /* for one key only */
    SAW(g, "+e -e");
    tap(&g, SHIFT, 1);                          /* they add up */
    tap(&g, CTRL, 1);
    tap(&g, KEY, 'k');
    SAW(g, "+S +C +k -k -S -C");
    all_up(&g);

    tap(&g, SHIFT, 1);                          /* twice locks, again ends it */
    tap(&g, SHIFT, 1);
    CHECK(g.a.notice == ASSIST_NOTICE_LOCKED);
    tap(&g, KEY, 'a');
    tap(&g, KEY, 'b');
    tap(&g, SHIFT, 1);
    CHECK(g.a.notice == ASSIST_NOTICE_OFF);
    tap(&g, KEY, 'c');
    SAW(g, "+S +a -a +b -b -S +c -c");

    key(&g, CTRL, 1, 1);                        /* an ordinary chord stays one */
    tap(&g, KEY, 'x');
    key(&g, CTRL, 1, 0);
    CHECK(input_assist_mods(&g.a) == 0);
    SAW(g, "+C +x -x -C");

    tap(&g, SHIFT, 1);                          /* waiting, then held as well */
    key(&g, SHIFT, 1, 1);
    tap(&g, KEY, 'a');
    tap(&g, KEY, 'b');
    key(&g, SHIFT, 1, 0);
    SAW(g, "+S +a -a +b -b -S");
    all_up(&g);

    key(&g, SHIFT, 1, 1);                       /* both Shift keys: no tap */
    key(&g, SHIFT, 2, 1);
    key(&g, SHIFT, 1, 0);
    key(&g, SHIFT, 2, 0);
    CHECK(input_assist_mods(&g.a) == 0);
    SAW(g, "+S -S");

    tap(&g, SHIFT, 1);                          /* left waits, right is held */
    key(&g, SHIFT, 2, 1);
    tap(&g, KEY, 'a');
    key(&g, SHIFT, 2, 0);
    SAW(g, "+S +a -a -S");
    all_up(&g);

    key(&g, CTRL, 1, 1);                        /* AltGr on Windows */
    key(&g, SKIP, 'G', 1);
    key(&g, SKIP, 'G', 0);
    key(&g, CTRL, 1, 0);
    CHECK(input_assist_mods(&g.a) == 0);
    g.log[0] = '\0';
    tap(&g, SHIFT, 1);
    tap(&g, SKIP, 'L');                         /* Caps Lock uses nothing up */
    CHECK(input_assist_mods(&g.a) == ASSIST_SHIFT);
    key(&g, KEY, 'a', 1);                       /* overlapping keys */
    key(&g, KEY, 'b', 1);
    key(&g, KEY, 'b', 0);
    CHECK(input_assist_mods(&g.a) == ASSIST_SHIFT);
    key(&g, KEY, 'a', 0);
    CHECK(input_assist_mods(&g.a) == 0);
    all_up(&g);
    g.log[0] = '\0';

    tap(&g, ALT, 1);                            /* switched off while waiting */
    input_assist_config(&g.a, &(InputAssistConfig){ 0 });
    flush(&g);
    SAW(g, "+A -A");
    tap(&g, ALT, 1);
    SAW(g, "+A -A");
    all_up(&g);

    start(&g, (InputAssistConfig){ .sticky = 1 });
    key(&g, CTRL, 1, 1);                        /* focus lost with Ctrl down */
    input_assist_reset(&g.a);
    CHECK(!input_assist_key(&g.a, CTRL, 1, 0, 0));  /* its release is no tap */
    CHECK(input_assist_mods(&g.a) == 0);
}

static void button_cases(void)
{
    Game g;
    start(&g, (InputAssistConfig){ .toggle_right = 1 });
    click(&g, 1, 0);
    CHECK(g.a.notice == ASSIST_NOTICE_RIGHT_HELD);
    SAW(g, "+R");
    click(&g, 1, 900);
    CHECK(g.a.notice == ASSIST_NOTICE_LET_GO);
    SAW(g, "-R");
    click(&g, 0, 100);
    SAW(g, "+L -L");
    click(&g, 1, 0);                            /* the other button ends it */
    click(&g, 0, 100);
    SAW(g, "+R -R +L -L");
    click(&g, 1, 0);                            /* so does another device */
    mouse(&g, 1, 1, 1, 50);
    mouse(&g, 1, 1, 0, 50);
    SAW(g, "+R -R");
    all_up(&g);

    AssistEdge e[ASSIST_EDGES_MAX];
    click(&g, 1, 0);                            /* switched off while held */
    edges(&g, e, input_assist_mouse_off(&g.a, e));
    input_assist_config(&g.a, &(InputAssistConfig){ 0 });
    SAW(g, "+R -R");
    click(&g, 1, 0);
    SAW(g, "+R -R");
    all_up(&g);

    start(&g, (InputAssistConfig){ .toggle_right = 1, .drag_lock_ms = 500 });
    mouse(&g, 0, 1, 1, 0);                      /* focus lost under the finger */
    input_assist_reset(&g.a);
    memset(g.button, 0, sizeof g.button);       /* the owner released it */
    mouse(&g, 0, 1, 0, 50);
    mouse(&g, 0, 0, 0, 5000);
    CHECK(!g.a.locked[0] && !g.a.locked[1]);
    all_up(&g);

    start(&g, (InputAssistConfig){ .drag_lock_ms = 500 });
    click(&g, 0, 0);
    SAW(g, "+L -L");
    mouse(&g, 0, 0, 1, 0);
    mouse(&g, 0, 0, 0, 499);
    SAW(g, "+L -L");
    mouse(&g, 0, 0, 1, 0);
    mouse(&g, 0, 0, 0, 500);
    CHECK(g.a.notice == ASSIST_NOTICE_LEFT_HELD);
    SAW(g, "+L");
    click(&g, 0, 2000);
    SAW(g, "-L");
    click(&g, 0, 100);
    SAW(g, "+L -L");
    click(&g, 1, 100);                          /* the right button is not in it */
    SAW(g, "+R -R");

    start(&g, (InputAssistConfig){ .drag_lock_ms = 500 });
    mouse(&g, 0, 0, 1, 0);                      /* two devices hold it too long */
    mouse(&g, 1, 0, 1, 0);
    mouse(&g, 1, 0, 0, 600);
    mouse(&g, 0, 0, 0, 600);
    click(&g, 0, 100);
    all_up(&g);

    start(&g, (InputAssistConfig){ 0 });        /* the shortcuts work without */
    edges(&g, e, input_assist_hold(&g.a, 2, 0, e));
    edges(&g, e, input_assist_hold(&g.a, 2, 0, e));
    SAW(g, "+L -L");
    edges(&g, e, input_assist_hold(&g.a, 2, 0, e));
    edges(&g, e, input_assist_hold(&g.a, 2, 1, e));
    click(&g, 1, 100);
    SAW(g, "+L -L +R -R");
    all_up(&g);
}

static void double_click_cases(void)
{
    Game g;
    start(&g, (InputAssistConfig){ .double_click_ms = 1500 });
    click(&g, 0, 0);
    click(&g, 0, 900);
    SAW(g, "+L -L +L -L");
    later(&g, 30);
    SAW(g, "");
    later(&g, 60);                              /* the last two are quick */
    SAW(g, "+L -L");
    all_up(&g);
    click(&g, 0, 5000);                         /* the second one starts a drag */
    mouse(&g, 0, 0, 1, 900);
    later(&g, 200);
    SAW(g, "+L -L +L -L +L");
    mouse(&g, 0, 0, 0, 500);
    SAW(g, "-L");
    click(&g, 0, 5000);                         /* something else comes first */
    click(&g, 0, 900);
    click(&g, 1, 10);
    SAW(g, "+L -L +L -L +L -L +R -R");
    click(&g, 0, 5000);                         /* focus lost before it is sent */
    click(&g, 0, 900);
    input_assist_reset(&g.a);
    later(&g, 500);
    SAW(g, "+L -L +L -L");
    all_up(&g);
    click(&g, 0, 5000);
    click(&g, 0, 900);
    later(&g, 200);
    g.log[0] = '\0';
    click(&g, 0, 900);                          /* a third one is new */
    SAW(g, "+L -L");
    click(&g, 0, 200);                          /* quick enough by itself */
    SAW(g, "+L -L");
    click(&g, 0, 5000);
    click(&g, 0, 2000);                         /* too late */
    SAW(g, "+L -L +L -L");
    AssistEdge e[ASSIST_EDGES_MAX];
    CHECK(input_assist_button(&g.a, 0, 0, 1, 120, 100, 1, g.ms + 600, e) == 1);
    CHECK(input_assist_button(&g.a, 0, 0, 0, 120, 100, 1, g.ms + 650, e) == 1);
    g.can_double = 0;                           /* nothing to double-click */
    click(&g, 0, 5000);
    click(&g, 0, 600);
    SAW(g, "+L -L +L -L");
    all_up(&g);
}

static void repeat_cases(void)
{
    Game g;
    uint16_t ax = 0;
    start(&g, (InputAssistConfig){ .repeat_rate = 10, .repeat_delay_ms = 500 });
    input_assist_repeat_down(&g.a, 7, 0x0E08, 1000);
    CHECK(!input_assist_repeat_due(&g.a, 1499, &ax));
    CHECK(input_assist_repeat_due(&g.a, 1500, &ax) && ax == 0x0E08);
    CHECK(!input_assist_repeat_due(&g.a, 1599, &ax));
    CHECK(input_assist_repeat_due(&g.a, 1600, &ax));
    CHECK(input_assist_repeat_due(&g.a, 9000, &ax));        /* no burst */
    CHECK(!input_assist_repeat_due(&g.a, 9001, &ax));
    input_assist_repeat_down(&g.a, 8, 0x1E61, 9010);        /* the last key wins */
    input_assist_repeat_up(&g.a, 7);
    CHECK(input_assist_repeat_due(&g.a, 9510, &ax) && ax == 0x1E61);
    input_assist_repeat_up(&g.a, 8);
    CHECK(!input_assist_repeat_due(&g.a, 20000, &ax));
    static const uint16_t never[] = { 0x1C0D, 0x011B, 0x0F09, 0x1D00, 0x2A00, 0x3800 };
    for (int i = 0; i < 6; i++) {
        input_assist_repeat_down(&g.a, 9, never[i], 0);
        CHECKF(!input_assist_repeat_due(&g.a, 60000, &ax), "%04X repeats", never[i]);
    }
    input_assist_repeat_down(&g.a, 9, 0x1E61, 0);
    input_assist_reset(&g.a);
    CHECK(!input_assist_repeat_due(&g.a, 60000, &ax));
    start(&g, (InputAssistConfig){ 0 });
    input_assist_repeat_down(&g.a, 9, 0x1E61, 0);
    CHECK(!input_assist_repeat_due(&g.a, 60000, &ax));
}

/* Shift, Ctrl, Alt, right Shift and three letters. */
static void rnd_key(Game *g, int k, int down)
{
    if (k < 4) key(g, k % 3, k < 3 ? 1 : 2, down);
    else key(g, KEY, 'a' + k, down);
}

/* Any input whatsoever: never two presses in a row, everything up at the end. */
static void random_cases(void)
{
    unsigned r = 63;
    for (int round = 0; round < 200; round++) {
        Game g;
        AssistEdge e[ASSIST_EDGES_MAX];
        int keys[7] = { 0 }, btn[2][2] = { { 0 } };
        start(&g, (InputAssistConfig){ round & 1, round >> 1 & 1,
                                       round & 4 ? 300 : 0, round & 8 ? 900 : 0, 0, 0 });
        for (int i = 0; i < 120; i++) {
            r = r * 1103515245u + 12345u;
            unsigned v = r >> 16;
            if (v & 1) {
                int k = (int)(v >> 1) % 7;
                keys[k] ^= 1;
                rnd_key(&g, k, keys[k]);
            } else {
                int s = v >> 1 & 1, b = v >> 2 & 1;
                btn[s][b] ^= 1;
                mouse(&g, s, b, btn[s][b], v >> 3 & 511);
            }
            g.log[0] = '\0';
        }
        for (int k = 0; k < 7; k++)
            if (keys[k]) rnd_key(&g, k, 0);
        for (int s = 0; s < 2; s++)
            for (int b = 0; b < 2; b++)
                if (btn[s][b]) mouse(&g, s, b, 0, 10);
        edges(&g, e, input_assist_mouse_off(&g.a, e));
        input_assist_config(&g.a, &(InputAssistConfig){ 0 });
        flush(&g);
        all_up(&g);
    }
}

int main(void)
{
    sticky_cases();
    button_cases();
    double_click_cases();
    repeat_cases();
    random_cases();
    return ht_finish("input_assist");
}
