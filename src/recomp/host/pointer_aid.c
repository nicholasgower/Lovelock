/* pointer_aid.c - ring and larger pointer.  See pointer_aid.h. */
#include "pointer_aid.h"

#include "host_math.h"
#include "recomp_symbols.h"

#include <string.h>

/* ---- the game's pointer (docs/GUEST_UI.md, "The software pointer") -------- */

#define DGROUP_LINEAR   (SIMEARTH_SYM_UI_WINDOW_STACK_SEGMENT * 16u)
#define CURSOR_X        0xCF62u     /* words: where the game has its pointer */
#define CURSOR_Y        0xCF64u
#define CURSOR_SHOWN    0x8571u     /* signed byte: above 0 while shown */
#define CURSOR_CUSTOM   0x8FAFu     /* word: the object under it draws it */
#define CURSOR_MASK     0x8FA0u     /* far pointers to the shape drawn last */
#define CURSOR_IMAGE    0x8FA4u
#define CONVENTIONAL    0xA0000u

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

static uint32_t rdptr(const uint8_t *m, uint32_t at)
{
    return rd16(m, at + 2) * 16u + rd16(m, at);
}

/* Both start with width and height as words.  The mask has one bit per pixel, 1
 * for "leave the screen"; the image has each row four times, plane 3 first. */
static int read_shape(const uint8_t *mem, GuestCursor *c)
{
    const uint8_t *d = mem + DGROUP_LINEAR;
    uint32_t mask = rdptr(d, CURSOR_MASK), image = rdptr(d, CURSOR_IMAGE);
    if (rd16(d, CURSOR_CUSTOM) || !mask || !image ||
        mask > CONVENTIONAL - 4 || image > CONVENTIONAL - 4) return 0;
    int w = rd16(mem, mask), h = rd16(mem, mask + 2);
    if (w < 1 || h < 1 || w > GUEST_CURSOR_MAX || h > GUEST_CURSOR_MAX ||
        rd16(mem, image) != w || rd16(mem, image + 2) != h) return 0;
    uint32_t stride = (uint32_t)(w + 7) / 8;
    mask += 4;
    image += 4;
    if (mask + stride * h > CONVENTIONAL ||
        image + stride * h * 4 > CONVENTIONAL) return 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t at = stride * (uint32_t)y + (uint32_t)x / 8;
            int bit = 7 - x % 8, v = 0;
            for (uint32_t p = 0; p < 4; p++)
                v = v << 1 | (mem[image + stride * (4u * (uint32_t)y + p) +
                                  (uint32_t)x / 8] >> bit & 1);
            if ((mem[mask + at] >> bit & 1) && !v) v = GUEST_CURSOR_CLEAR;
            c->px[y * GUEST_CURSOR_MAX + x] = (uint8_t)v;
        }
    c->w = w;
    c->h = h;
    return 1;
}

int guest_cursor_read(const uint8_t *mem, size_t size, int planar, GuestCursor *out)
{
    memset(out, 0, sizeof *out);
    if (!mem || size < CONVENTIONAL) return 0;
    const uint8_t *d = mem + DGROUP_LINEAR;
    out->x = (int16_t)rd16(d, CURSOR_X);
    out->y = (int16_t)rd16(d, CURSOR_Y);
    out->visible = (int8_t)d[CURSOR_SHOWN] > 0;
    if (out->visible && planar) (void)read_shape(mem, out);
    return out->visible;
}

/* ---- the image ----------------------------------------------------------- */

static uint32_t rgb_of(const uint8_t palette[48], int i)
{
    const uint8_t *c = palette + i * 3;
    return 0xFF000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
}

/* White between two black lines, so that it stands out on any colour. */
static void draw_ring(HwSurface *s, double cx, double cy, double radius, double line)
{
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            double off = host_sqrt(dx * dx + dy * dy) - radius;
            if (off < 0) off = -off;
            double outer = line * 1.5 + 0.5 - off, white = line * 0.5 + 0.5 - off;
            if (outer <= 0) continue;
            unsigned a = (unsigned)((outer > 1 ? 1 : outer) * 255 + 0.5);
            unsigned v = white <= 0 ? 0 :
                         (unsigned)((white > 1 ? 1 : white) * 255 + 0.5);
            s->px[(size_t)y * s->w + x] = a << 24 | v << 16 | v << 8 | v;
        }
}

int pointer_aid_update(PointerAid *a, const PointerAidConfig *cfg,
                       const GuestCursor *cur, const uint8_t palette[48],
                       const HostPresentConfig *present, const HostPresentView *view)
{
    HostPresentRect r, at, game = { cur->x, cur->y, 1, 1 };
    int large = cfg->size > 0 && cur->w > 0;
    if (!cur->visible || (!cfg->halo && !large) ||
        !host_present_rect(present, view, &r) ||
        !host_present_unmap(present, view, &game, &at)) return 0;

    double kx = (double)r.w / view->frame_w, ky = (double)r.h / view->frame_h;
    double k = kx < ky ? kx : ky;
    double radius = 13 * k < 10 ? 10 : 13 * k, line = k < 1.5 ? 1.5 : k;
    int pad = cfg->halo ? (int)(radius + line * 1.5) + 2 : 0;
    a->x = at.x - pad;
    a->y = at.y - pad;

    if (a->img.px && a->cfg.halo == cfg->halo && a->cfg.size == cfg->size &&
        a->rect.w == r.w && a->rect.h == r.h && a->frame_w == view->frame_w &&
        a->frame_h == view->frame_h && a->cur.w == cur->w && a->cur.h == cur->h &&
        !memcmp(a->cur.px, cur->px, sizeof cur->px) &&
        !memcmp(a->palette, palette, sizeof a->palette))
        return 1;

    int zoom = cfg->size + 1;
    int cw = large ? (int)(cur->w * zoom * kx + 0.999) : 0;
    int ch = large ? (int)(cur->h * zoom * ky + 0.999) : 0;
    int w = pad + (cw > pad + 1 ? cw : pad + 1), h = pad + (ch > pad + 1 ? ch : pad + 1);
    if (hw_surface_resize(&a->img, w, h) != 0) return 0;
    hw_surface_clear(&a->img, 0);
    if (cfg->halo)
        draw_ring(&a->img, pad + 0.5, pad + 0.5, radius, line);
    for (int y = 0; y < ch; y++) {
        int sy = (int)((y + 0.5) / (zoom * ky));
        for (int x = 0; x < cw; x++) {
            int sx = (int)((x + 0.5) / (zoom * kx));
            if (sx >= cur->w || sy >= cur->h) continue;
            uint8_t v = cur->px[sy * GUEST_CURSOR_MAX + sx];
            if (v != GUEST_CURSOR_CLEAR)
                a->img.px[(size_t)(y + pad) * w + x + pad] = rgb_of(palette, v & 15);
        }
    }
    a->cfg = *cfg;
    a->cur = *cur;
    a->rect = r;
    a->frame_w = view->frame_w;
    a->frame_h = view->frame_h;
    memcpy(a->palette, palette, sizeof a->palette);
    a->frame++;
    return 1;
}

void pointer_aid_composite_rgb24(const PointerAid *a, uint8_t *rgb, int w, int h)
{
    for (int y = 0; y < a->img.h; y++) {
        int cy = a->y + y;
        if (cy < 0 || cy >= h) continue;
        for (int x = 0; x < a->img.w; x++) {
            int cx = a->x + x;
            if (cx < 0 || cx >= w) continue;
            uint32_t p = a->img.px[(size_t)y * a->img.w + x];
            unsigned al = p >> 24, ia = 255 - al;
            uint8_t *o = rgb + ((size_t)cy * w + cx) * 3;
            if (!al) continue;
            o[0] = (uint8_t)(((p >> 16 & 0xFF) * al + o[0] * ia + 127) / 255);
            o[1] = (uint8_t)(((p >> 8 & 0xFF) * al + o[1] * ia + 127) / 255);
            o[2] = (uint8_t)(((p & 0xFF) * al + o[2] * ia + 127) / 255);
        }
    }
}

void pointer_aid_free(PointerAid *a)
{
    hw_surface_free(&a->img);
    memset(a, 0, sizeof *a);
}
