/* host_osd.c - brief status text over the picture.  See host_osd.h. */
#include "host_osd.h"

#include <stdio.h>
#include <string.h>

static HostPages *g_pages;
static char g_text[128];
static unsigned long g_since, g_ms;     /* g_ms 0 = no time limit */

/* Top middle, below the game's menu bar: the map inspector's panel can take
 * either side from top to bottom. */
static void osd_render(void *user, HwCtx *c)
{
    enum { MARGIN = 8, PAD = 8, TOP = 22, H = 22 };
    int max = (c->view.w - 2 * (MARGIN + PAD)) / HW_FONT_W;
    int cols = hw_text_cols(g_text);
    (void)user;
    if (cols > max) cols = max;
    if (cols <= 0) return;
    int w = cols * HW_FONT_W + 2 * PAD;
    HwRect r = { (c->view.w - w) / 2, TOP, w, H };
    hw_panel(c, r);
    hw_text(c, r.x + PAD, r.y + (H - 14) / 2, HW_FONT_14, g_text, cols,
            hw_color(c, HW_COL_TEXT));
}

static const HostPageDef g_page = {
    .id = HOST_OSD_PAGE, .layer = HOST_PAGE_HUD, .render = osd_render,
};

int host_osd_init(HostPages *pages)
{
    g_text[0] = '\0';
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
    snprintf(g_text, sizeof g_text, "%s", text);
    /* Do not leave half a character behind. */
    size_t n = strlen(g_text);
    if (n == sizeof g_text - 1 && text[n]) {
        while (n && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
        g_text[n] = '\0';
    }
    g_ms = ms;
    g_since = now_ms;
    host_pages_open(g_pages, HOST_OSD_PAGE);
    host_pages_invalidate(g_pages);
}

void host_osd_hide(void)
{
    if (!g_text[0]) return;
    g_text[0] = '\0';
    host_pages_close(g_pages, HOST_OSD_PAGE);
}

void host_osd_poll(unsigned long now_ms)
{
    if (g_text[0] && g_ms && now_ms - g_since >= g_ms) host_osd_hide();
}

const char *host_osd_text(void) { return g_text; }
