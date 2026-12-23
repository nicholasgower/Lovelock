/*
 * layout_audit.h - does everything on the open pages fit and can it be read?
 *
 * layout_check(pages, "state") draws the pages as they are now in every look a
 * player can choose, at the smallest supported window and at 320x200, and
 * reports text that is cut off, outside its panel, on top of other text or too
 * close in color to what is behind it, and a modal page without a visible focus.
 * Every page needs it in its test, in each of its states; host_ui_test.py fails
 * for a page without one.  See docs/OVERLAY.md, "Accessibility".
 */
#ifndef LOVELOCK_LAYOUT_AUDIT_H
#define LOVELOCK_LAYOUT_AUDIT_H

#include "contrast.h"
#include "host_test.h"
#include "recomp/host/host_pages.h"
#include "recomp/host/host_text.h"
#include <stdlib.h>

#define LA_MAX 600

typedef struct LaText {
    HwRect r, clip;
    char text[80];
    int cut;
    double contrast;
    uint32_t color;
} LaText;

typedef struct LaState {
    LaText text[LA_MAX];
    int texts;
    HwRect scroll[8];
    int scrolls, sideways;
    HwRect strip;
    HwRect panel;
    int focus, focus_hidden;
} LaState;

static LaState la;
/* Text of the game or the player that a list may cut short, because the page also
 * shows it in full.  NULL-terminated parts of it, set by the test. */
static const char *const *la_data;

static int la_covers(HwRect a, HwRect b)
{
    HwRect i = hw_rect_intersect(a, b);
    return i.w == b.w && i.h == b.h;
}

static void la_event(void *user, const HwCtx *c, HwAuditKind kind, HwRect r,
                     const char *text, int bytes, int cut, uint32_t argb)
{
    (void)user;
    if (kind == HW_AUDIT_PAGE) {
        memset(&la, 0, sizeof la);
    } else if (kind == HW_AUDIT_PANEL) {
        int n = 0;
        for (int i = 0; i < la.texts; i++) {
            HwRect o = hw_rect_intersect(la.text[i].r, r);
            if (o.w <= 0 || o.h <= 0) la.text[n++] = la.text[i];
        }
        la.texts = n;
        la.panel = r;
    } else if (kind == HW_AUDIT_SCROLL && cut) {
        la.sideways = 1;
        la.strip = r;
    } else if (kind == HW_AUDIT_SCROLL) {
        if (la.scrolls < 8) la.scroll[la.scrolls++] = r;
    } else if (kind == HW_AUDIT_FOCUS) {
        HwRect v = hw_rect_intersect(r, c->clip);
        if (v.w > 0 && v.h > 0) la.focus++;
        if (!la_covers(c->clip, r)) la.focus_hidden++;
    } else if (la.texts < LA_MAX) {
        LaText *t = &la.text[la.texts++];
        HwRect v = hw_rect_intersect(r, c->clip);
        int s = c->view.scale;
        t->r = r;
        t->clip = c->clip;
        t->cut = cut;
        t->color = argb;
        t->contrast = 21;
        uint32_t color[16];
        int count[16], colors = 0;
        snprintf(t->text, sizeof t->text, "%.*s", bytes, text);
        for (int y = v.y; y < v.y + v.h; y++)
            for (int x = v.x; x < v.x + v.w; x++) {
                uint32_t p = c->surface->px[(size_t)(y * s) * (size_t)c->surface->w +
                                            (size_t)(x * s)];
                int k = 0;
                while (k < colors && color[k] != p) k++;
                if (k == 16) continue;
                if (k == colors) { color[colors++] = p; count[k] = 0; }
                count[k]++;
            }
        /* A row's border may touch both edges of a character cell. */
        for (int k = 0; k < colors; k++) {
            double ratio = contrast(argb, color[k]);
            if (v.h == r.h && count[k] * 4 > v.w * v.h && ratio < t->contrast) t->contrast = ratio;
        }
    }
}

/* Lines half scrolled out of a list are fine; the player can scroll. */
static int la_scrolls(const LaText *t)
{
    for (int i = 0; i < la.scrolls; i++)
        if (la.scroll[i].y <= t->clip.y + 1 &&
            la.scroll[i].y + la.scroll[i].h >= t->clip.y + t->clip.h - 1) return 1;
    return 0;
}

/* Letters that something drawn later has covered. */
static int la_covered(const HwSurface *s, int scale, const LaText *t)
{
    int n = 0, x = t->r.x;
    HwRect v = hw_rect_intersect(t->r, t->clip);
    if (v.w != t->r.w || v.h != t->r.h) return 0;
    for (const char *p = t->text; *p && x + HW_FONT_W <= v.x + v.w; x += HW_FONT_W) {
        if (hw_utf8_next(&p) == ' ') continue;
        int seen = 0;
        for (int y = v.y; y < v.y + v.h && !seen; y++)
            for (int i = 0; i < HW_FONT_W && !seen; i++)
                seen = s->px[(size_t)(y * scale) * (size_t)s->w +
                             (size_t)((x + i) * scale)] == t->color;
        n += !seen;
    }
    return n;
}

static void la_verify(const char *what, const char *look, int w, int h, double least)
{
    for (int i = 0; i < la.texts; i++) {
        const LaText *t = &la.text[i];
        HwRect v = hw_rect_intersect(t->r, t->clip);
        int gone = v.w <= 0 || v.h <= 0, scrolls = la_scrolls(t);
        /* A path or another long value of the player's may end in "...". */
        int data = strchr(t->text, '\\') || t->text[0] == '/' || strstr(t->text, " /");
        for (int k = 0; la_data && la_data[k]; k++)
            data |= strstr(t->text, la_data[k]) != NULL;
        if (scrolls && gone) continue;
        /* A tab strip that is too long keeps the active tab in the middle. */
        if (la.sideways && la_covers(la.strip, t->clip) && la_covers(t->clip, la.strip))
            continue;
        CHECKF(!t->cut || data, "%s, %s %dx%d: %d columns cut off \"%s\"", what,
               look, w, h, t->cut, t->text);
        CHECKF(scrolls ? v.w == t->r.w : la_covers(t->clip, t->r),
               "%s, %s %dx%d: \"%s\" is clipped", what, look, w, h, t->text);
        CHECKF(la_covers(la.panel, v), "%s, %s %dx%d: \"%s\" leaves its panel",
               what, look, w, h, t->text);
        CHECKF(gone || t->contrast >= least, "%s, %s %dx%d: contrast %.1f of \"%s\"",
               what, look, w, h, t->contrast, t->text);
        for (int k = 0; k < i; k++) {
            HwRect o = hw_rect_intersect(v, hw_rect_intersect(la.text[k].r,
                                                              la.text[k].clip));
            CHECKF(o.w <= 0 || o.h <= 0, "%s, %s %dx%d: \"%s\" is on \"%s\"", what,
                   look, w, h, t->text, la.text[k].text);
        }
    }
}

static void layout_check(HostPages *p, const char *what)
{
    static const struct { const char *look; int high, large, w, h; } c[] = {
        { "normal", 0, 0, 640, 350 },
        { "normal", 0, 0, 320, 200 },
        { "large", 0, 1, 640, 350 },
        { "high contrast", 1, 0, 640, 350 },
        { "large high contrast", 1, 1, 640, 350 },
    };
    const HwAudit audit = { NULL, la_event };
    const HwTheme *theme = p->theme;
    int x = p->last_x, y = p->last_y;
    int w = p->client_w, h = p->client_h, modal = host_pages_modal_open(p);
    HwSurface s = { 0 };
    /* The pseudo language is a third longer.  That must fit a normal window; for
     * smaller views the texts are as long as fits. */
    const char *only = getenv("LOVELOCK_LAYOUT_ONLY");
    size_t looks = only && !strcmp(only, "normal") ? 1 : sizeof c / sizeof c[0];
    for (size_t i = 0; i < looks; i++) {
        memset(&la, 0, sizeof la);
        host_pages_set_theme(p, hw_theme(c[i].high, c[i].large));
        host_pages_set_client(p, c[i].w, c[i].h);
        p->audit = &audit;
        CHECK(host_pages_render(p, &s) == 1);
        p->audit = NULL;
        for (int k = 0; k < la.texts; k++) {
            int n = la_covered(&s, host_pages_view(p).scale, &la.text[k]);
            CHECKF(!n, "%s, %s %dx%d: %d letters covered in \"%s\"", what, c[i].look,
                   c[i].w, c[i].h, n, la.text[k].text);
        }
        la_verify(what, c[i].look, c[i].w, c[i].h, c[i].high ? 7.0 : 4.5);
        CHECKF(!modal || la.focus > 0, "%s, %s %dx%d: no focus shown", what,
               c[i].look, c[i].w, c[i].h);
        CHECKF(!la.focus_hidden, "%s, %s %dx%d: the focus is partly hidden", what,
               c[i].look, c[i].w, c[i].h);
        const char *dir = getenv("LOVELOCK_LAYOUT_DUMP");
        if (dir && *dir) {
            static int shot;
            char name[400];
            snprintf(name, sizeof name, "%s/%03d_%d%d_%d.ppm", dir, shot++, c[i].high,
                     c[i].large, c[i].w);
            FILE *f = fopen(name, "wb");
            if (f) {
                fprintf(f, "P6\n# %s\n%d %d\n255\n", what, s.w, s.h);
                for (int k = 0; k < s.w * s.h; k++) {
                    unsigned a = s.px[k] >> 24;
                    for (int sh = 16; sh >= 0; sh -= 8)
                        fputc((int)((s.px[k] >> sh & 0xFF) * a / 255), f);
                }
                fclose(f);
            }
        }
    }
    /* The pseudo language has every text that goes through host_text(). */
    const char *lang = getenv("LOVELOCK_LAYOUT_ONLY"), *missing = host_text_missing();
    CHECKF(!missing || !lang || strcmp(lang, "normal"), "%s: not in the catalog: \"%s\"", what, missing ? missing : "");
    host_pages_set_theme(p, theme);
    host_pages_set_client(p, w, h);
    p->last_x = x;
    p->last_y = y;
    host_pages_update(p, &s);           /* leaves nothing to redraw */
    hw_surface_free(&s);
}

#endif /* LOVELOCK_LAYOUT_AUDIT_H */
