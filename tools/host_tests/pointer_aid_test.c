/*
 * pointer_aid_test.c - ring and larger pointer over the frame (issue #50).
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/pointer_aid.c src/recomp/host/host_present.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 */
#include "host_test.h"
#include "recomp/host/pointer_aid.h"

#define DG 0x51690u
#define SHAPE 0x61000u
#define MEM 0x100000u

static uint8_t *g_mem;

static void w16(uint32_t at, unsigned v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}

/* An 8x4 pointer: pixel (x,y) has colour x+y, and row 3 is clear. */
static void guest(int x, int y)
{
    memset(g_mem, 0, MEM);
    w16(DG + 0xCF62, (unsigned)x);
    w16(DG + 0xCF64, (unsigned)y);
    g_mem[DG + 0x8571] = 1;
    w16(DG + 0x8FA2, SHAPE >> 4);
    w16(DG + 0x8FA4, 0x100);
    w16(DG + 0x8FA6, SHAPE >> 4);
    uint32_t mask = SHAPE, img = SHAPE + 0x100;
    w16(mask, 8); w16(mask + 2, 4);
    w16(img, 8);  w16(img + 2, 4);
    g_mem[mask + 4 + 3] = 0xFF;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 8; c++)
            for (int p = 0; p < 4; p++)
                if ((r + c) >> (3 - p) & 1)
                    g_mem[img + 4 + r * 4 + p] |= (uint8_t)(0x80 >> c);
}

static void read_cases(void)
{
    GuestCursor c;
    guest(100, 50);
    uint8_t *copy = (uint8_t *)malloc(MEM);
    if (!copy) exit(2);
    memcpy(copy, g_mem, MEM);
    CHECK(guest_cursor_read(g_mem, MEM, 1, &c));
    CHECK(!memcmp(copy, g_mem, MEM));
    free(copy);
    CHECK(c.visible && c.x == 100 && c.y == 50 && c.w == 8 && c.h == 4);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++)
            CHECK(c.px[y * GUEST_CURSOR_MAX + x] ==
                  (y == 3 ? GUEST_CURSOR_CLEAR : x + y));

    CHECK(guest_cursor_read(g_mem, MEM, 0, &c) && c.w == 0);    /* other mode */
    w16(DG + 0x8FAF, 1);
    CHECK(guest_cursor_read(g_mem, MEM, 1, &c) && c.w == 0);    /* drawn elsewhere */
    guest(1, 1);
    w16(SHAPE, 4000);
    CHECK(guest_cursor_read(g_mem, MEM, 1, &c) && c.w == 0);    /* not a shape */
    guest(1, 1);
    w16(DG + 0x8FA6, 0x9FFF);
    CHECK(guest_cursor_read(g_mem, MEM, 1, &c) && c.w == 0);    /* past the end */
    g_mem[DG + 0x8571] = 0;
    CHECK(!guest_cursor_read(g_mem, MEM, 1, &c));
    g_mem[DG + 0x8571] = 0xFF;                              /* hidden twice */
    CHECK(!guest_cursor_read(g_mem, MEM, 1, &c));
    CHECK(!guest_cursor_read(g_mem, 1000, 1, &c));
    CHECK(!guest_cursor_read(NULL, 0, 1, &c));
}

static const uint8_t *at(const uint8_t *rgb, int w, int x, int y)
{
    return rgb + ((size_t)y * w + x) * 3;
}

/* Ring centre and enlarged pixels sit on the game's hot spot at every size. */
static void geometry_cases(void)
{
    static const struct { int cw, ch, fw, fh, full; } v[] = {
        { 640, 350, 640, 350, 0 }, { 1280, 700, 640, 350, 0 },
        { 1920, 1080, 640, 350, 1 }, { 3840, 2160, 640, 350, 1 },
        { 960, 600, 960, 600, 0 }, { 1285, 703, 640, 350, 0 },
        { 480, 300, 640, 350, 0 }, { 1080, 1920, 640, 350, 1 },
    };
    static const struct { int x, y; } pos[] = { { 0, 0 }, { 317, 171 }, { 635, 345 } };
    uint8_t pal[48];
    for (int i = 0; i < 48; i++) pal[i] = (uint8_t)(i * 5);
    HostPresentConfig cfg = { 0 };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
        for (int k = 0; k < 3; k++)
            for (int size = 0; size < 3; size++) {
                HostPresentView view = { v[i].cw, v[i].ch, v[i].fw, v[i].fh,
                                         640, 350, v[i].full };
                GuestCursor c;
                PointerAid a = { 0 };
                PointerAidConfig ac = { 1, size };
                HostPresentRect r, hot, g = { pos[k].x, pos[k].y, 1, 1 };
                guest(pos[k].x, pos[k].y);
                guest_cursor_read(g_mem, MEM, 1, &c);
                CHECK(pointer_aid_update(&a, &ac, &c, pal, &cfg, &view));
                CHECK(host_present_rect(&cfg, &view, &r) &&
                      host_present_unmap(&cfg, &view, &g, &hot));
                size_t n = (size_t)view.client_w * view.client_h * 3;
                uint8_t *rgb = (uint8_t *)malloc(n);
                if (!rgb) exit(2);
                memset(rgb, 0x80, n);
                pointer_aid_composite_rgb24(&a, rgb, view.client_w, view.client_h);
                /* Left of the hot spot: black, white, black.  Inside: untouched. */
                int blacks = 0, whites = 0, first = -1, last = -1;
                for (int x = 0; x < a.img.w; x++) {
                    uint32_t p = a.img.px[(size_t)(hot.y - a.y) * a.img.w + x];
                    if (a.x + x >= hot.x) break;
                    if (p >> 24 < 200) continue;
                    if (first < 0) first = x;
                    last = x;
                    if ((p & 0xFF) < 100) blacks++;
                    if ((p & 0xFF) > 200) whites++;
                }
                CHECKF(blacks >= 2 && whites >= 1, "view %d: ring %d/%d", (int)i,
                       blacks, whites);
                CHECKF(first >= 0 && hot.x - (a.x + last) >= 7,
                       "view %d: ring too tight", (int)i);
                /* The enlarged pointer starts on the hot spot. */
                const uint8_t *o = at(rgb, view.client_w, hot.x, hot.y);
                CHECKF(size ? !memcmp(o, pal, 3) : o[0] == 0x80,
                       "view %d size %d at %d,%d: %02x", (int)i, size, hot.x, hot.y,
                       o[0]);
                if (size) {     /* and pixel (2,1), colour 3, has its place */
                    int px = hot.x + (int)(2.5 * (size + 1) * r.w / view.frame_w);
                    int py = hot.y + (int)(1.5 * (size + 1) * r.h / view.frame_h);
                    if (px < view.client_w && py < view.client_h)
                        CHECKF(!memcmp(at(rgb, view.client_w, px, py), pal + 9, 3),
                               "view %d size %d: pixel 2,1", (int)i, size);
                }
                free(rgb);
                pointer_aid_free(&a);
                CHECK(!a.img.px);
            }
}

static void state_cases(void)
{
    uint8_t pal[48] = { 0 };
    HostPresentConfig cfg = { 0 };
    HostPresentView view = { 1280, 700, 640, 350, 640, 350, 0 };
    GuestCursor c;
    PointerAid a = { 0 };
    PointerAidConfig off = { 0, 0 }, halo = { 1, 0 }, large = { 0, 1 };
    guest(100, 100);
    guest_cursor_read(g_mem, MEM, 1, &c);
    CHECK(!pointer_aid_update(&a, &off, &c, pal, &cfg, &view) && !a.img.px);
    CHECK(pointer_aid_update(&a, &halo, &c, pal, &cfg, &view));
    unsigned long f = a.frame;
    int x = a.x, y = a.y;
    c.x += 10;
    CHECK(pointer_aid_update(&a, &halo, &c, pal, &cfg, &view));
    CHECK(a.frame == f && a.x == x + 20 && a.y == y);       /* only moved */
    CHECK(pointer_aid_update(&a, &large, &c, pal, &cfg, &view) && a.frame != f);
    f = a.frame;
    pal[5] = 9;
    CHECK(pointer_aid_update(&a, &large, &c, pal, &cfg, &view) && a.frame != f);
    c.w = c.h = 0;                                          /* unknown shape */
    CHECK(!pointer_aid_update(&a, &large, &c, pal, &cfg, &view));
    CHECK(pointer_aid_update(&a, &halo, &c, pal, &cfg, &view));
    c.visible = 0;
    CHECK(!pointer_aid_update(&a, &halo, &c, pal, &cfg, &view));
    pointer_aid_free(&a);
}

int main(void)
{
    g_mem = (uint8_t *)malloc(MEM);
    if (!g_mem) return 2;
    read_cases();
    geometry_cases();
    state_cases();
    free(g_mem);
    return ht_finish("pointer_aid");
}
