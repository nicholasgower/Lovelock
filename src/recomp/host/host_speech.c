/* host_speech.c - see host_speech.h. */
#include "host_speech.h"

#include "host_osd.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

#define READ_MS 40ul            /* between two looks at a page */
#define UNASKED_MAX 2           /* changes read without any input */
#define PIECES 6                /* texts in one row */
#define TEXTS 48                /* other texts on a page */
#define MESSAGES 6
#define HUDS 4

/* Parts of a page that can have the focus. */
enum { P_FOCUS, P_BUTTON, P_FIELD, P_ROW, P_TAB, PARTS };

typedef struct Snap {
    const char *page;           /* id; NULL = none */
    char title[200];
    char part[PARTS][520];
    char piece[PIECES][260];    /* of P_ROW */
    int pieces;
    char text[6000];            /* the other texts, each with its NUL */
    int off[TEXTS], n, used;
    /* while reading */
    HwRect row, rows;           /* the last row; all of them together */
    int row_on, title_y, title_at;
} Snap;

static struct {
    int on;
    SpeechOut out;
    Snap page, next;
    unsigned hud_hash[HUDS];
    const char *hud[HUDS];
    int huds;
    const HostPages *pages;     /* only compared: another one starts afresh */
    unsigned long inputs, frame, read_ms;
    int fresh;                  /* read the page as if it had just opened */
    int unasked;
    char osd[256];
    char focus[HOST_SPEECH_MAX];            /* "" = nothing waiting */
    char message[MESSAGES][800];            /* a guide card fits */
    int messages;
} g;

/* ---- text --------------------------------------------------------------- */

/* Append with a separator, cutting at a whole character. */
static void join(char *out, size_t cap, const char *sep, const char *s)
{
    size_t n = strlen(out);
    if (!*s) return;
    if (*sep == '.' && n && strchr(".:!?", out[n - 1])) sep++;     /* has its own */
    for (const char *p = n ? sep : ""; *p && n + 1 < cap; ) out[n++] = *p++;
    while (*s && n + 1 < cap) out[n++] = *s++;
    if (*s)
        while (n && ((unsigned char)out[n - 1] & 0xC0) == 0x80) n--;
    if (*s && n && ((unsigned char)out[n - 1] & 0x80)) n--;
    out[n] = 0;
}

static int starts(const char *s, const char *with)
{
    return !strncmp(s, with, strlen(with));
}

/* Turn what is drawn into what is said.  Signs that stand for something get a
 * word, decoration goes, and white space becomes single spaces. */
static void clean(const char *s, char *out, size_t cap)
{
    size_t n = 0;
    int gap = 0;
    out[0] = 0;
    while (*s == ' ' || *s == '\n') s++;
    if (!strcmp(s, "-")) s = host_text("speech.none", "none");
    else if (!strcmp(s, "\xE2\x88\x9A")) s = host_text("speech.done", "done");
    else if (!strcmp(s, ">")) return;
    else if (starts(s, "( ) ")) s += 4;
    else if (starts(s, "(*)") || starts(s, "[x]") || starts(s, "[ ]")) {
        join(out, cap, "", *s == '(' ? host_text("speech.chosen", "chosen") :
                           s[1] == 'x' ? host_text("speech.marked", "marked") :
                                         host_text("speech.unmarked", "not marked"));
        s += 3;
        while (*s == ' ') s++;
        if (*s) join(out, cap, "", ", ");
        n = strlen(out);
    }
    size_t len = strlen(s);
    if (len > 4 && starts(s, "< ") && !strcmp(s + len - 2, " >")) {
        s += 2;
        len -= 4;
    }
    for (const char *end = s + len; s < end; s++) {
        if (*s == ' ' || *s == '\n') {
            /* A new line is a new sentence. */
            if (*s == '\n' && n && n + 2 < cap && !strchr(".:!?,", out[n - 1]))
                out[n++] = '.';
            gap = 1;
            continue;
        }
        size_t bytes = 1;
        while (s + bytes < end && ((unsigned char)s[bytes] & 0xC0) == 0x80) bytes++;
        if (n + bytes + 2 > cap) break;
        if (gap && n && out[n - 1] != ' ') out[n++] = ' ';
        gap = 0;
        memcpy(out + n, s, bytes);
        n += bytes;
        s += bytes - 1;
    }
    out[n] = 0;
}

/* ---- reading a page ----------------------------------------------------- */

static int inside(HwRect r, HwRect at)
{
    return hw_rect_contains(&r, at.x, at.y);
}

static void add_text(Snap *s, HwRect at, const char *text)
{
    char *p = s->text + s->used;
    size_t room = sizeof s->text - (size_t)s->used;
    if (s->n == TEXTS || room < 8) return;
    clean(text, p, room);
    if (!p[0] || !p[1]) return;         /* a mark, or an axis letter */
    size_t len = strlen(p);
    if (len > 2 && !strcmp(p + len - 2, " -")) return;      /* a name without a value */
    /* The title is the topmost text, whatever is drawn first. */
    if (!at.h) { /* hw_say() has no place */ }
    else if (s->title_at < 0 || at.y < s->title_y) {
        s->title_at = s->n;
        s->title_y = at.y;
    }
    s->off[s->n++] = s->used;
    s->used += (int)strlen(p) + 1;
}

static void add_piece(Snap *s, const char *text)
{
    if (s->pieces == PIECES) return;
    clean(text, s->piece[s->pieces], sizeof s->piece[0]);
    if (s->piece[s->pieces][0]) s->pieces++;
}

static void with_role(char *out, size_t cap, const char *name, const char *key,
                      const char *role)
{
    clean(name, out, cap);
    join(out, cap, ", ", host_text(key, role));
}

static void add(void *user, HwSayKind kind, HwRect r, const char *text, unsigned flags)
{
    Snap *s = (Snap *)user;
    switch (kind) {
        case HW_SAY_PANEL:
            memset(s, 0, sizeof *s);
            s->title_at = -1;
            break;
        case HW_SAY_ROW:
            s->row = r;
            if (!s->rows.h) s->rows = r;
            if (r.y < s->rows.y) { s->rows.h += s->rows.y - r.y; s->rows.y = r.y; }
            if (r.y + r.h > s->rows.y + s->rows.h) s->rows.h = r.y + r.h - s->rows.y;
            /* Selected in a list without the focus: the focus is elsewhere. */
            s->row_on = (flags & (HW_SELECTED | HW_FOCUSED)) && !(flags & HW_INACTIVE);
            if (s->row_on) {
                s->pieces = 0;
                if (flags & HW_DISABLED)
                    add_piece(s, host_text("speech.unavailable", "unavailable"));
            }
            break;
        case HW_SAY_TEXT:
            if (!s->rows.h) add_text(s, r, text);
            else if (inside(s->row, r)) { if (s->row_on) add_piece(s, text); }
            else if (!inside(s->rows, r)) add_text(s, r, text);
            break;
        case HW_SAY_DETAIL:
            if (s->row_on) add_piece(s, text);
            break;
        case HW_SAY_BUTTON:
            if (!(flags & HW_FOCUSED)) break;
            with_role(s->part[P_BUTTON], sizeof s->part[0], text, "speech.button",
                      "button");
            if (flags & HW_DISABLED)
                join(s->part[P_BUTTON], sizeof s->part[0], ", ",
                     host_text("speech.unavailable", "unavailable"));
            break;
        case HW_SAY_TAB:
            with_role(s->part[P_TAB], sizeof s->part[0], text, "speech.tab", "tab");
            break;
        case HW_SAY_FIELD:
            if ((flags & HW_FOCUSED) && !(flags & HW_DISABLED))
                snprintf(s->part[P_FIELD], sizeof s->part[0], "%s", *text ? text :
                         host_text("speech.empty", "empty"));
            break;
        case HW_SAY_FOCUS:
            clean(text, s->part[P_FOCUS], sizeof s->part[0]);
            break;
    }
}

/* id NULL = the modal page with the input. */
static void read_page(HostPages *pages, const char *id, Snap *s)
{
    HwSay say = { add, s };
    memset(s, 0, sizeof *s);
    s->title_at = -1;
    const char *page = host_pages_read(pages, id, &say);
    s->page = page;                 /* after the last HW_SAY_PANEL */
    if (s->title_at >= 0)
        snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1,
                 s->text + s->off[s->title_at]);
    for (int i = 0; i < s->pieces; i++)
        join(s->part[P_ROW], sizeof s->part[0], ", ", s->piece[i]);
}

static const char *main_part(const Snap *s)
{
    for (int i = 0; i < PARTS; i++)
        if (s->part[i][0]) return s->part[i];
    return "";
}

static int has_text(const Snap *s, const char *text)
{
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->text + s->off[i], text)) return 1;
    return 0;
}

/* 1 if s has this text with other digits: a date or a counter that went on. */
static int has_older(const Snap *s, const char *text)
{
    for (int i = 0; i < s->n; i++) {
        const char *a = s->text + s->off[i], *b = text;
        int digits = 0;
        for (;;) {
            while ((*a >= '0' && *a <= '9') || *a == ',') a++;
            while ((*b >= '0' && *b <= '9') || *b == ',') { b++; digits = 1; }
            if (*a != *b || !*a) break;
            a++;
            b++;
        }
        if (digits && *a == *b) return 1;
    }
    return 0;
}

int host_speech_check(HostPages *pages, char *why, size_t n)
{
    static Snap s;
    read_page(pages, NULL, &s);
    const char *problem = !s.page ? "no page is open" :
                          !s.title[0] ? "it has no title" :
                          !main_part(&s)[0] && s.n < 2 ? "it has no focus and no text" :
                          NULL;
    snprintf(why, n, "%s", problem ? problem : "");
    return !problem;
}

/* ---- what is new -------------------------------------------------------- */

static void say_part(const Snap *s, int i, char *out, size_t cap)
{
    if (i == P_FIELD && s->part[i][0]) {
        join(out, cap, ". ", host_text("speech.edit", "edit"));
        join(out, cap, ", ", s->part[i]);
    } else {
        join(out, cap, ". ", s->part[i]);
    }
}

static void say_main(const Snap *s, char *out, size_t cap)
{
    for (int i = 0; i < PARTS; i++)
        if (s->part[i][0]) { say_part(s, i, out, cap); return; }
}

static void say_field(const char *was, const char *is, char *out, size_t cap)
{
    const char *none = host_text("speech.empty", "empty");
    size_t a = strcmp(was, none) ? strlen(was) : 0, b = strcmp(is, none) ? strlen(is) : 0;
    /* One more or one less at the end: say only that. */
    if (a && b > a && !strncmp(is, was, a))
        join(out, cap, ". ", !strcmp(is + a, " ") ? host_text("speech.space", "space") :
                                                    is + a);
    else if (b && a > b && !strncmp(is, was, b)) {
        join(out, cap, ". ", host_text("speech.deleted", "deleted"));
        join(out, cap, " ", !strcmp(was + b, " ") ? host_text("speech.space", "space") :
                                                    was + b);
    } else {
        join(out, cap, ". ", is);
    }
}

static void say_row(const Snap *was, const Snap *is, char *out, size_t cap)
{
    /* The same row with another value: say only the value. */
    int same = was->pieces == is->pieces && is->pieces > 1 &&
               !strcmp(was->piece[0], is->piece[0]);
    char s[520] = "";
    for (int i = 0; i < is->pieces; i++)
        if (!same || strcmp(was->piece[i], is->piece[i]))
            join(s, sizeof s, ", ", is->piece[i]);
    join(out, cap, ". ", s);
}

static void compare(const Snap *was, const Snap *is, char *out, size_t cap)
{
    int lost = 0;
    out[0] = 0;
    if (was->page != is->page || strcmp(was->title, is->title)) {
        join(out, cap, ". ", is->title);
        if (main_part(is) != is->part[P_TAB]) say_part(is, P_TAB, out, cap);
        say_main(is, out, cap);
        for (int i = 0; i < is->n; i++)
            if (strcmp(is->text + is->off[i], is->title))
                join(out, cap, ". ", is->text + is->off[i]);
        return;
    }
    static const int order[PARTS] = { P_TAB, P_FOCUS, P_FIELD, P_ROW, P_BUTTON };
    for (int k = 0; k < PARTS; k++) {
        int i = order[k];
        const char *a = was->part[i], *b = is->part[i];
        if (!strcmp(a, b)) continue;
        if (!*b) lost = 1;
        else if (i == P_FIELD && *a) say_field(a, b, out, cap);
        else if (i == P_ROW && *a) say_row(was, is, out, cap);
        else say_part(is, i, out, cap);
    }
    /* The focus went back to something that was there all the time. */
    if (lost && !out[0]) say_main(is, out, cap);
    /* Entering a part to read it, such as the text of a topic, reads it. */
    int all = is->part[P_FOCUS][0] && strcmp(was->part[P_FOCUS], is->part[P_FOCUS]);
    if (lost && !out[0]) all = 1;           /* back in an empty list */
    int moved = out[0] != 0;
    for (int i = 0; i < is->n; i++) {
        const char *s = is->text + is->off[i];
        if (!strcmp(s, is->title) || (is->pieces && !strcmp(s, is->piece[0]))) continue;
        if (all || (!has_text(was, s) && !(moved && has_older(was, s))))
            join(out, cap, ". ", s);
    }
}

/* ---- the queue ---------------------------------------------------------- */

static void say_now(const char *text)
{
    if (*text) snprintf(g.focus, sizeof g.focus, "%.*s", (int)sizeof g.focus - 1, text);
}

void host_speech_message(const char *text)
{
    char s[sizeof g.message[0]];
    if (!g.on || !text) return;
    clean(text, s, sizeof s);
    if (!s[0]) return;
    for (int i = 0; i < g.messages; i++)
        if (!strcmp(g.message[i], s)) return;
    if (g.messages == MESSAGES) {       /* the oldest says least by now */
        memmove(g.message[0], g.message[1], sizeof g.message - sizeof g.message[0]);
        g.messages--;
    }
    strcpy(g.message[g.messages++], s);
}

static void pump(void)
{
    if (g.focus[0]) {
        g.out.say(g.out.user, g.focus, 1);
        g.focus[0] = 0;
    } else if (g.messages && !g.out.busy(g.out.user)) {
        g.out.say(g.out.user, g.message[0], 0);
        g.messages--;
        memmove(g.message[0], g.message[1], sizeof g.message - sizeof g.message[0]);
    }
}

/* ---- driven from outside ------------------------------------------------ */

static void look(HostPages *pages)
{
    static char text[HOST_SPEECH_MAX];
    char why[80];
    int input = pages->inputs != g.inputs;
    g.inputs = pages->inputs;
    if (g.fresh) memset(&g.page, 0, sizeof g.page);
    read_page(pages, NULL, &g.next);
    int moved = g.next.page != g.page.page;
    if (!g.next.page) {
        if (moved && !g.fresh) say_now(host_text("speech.game", "Back in the game"));
    } else {
        if (moved && !host_speech_check(pages, why, sizeof why))
            fprintf(stderr, "[SPEECH] page '%s' cannot be read: %s\n", g.next.page, why);
        if (input || moved) g.unasked = 0;
        compare(&g.page, &g.next, text, sizeof text);
        if (text[0] && (input || moved)) say_now(text);
        else if (text[0] && g.unasked++ < UNASKED_MAX) host_speech_message(text);
    }
    g.page = g.next;
    g.fresh = 0;
}

static unsigned hash(const Snap *s)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < s->used; i++) h = (h ^ (unsigned char)s->text[i]) * 16777619u;
    return h;
}

static void look_hud(HostPages *pages, int i)
{
    static Snap s;
    char text[sizeof g.message[0]] = "";
    read_page(pages, g.hud[i], &s);
    unsigned h = s.page && s.n ? hash(&s) : 0;
    if (h == g.hud_hash[i]) return;
    g.hud_hash[i] = h;
    if (!h) return;
    join(text, sizeof text, ". ", s.title);
    /* The last text is the one that explains what to do. */
    if (s.n > 1) join(text, sizeof text, ". ", s.text + s.off[s.n - 1]);
    host_speech_message(text);
}

void host_speech_poll(HostPages *pages, unsigned long now)
{
    if (!g.on) return;
    if (pages != g.pages) {
        g.pages = pages;
        g.fresh = 1;
    }
    if (pages && (g.fresh || now - g.read_ms >= READ_MS) &&
        (g.fresh || pages->dirty || pages->frame != g.frame ||
         pages->inputs != g.inputs || (g.page.page && !host_pages_modal_open(pages)))) {
        g.read_ms = now;
        g.frame = pages->frame;
        look(pages);
        for (int i = 0; i < g.huds && !g.page.page; i++) look_hud(pages, i);
    }
    if (strcmp(g.osd, host_osd_text())) {
        snprintf(g.osd, sizeof g.osd, "%s", host_osd_text());
        host_speech_message(g.osd);
    }
    pump();
}

void host_speech_read_all(HostPages *pages)
{
    if (!g.on) return;
    if (pages && host_pages_modal_open(pages)) g.fresh = 1;
    else say_now(host_text("speech.no_canvas", "The game's own picture cannot be read "
                           "aloud. F9 opens the Lovelock menu."));
}

void host_speech_add_hud(const char *id)
{
    if (g.huds < HUDS) g.hud[g.huds++] = id;
}

void host_speech_set_output(const SpeechOut *out)
{
    if (g.on) g.out.silence(g.out.user);
    g.on = out != NULL;
    g.focus[0] = 0;
    g.messages = 0;
    g.fresh = 1;
    g.unasked = 0;
    memset(g.hud_hash, 0, sizeof g.hud_hash);
    snprintf(g.osd, sizeof g.osd, "%s", host_osd_text());
    if (out) g.out = *out;
}

int host_speech_on(void) { return g.on; }

void host_speech_reset(void) { memset(&g, 0, sizeof g); }
