/* host_osd.c - brief status text over the picture.  See host_osd.h. */
#include "host_osd.h"

#include <stdio.h>
#include <string.h>

static HostPages *g_pages;
static char g_brief[128], g_lasting[128];
static unsigned long g_since, g_ms;     /* of g_brief */
static int g_minor;                     /* g_brief can be replaced by its like */
static int g_calm;
static int g_had_event;                 /* g_event_at is set */
static unsigned long g_event_at;

const char *host_osd_text(void) { return g_brief[0] ? g_brief : g_lasting; }

/* Top middle, below the game's menu bar: the map inspector's panel can take
 * either side from top to bottom. */
static void osd_render(void *user, HwCtx *c)
{
    enum { MARGIN = 8, PAD = 8, TOP = 22, H = 22, LINES = 4 };
    int max = (c->view.w - 2 * (MARGIN + PAD)) / HW_FONT_W;
    int cols = hw_text_cols(host_osd_text());
    (void)user;
    if (cols > max) cols = max;
    if (cols <= 0) return;
    int lines = hw_text_wrap_count(host_osd_text(), cols);
    if (lines > LINES) lines = LINES;
    int w = cols * HW_FONT_W + 2 * PAD, text_h = lines * HW_FONT_14;
    HwRect r = { (c->view.w - w) / 2, TOP, w, text_h + H - HW_FONT_14 };
    HwRect in = { r.x + PAD, r.y + (H - HW_FONT_14) / 2, cols * HW_FONT_W, text_h };
    hw_panel(c, r);
    hw_text_lines(c, in, HW_FONT_14, host_osd_text(), 0, hw_color(c, HW_COL_TEXT));
}

static const HostPageDef g_page = {
    .id = HOST_OSD_PAGE, .layer = HOST_PAGE_HUD, .render = osd_render,
};

int host_osd_init(HostPages *pages)
{
    g_brief[0] = g_lasting[0] = '\0';
    g_calm = g_had_event = 0;
    g_pages = pages && host_pages_register(pages, &g_page, NULL) == 0 ? pages
                                                                      : NULL;
    return g_pages ? 0 : -1;
}

void host_osd_show(const char *text, unsigned long ms, unsigned long now_ms)
{
    if (!g_pages) return;
    if (!text || !*text) {
        host_osd_hide();
        return;
    }
    char *out = ms ? g_brief : g_lasting;
    snprintf(out, sizeof g_brief, "%s", text);
    /* Do not leave half a character behind. */
    size_t n = strlen(out);
    if (n == sizeof g_brief - 1 && text[n]) {
        while (n && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
        out[n] = '\0';
    }
    if (ms) {
        g_ms = g_calm && ms < HOST_OSD_CALM_MS ? HOST_OSD_CALM_MS : ms;
        g_since = now_ms;
        g_minor = 0;
    } else {
        g_brief[0] = '\0';
    }
    host_pages_open(g_pages, HOST_OSD_PAGE);
    host_pages_invalidate(g_pages);
}

void host_osd_show_minor(const char *text, unsigned long ms, unsigned long now_ms)
{
    host_osd_show(text, ms, now_ms);
    g_minor = 1;
}

void host_osd_show_event(const char *text, unsigned long ms, unsigned long now_ms)
{
    host_osd_show_minor(text, ms, now_ms);
    g_had_event = 1;
    g_event_at = now_ms;
}

void host_osd_set_calm(int on) { g_calm = on; }

int host_osd_busy(unsigned long now_ms)
{
    return g_brief[0] && !g_minor && now_ms - g_since < g_ms;
}

int host_osd_event_waits(unsigned long now_ms)
{
    return host_osd_busy(now_ms) ||
           (g_calm && g_had_event && now_ms - g_event_at < HOST_OSD_CALM_GAP_MS);
}

static void clear(char *text)
{
    if (!text[0]) return;
    text[0] = '\0';
    if (host_osd_text()[0]) host_pages_invalidate(g_pages);
    else host_pages_close(g_pages, HOST_OSD_PAGE);
}

void host_osd_hide(void)
{
    clear(g_lasting);
    clear(g_brief);
}

void host_osd_drop_lasting(void) { clear(g_lasting); }

void host_osd_poll(unsigned long now_ms)
{
    if (g_brief[0] && now_ms - g_since >= g_ms) clear(g_brief);
}
