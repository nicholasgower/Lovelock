/*
 * video_selftest.c - standalone HAL tests for src/recomp/video.c.
 *
 * Builds without the lifted game or runtime16.c: links video.c against small
 * trace stubs and drives the public video/port/memory-hook surface directly.
 * Covers EGA/VGA planar register operations (write modes, set/reset, rotate,
 * bit mask, logic op, map mask, read plane, latches, attribute/DAC palette,
 * CRTC offset), VGA mode 13h linear memory/palette, Tandy mode 09h, Hercules
 * ports/framebuffer, and CGA modes 4/5/6 bank layout and palette select.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include <stdio.h>
#include <string.h>

static int g_failures;
static int g_checks;

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }
const char *runtime_current_fn(void) { return ""; }
static uint8_t g_selftest_low[0x500];
int lowmem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    (void)cpu;
    if (addr < sizeof g_selftest_low) { *out = g_selftest_low[addr]; return 1; }
    return 0;
}
int lowmem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    (void)cpu;
    if (addr < sizeof g_selftest_low) { g_selftest_low[addr] = val; return 1; }
    return 0;
}

static CPU g_cpu;
static uint8_t g_mem[MEM_SIZE];
static uint8_t g_rgb[1024 * 1024 * 3];

static void check(const char *what, int cond, int line)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(cond) check(#cond, (cond) != 0, __LINE__)

static void reset_video(void)
{
    memset(g_mem, 0, sizeof g_mem);
    memset(&g_cpu, 0, sizeof g_cpu);
    g_cpu.mem = g_mem;
    video_init();
}

static void out8(uint16_t port, uint8_t val)
{
    video_port_out8(&g_cpu, port, val);
}
static uint8_t in8(uint16_t port)
{
    return video_port_in8(&g_cpu, port);
}
static void gc_write(uint8_t idx, uint8_t val)
{
    out8(0x3CE, idx);
    out8(0x3CF, val);
}
static void seq_write(uint8_t idx, uint8_t val)
{
    out8(0x3C4, idx);
    out8(0x3C5, val);
}
static void vram_write(uint32_t off, uint8_t val)
{
    recomp_mem_write8(&g_cpu, 0xA0000u + off, val);
}
static uint8_t vram_read(uint32_t off)
{
    uint8_t v = 0xEE;
    recomp_mem_read8(&g_cpu, 0xA0000u + off, &v);
    return v;
}
static void render(void)
{
    int w, h;
    video_get_size(&w, &h);
    CHECK(w > 0 && h > 0);
    video_render_rgb(&g_cpu, g_rgb);
}
static void px(int x, int y, int *r, int *g, int *b)
{
    int w, h;
    video_get_size(&w, &h);
    CHECK(x >= 0 && x < w && y >= 0 && y < h);
    size_t k = ((size_t)y * (size_t)w + (size_t)x) * 3;
    *r = g_rgb[k + 0]; *g = g_rgb[k + 1]; *b = g_rgb[k + 2];
}
static int px_is(int x, int y, int r, int g, int b)
{
    int rr, gg, bb;
    px(x, y, &rr, &gg, &bb);
    return rr == r && gg == g && bb == b;
}
static void size_is(int w, int h)
{
    int gw = 0, gh = 0;
    video_get_size(&gw, &gh);
    CHECK(gw == w && gh == h);
}

static void test_planar_mode10(void)
{
    reset_video();
    video_set_mode(0x10);
    CHECK(video_get_mode() == 0x10);
    size_is(640, 350);

    /* write mode 0, map mask 0x0F: all planes get 0xFF -> colour 15 white */
    seq_write(2, 0x0F);
    gc_write(5, 0);
    vram_write(0, 0xFF);
    render();
    CHECK(px_is(0, 0, 255, 255, 255));
    CHECK(px_is(7, 0, 255, 255, 255));

    /* map mask selects planes: plane 0 only -> colour 1 (blue) */
    seq_write(2, 0x01);
    vram_write(1, 0x80);            /* x=8..15, bit7 set -> x=8 */
    render();
    CHECK(px_is(8, 0, 0, 0, 170));
    CHECK(px_is(9, 0, 0, 0, 0));

    /* set/reset: GC1 enables plane 1, GC0 sets it; source 0 leaves others */
    seq_write(2, 0x0F);
    gc_write(1, 0x02);
    gc_write(0, 0x02);
    gc_write(5, 0);
    vram_write(2, 0x00);            /* plane1=0xFF, others 0 -> colour 2 green */
    render();
    CHECK(px_is(16, 0, 0, 170, 0));
    gc_write(1, 0);
    gc_write(0, 0);

    /* write mode 2: low 4 bits expand to 4 planes -> colour 5 magenta */
    gc_write(5, 2);
    vram_write(3, 0x05);
    render();
    CHECK(px_is(24, 0, 170, 0, 170));
    CHECK(px_is(31, 0, 170, 0, 170));

    /* latches loaded by read; write mode 1 copies latches to another offset */
    gc_write(5, 1);
    seq_write(2, 0x0F);
    gc_write(4, 0);
    (void)vram_read(3);             /* load latches from offset 3 */
    vram_write(4, 0x00);            /* copy latches -> same colour 5 */
    gc_write(5, 0);
    gc_write(4, 0);
    seq_write(2, 0x01);
    CHECK(vram_read(4) == 0xFF);
    seq_write(2, 0x04);
    CHECK(vram_read(4) == 0xFF);
    seq_write(2, 0x0F);
    render();
    CHECK(px_is(32, 0, 170, 0, 170));

    /* data rotate right by 1: 0x01 -> 0x80 in plane 0 at offset 5 */
    gc_write(5, 0);
    gc_write(3, 0x01);              /* rotate 1, replace */
    seq_write(2, 0x01);
    vram_write(5, 0x01);
    gc_write(3, 0);
    CHECK(vram_read(5) == 0x80);
    render();
    CHECK(px_is(40, 0, 0, 0, 170));
    CHECK(px_is(41, 0, 0, 0, 0));

    /* bit mask merges with latches: old byte 0x80, mask 0xF0, write 0xFF */
    seq_write(2, 0x01);
    (void)vram_read(6);             /* latch byte = 0 at offset 6 */
    gc_write(8, 0xF0);
    vram_write(6, 0xFF);
    gc_write(8, 0xFF);
    CHECK(vram_read(6) == 0xF0);

    /* logic op XOR/OR/AND in GC3 bits 4:3 */
    gc_write(5, 0);
    seq_write(2, 0x02);
    gc_write(3, 0x08);              /* replace */
    (void)vram_read(7);
    vram_write(7, 0x0F);
    gc_write(3, 0x18);              /* XOR with latches (latches 0x0F) */
    (void)vram_read(7);             /* latch = 0x0F */
    vram_write(7, 0x0F);            /* 0x0F ^ 0x0F = 0 */
    CHECK(vram_read(7) == 0x00);
    gc_write(3, 0x00);
    CHECK(vram_read(7) == 0x00);

    /* CRTC offset/start address affects planar fetch */
    reset_video();
    video_set_mode(0x10);
    seq_write(2, 0x0F);
    render();                       /* background is colour 0 = black */
    vram_write(0, 0xFF);            /* row 0 byte 0 white */
    render();
    CHECK(px_is(0, 0, 255, 255, 255));
    out8(0x3D4, 0x0C); out8(0x3D5, 0x00);
    out8(0x3D4, 0x0D); out8(0x3D5, 0x50); /* start at 80 bytes = row 1 */
    out8(0x3D4, 0x13); out8(0x3D5, 40);   /* CRTC offset 40 -> 80 bytes */
    vram_write(80, 0xFF);           /* row 1 byte 0 */
    render();
    CHECK(px_is(0, 0, 255, 255, 255)); /* row 1 scrolled to screen row 0 */
    out8(0x3D4, 0x0C); out8(0x3D5, 0x00);
    out8(0x3D4, 0x0D); out8(0x3D5, 0x00);

    /* attribute controller palette and DAC entries */
    reset_video();
    video_set_mode(0x10);
    out8(0x3C0, 0x00); out8(0x3C0, 0x09); /* colour 0 -> DAC index 9 */
    render();
    CHECK(px_is(0, 0, 85, 85, 255)); /* EGA light blue: 21,21,63 */
    out8(0x3C8, 0x09);
    out8(0x3C9, 0x3F); out8(0x3C9, 0x00); out8(0x3C9, 0x00);
    render();
    CHECK(px_is(0, 0, 255, 0, 0));
    CHECK(in8(0x3CF) == 0xFF || in8(0x3CF) == 0x00); /* readable GC reg */
}

static void test_planar_lores_and_mono(void)
{
    reset_video();
    video_set_mode(0x0D);
    CHECK(video_get_mode() == 0x0D);
    size_is(320, 200);
    seq_write(2, 0x0F);
    gc_write(5, 0);
    vram_write(40 + 2, 0x80);       /* y=1, byte col 2, bit7 -> x=16 */
    render();
    CHECK(px_is(16, 1, 255, 255, 255));
    CHECK(px_is(17, 1, 0, 0, 0));

    reset_video();
    video_set_mode(0x0E);
    size_is(640, 200);
    seq_write(2, 0x0F);
    vram_write(80 + 3, 0x40);       /* y=1, byte col 3, bit6 -> x=25 */
    render();
    CHECK(px_is(25, 1, 255, 255, 255));

    /* mono EGA mode 0F: game writes the same byte to all planes -> 0/15 */
    reset_video();
    video_set_mode(0x0F);
    CHECK(video_get_mode() == 0x0F);
    size_is(640, 350);
    seq_write(2, 0x0F);
    gc_write(5, 0);
    gc_write(1, 0);
    vram_write(0, 0xAA);
    render();
    CHECK(px_is(0, 0, 255, 255, 255));
    CHECK(px_is(1, 0, 0, 0, 0));
    CHECK(px_is(2, 0, 255, 255, 255));

    /* mono VGA/MCGA mode 11: same planar layout, 640x480 */
    reset_video();
    video_set_mode(0x11);
    CHECK(video_get_mode() == 0x11);
    size_is(640, 480);
    seq_write(2, 0x0F);
    gc_write(5, 0);
    gc_write(1, 0);
    vram_write((480 - 1) * 80 + 1, 0x40); /* x=9, y=479 */
    render();
    CHECK(px_is(9, 479, 255, 255, 255));
    CHECK(px_is(8, 479, 0, 0, 0));

    /* VGA colour mode 12: planar 16-colour, write mode 2 */
    reset_video();
    video_set_mode(0x12);
    CHECK(video_get_mode() == 0x12);
    size_is(640, 480);
    gc_write(5, 2);
    seq_write(2, 0x0F);
    vram_write(0, 4);               /* colour 4 = red (fills all 8 pixels) */
    render();
    CHECK(px_is(0, 0, 170, 0, 0));
    CHECK(px_is(7, 0, 170, 0, 0));
}

static void test_virtual_canvas_migration(void)
{
    reset_video();
    video_set_mode(0x10);
    /* Paint a recognizable desktop: light-cyan header rows 0..17, light-gray
       workspace rows 18..349, and a white marker block at x=8..15, y=20. */
    seq_write(2, 0x0F);
    gc_write(5, 2);
    gc_write(1, 0);
    gc_write(0, 0);
    gc_write(3, 0);
    gc_write(8, 0xFF);
    for (int y = 0; y < 350; y++)
        for (int bx = 0; bx < 80; bx++)
            vram_write((uint32_t)y * 80u + (uint32_t)bx, y < 18 ? 11 : 7);
    vram_write(20u * 80u + 1u, 15);
    render();
    CHECK(px_is(10, 20, 255, 255, 255));

    /* Grow to 960x525: old content keeps its position, new right/bottom is
       filled with header cyan above row 18 and workspace gray below. */
    video_set_custom_size(960, 525, 120);
    size_is(960, 525);
    render();
    CHECK(px_is(10, 20, 255, 255, 255));
    CHECK(px_is(500, 20, 170, 170, 170));
    CHECK(px_is(700, 5, 85, 255, 255));
    CHECK(px_is(700, 17, 85, 255, 255));
    CHECK(px_is(700, 18, 170, 170, 170));
    CHECK(px_is(700, 300, 170, 170, 170));
    CHECK(px_is(500, 450, 170, 170, 170));
    CHECK(px_is(959, 524, 170, 170, 170));

    /* Shrink back to native: old top-left content is preserved. */
    video_set_custom_size(640, 350, 80);
    size_is(640, 350);
    render();
    CHECK(px_is(10, 20, 255, 255, 255));
    CHECK(px_is(0, 0, 85, 255, 255));
    CHECK(px_is(600, 300, 170, 170, 170));
}

static void test_vga_mode13(void)
{
    reset_video();
    video_set_mode(0x13);
    CHECK(video_get_mode() == 0x13);
    size_is(320, 200);
    g_mem[0xA0000 + 0] = 5;
    g_mem[0xA0000 + 199 * 320 + 319] = 15;
    render();
    CHECK(px_is(0, 0, 170, 0, 170));
    CHECK(px_is(319, 199, 255, 255, 255));
    CHECK(px_is(1, 1, 0, 0, 0));
    /* DAC writes apply directly to mode 13 pixel values */
    out8(0x3C8, 7);
    out8(0x3C9, 0x3F); out8(0x3C9, 0x3F); out8(0x3C9, 0x00);
    g_mem[0xA0000 + 320 + 10] = 7;
    render();
    CHECK(px_is(10, 1, 255, 255, 0));
    /* DAC readback */
    out8(0x3C7, 7);
    CHECK(in8(0x3C9) == 0x3F);
    CHECK(in8(0x3C9) == 0x3F);
    CHECK(in8(0x3C9) == 0x00);
}

static void test_tandy(void)
{
    reset_video();
    video_set_mode(0x09);
    CHECK(video_get_mode() == 0x09);
    size_is(320, 200);
    /* packed 4bpp, four 8K banks: row y at (y&3)*0x2000 + (y>>2)*160 */
    g_mem[0xB8000 + 0x0000 + 0] = 0x1F;   /* y=0: x0=1 blue, x1=15 white */
    g_mem[0xB8000 + 0x00A0 + 0] = 0x42;   /* y=4: x0=4 red, x1=2 green */
    g_mem[0xB8000 + 0x2000 + 0] = 0x21;   /* y=1: x0=2 green, x1=1 blue */
    /* last pixel pair of last row: y=199 -> 3*0x2000 + 49*0xA0 = 0x7EA0 */
    g_mem[0xB8000 + 0x7EA0 + 159] = 0xE3; /* x318=14 yellow, x319=3 cyan */
    render();
    CHECK(px_is(0, 0, 0, 0, 170));
    CHECK(px_is(1, 0, 255, 255, 255));
    CHECK(px_is(0, 4, 170, 0, 0));
    CHECK(px_is(1, 4, 0, 170, 0));
    CHECK(px_is(0, 1, 0, 170, 0));
    CHECK(px_is(318, 199, 255, 255, 85));
    CHECK(px_is(319, 199, 0, 170, 170));
    CHECK(px_is(2, 0, 0, 0, 0));
}

static void test_hercules(void)
{
    reset_video();
    /* game sequence: 3BF=1 graphics, 3B8=02 setup, CRTC via 3B4/3B5,
     * 3B8=0A enable display */
    out8(0x3BF, 0x01);
    out8(0x3B8, 0x02);
    static const uint8_t regs[12] = { 0x35,0x2D,0x2E,0x07,0x5B,0x02,
                                      0x57,0x57,0x02,0x03,0x00,0x00 };
    for (int i = 0; i < 12; i++) {
        out8(0x3B4, (uint8_t)i);
        out8(0x3B5, regs[i]);
    }
    out8(0x3B8, 0x0A);
    size_is(720, 348);
    CHECK(in8(0x3BF) == 0x01);
    CHECK(in8(0x3B8) == 0x0A);
    out8(0x3B4, 0x05);
    CHECK(in8(0x3B5) == 0x02);
    /* 720x348 1bpp, four 8K banks at B000:0000, row stride 90 */
    g_mem[0xB0000 + 0x0000 + 0] = 0x80;   /* (0,0) */
    g_mem[0xB0000 + 0x0000 + 89] = 0x01;  /* (719,0) */
    g_mem[0xB0000 + 0x2000 + 0] = 0x40;   /* (1,1) */
    g_mem[0xB0000 + 0x005A + 0] = 0x80;   /* (0,4): bank 0, offset 90 */
    g_mem[0xB0000 + 0x7E3C + 89] = 0x01;  /* (719,347) */
    render();
    CHECK(px_is(0, 0, 255, 255, 255));
    CHECK(px_is(719, 0, 255, 255, 255));
    CHECK(px_is(1, 1, 255, 255, 255));
    CHECK(px_is(0, 4, 255, 255, 255));
    CHECK(px_is(719, 347, 255, 255, 255));
    CHECK(px_is(2, 0, 0, 0, 0));
    CHECK(px_is(0, 1, 0, 0, 0));
    /* status port toggles retrace bits */
    uint8_t a = in8(0x3BA), b = in8(0x3BA);
    CHECK(a != b);
}

static void test_cga(void)
{
    reset_video();
    video_set_mode(0x04);
    CHECK(video_get_mode() == 0x04);
    size_is(320, 200);
    g_mem[0xB8000 + 0] = 0x1B;      /* 2bpp pairs: 00,01,10,11 */
    g_mem[0xB8000 + 0x2000 + 0] = 0x3F; /* odd row bank at B800:2000 */
    render();
    CHECK(px_is(0, 0, 0, 0, 0));
    CHECK(px_is(1, 0, 0, 170, 0));
    CHECK(px_is(2, 0, 170, 0, 0));
    CHECK(px_is(3, 0, 170, 85, 0));
    /* palette 1 normal: black/cyan/magenta/lightgray */
    out8(0x3D9, 0x20);
    render();
    CHECK(px_is(1, 0, 0, 170, 170));
    CHECK(px_is(2, 0, 170, 0, 170));
    CHECK(px_is(3, 0, 170, 170, 170));
    /* palette 0 bright: black/lightgreen/lightred/yellow */
    out8(0x3D9, 0x10);
    render();
    CHECK(px_is(1, 0, 85, 255, 85));
    CHECK(px_is(2, 0, 255, 85, 85));
    CHECK(px_is(3, 0, 255, 255, 85));
    CHECK(px_is(0, 1, 0, 0, 0));
    CHECK(px_is(3, 1, 255, 255, 85));

    reset_video();
    video_set_mode(0x06);
    CHECK(video_get_mode() == 0x06);
    size_is(640, 200);
    g_mem[0xB8000 + 0] = 0x80;      /* (0,0) */
    g_mem[0xB8000 + 79] = 0x01;     /* (639,0) */
    g_mem[0xB8000 + 0x2000 + 0] = 0x40; /* (1,1) */
    render();
    CHECK(px_is(0, 0, 255, 255, 255));
    CHECK(px_is(639, 0, 255, 255, 255));
    CHECK(px_is(1, 1, 255, 255, 255));
    CHECK(px_is(2, 0, 0, 0, 0));
}

/* video_write_index() must be the exact inverse of video_read_indices() in
 * every graphics layout, touch only the requested pixel, and clip. */
static void test_index_access(void)
{
    static const struct { uint8_t mode; int w, h; uint8_t max; } modes[] = {
        { 0x10, 640, 350, 15 }, { 0x0D, 320, 200, 15 }, { 0x12, 640, 480, 15 },
        { 0x13, 320, 200, 255 }, { 0x09, 320, 200, 15 }, { 0x04, 320, 200, 3 },
        { 0x06, 640, 200, 1 },
    };
    static uint8_t before[640 * 480], after[640 * 480];
    for (size_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
        int w = modes[m].w, h = modes[m].h, bad = 0;
        size_t n = (size_t)w * (size_t)h;
        reset_video();
        video_set_mode(modes[m].mode);
        size_is(w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                video_write_index(&g_cpu, x, y,
                                  (uint8_t)((x * 7 + y * 13) & modes[m].max));
        video_read_indices(&g_cpu, before);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                bad += before[(size_t)y * (size_t)w + (size_t)x] !=
                       ((x * 7 + y * 13) & modes[m].max);
        CHECK(bad == 0);
        size_t k = (size_t)101 * (size_t)w + 203;
        video_write_index(&g_cpu, 203, 101, (uint8_t)(before[k] ^ modes[m].max));
        video_write_index(&g_cpu, -1, 0, 1);
        video_write_index(&g_cpu, w, 0, 1);
        video_write_index(&g_cpu, 0, h, 1);
        video_read_indices(&g_cpu, after);
        CHECK(after[k] == (before[k] ^ modes[m].max));
        after[k] = before[k];
        CHECK(memcmp(before, after, n) == 0);
    }
}

int main(void)
{
    test_planar_mode10();
    test_planar_lores_and_mono();
    test_virtual_canvas_migration();
    test_vga_mode13();
    test_tandy();
    test_hercules();
    test_cga();
    test_index_access();
    if (g_failures) {
        printf("video_selftest: %d failures / %d checks\n", g_failures, g_checks);
        return 1;
    }
    printf("video_selftest: ok, %d checks\n", g_checks);
    return 0;
}
