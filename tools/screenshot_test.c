/*
 * screenshot_test.c - game-free tests for src/recomp/host/png_write.c and
 * screenshot.c.  Built and driven by tools/screenshot_test.py, which decodes
 * the files written here with the Python standard library.
 *
 *   screenshot_test OUTDIR             run every check, write sample files
 *   screenshot_test --save-into DIR    try one save; exit 0 saved, 1 refused
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/host/png_write.h"
#include "recomp/host/screenshot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

static int g_failures, g_checks;

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }
const char *runtime_current_fn(void) { return ""; }
int lowmem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    (void)cpu; (void)addr; (void)out;
    return 0;
}
int lowmem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    (void)cpu; (void)addr; (void)val;
    return 0;
}

static void check(const char *what, int cond, int line)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(cond) check(#cond, (cond) != 0, __LINE__)

static CPU g_cpu;
static uint8_t g_mem[MEM_SIZE];
static const char *g_out;
static char g_path[1024], g_err[1024];

static uint32_t rnd(void)
{
    static uint32_t s = 12345;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

static uint8_t *read_file(const char *path, size_t *n)
{
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = (uint8_t *)malloc((size_t)len + 1);
    if (b) *n = fread(b, 1, (size_t)len, f);
    fclose(f);
    return b;
}

static int save(ScreenshotFormat fmt, time_t when, const uint8_t *rgb, int w, int h)
{
    g_path[0] = g_err[0] = '\0';
    return screenshot_save(g_out, fmt, when, rgb, w, h,
                           g_path, sizeof g_path, g_err, sizeof g_err);
}

/* Write NAME.png and NAME.raw for Python to decode and compare. */
static void encode_case(const char *name, const uint8_t *rgb, int w, int h)
{
    uint8_t *png = NULL;
    size_t n = 0;
    char path[1024];
    CHECK(png_encode_rgb(rgb, w, h, &png, &n) == 0 && png && n > 57);
    snprintf(path, sizeof path, "%s/enc_%s_%dx%d.png", g_out, name, w, h);
    FILE *f = fopen(path, "wb");
    CHECK(f && png && fwrite(png, 1, n, f) == n);
    if (f) fclose(f);
    snprintf(path, sizeof path, "%s/enc_%s_%dx%d.raw", g_out, name, w, h);
    f = fopen(path, "wb");
    size_t raw = (size_t)w * (size_t)h * 3;
    CHECK(f && fwrite(rgb, 1, raw, f) == raw);
    if (f) fclose(f);
    free(png);
}

static void test_encoder(void)
{
    static uint8_t buf[2040 * 650 * 3];
    uint8_t *png = (uint8_t *)1;
    size_t n = 0;
    CHECK(png_encode_rgb(NULL, 1, 1, &png, &n) == -1);
    CHECK(png_encode_rgb(buf, 0, 1, &png, &n) == -1);
    CHECK(png_encode_rgb(buf, 1, -1, &png, &n) == -1);
    CHECK(png_encode_rgb(buf, PNG_WRITE_MAX_DIM + 1, 1, &png, &n) == -1);

    encode_case("flat", buf, 2040, 650);    /* largest virtual canvas */
    encode_case("flat", buf, 1, 1);
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(rnd() >> 11);
    encode_case("noise", buf, 640, 350);    /* incompressible: size bound */
    encode_case("noise", buf, 1, 7);
    encode_case("noise", buf, 7, 1);
    memset(buf, 0xFF, sizeof buf);          /* 9-bit literals */
    encode_case("white", buf, 641, 3);
    /* Noise repeated far apart: matches at and beyond the 32 KiB window. */
    for (int gap = 32764; gap <= 32772; gap += 4) {
        size_t len = 3 * 33000;
        memset(buf, 0, len);
        for (int i = 0; i < 300; i++)
            buf[i] = buf[gap + i] = (uint8_t)(rnd() >> 9);
        char name[32];
        snprintf(name, sizeof name, "gap%d", gap);
        encode_case(name, buf, 3000, 11);
    }
}

static void out8(uint16_t port, uint8_t val) { video_port_out8(&g_cpu, port, val); }

/* Save the frame of one display mode as PNG and BMP; the BMP must equal what
 * video_snapshot() writes, and Python compares PNG and BMP pixels. */
static void frame_case(const char *name, int colours, int ew, int eh, int seq)
{
    int w = 0, h = 0;
    video_get_size(&w, &h);
    CHECK(w == ew && h == eh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            video_write_index(&g_cpu, x, y, (uint8_t)
                (((x / 9 + y / 5) ^ ((x * y) >> 7)) % colours));
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3);
    if (!rgb) { CHECK(0); return; }
    video_render_rgb(&g_cpu, rgb);
    int varied = 0;
    for (size_t i = 3; i < (size_t)w * (size_t)h * 3 && !varied; i++)
        varied = rgb[i] != rgb[i % 3];
    CHECK(varied);

    time_t when = (time_t)1700000000 + seq * 60;
    CHECK(save(SCREENSHOT_PNG, when, rgb, w, h) == 0);
    char png[1024], bmp[1024], snap[1024];
    snprintf(png, sizeof png, "%s", g_path);
    CHECK(save(SCREENSHOT_BMP, when, rgb, w, h) == 0);
    snprintf(bmp, sizeof bmp, "%s", g_path);
    snprintf(snap, sizeof snap, "%s/snapshot_%s.bmp", g_out, name);
    video_snapshot(&g_cpu, snap);
    size_t a = 0, b = 0;
    uint8_t *pa = read_file(bmp, &a), *pb = read_file(snap, &b);
    CHECK(pa && pb && a == b && memcmp(pa, pb, a) == 0);
    free(pa);
    free(pb);
    printf("FRAME %s %d %d %s %s\n", name, w, h, png, snap);
    free(rgb);
}

static void test_modes(void)
{
    static const struct { const char *name; int mode, colours, w, h; } modes[] = {
        { "E", 0x10, 16, 640, 350 }, { "V", 0x12, 16, 640, 480 },
        { "e_lores", 0x0D, 16, 320, 200 }, { "M", 0x0F, 16, 640, 350 },
        { "m_mono", 0x11, 16, 640, 480 }, { "T", 0x09, 16, 320, 200 },
        { "2", 0x13, 256, 320, 200 }, { "cga4", 0x04, 4, 320, 200 },
        { "cga6", 0x06, 2, 640, 200 },
    };
    g_cpu.mem = g_mem;
    int seq = 0;
    for (; seq < (int)(sizeof modes / sizeof modes[0]); seq++) {
        memset(g_mem, 0, sizeof g_mem);
        video_init();
        video_set_mode((uint8_t)modes[seq].mode);
        frame_case(modes[seq].name, modes[seq].colours,
                   modes[seq].w, modes[seq].h, seq);
    }
    memset(g_mem, 0, sizeof g_mem);
    video_init();
    out8(0x3BF, 0x01);
    out8(0x3B8, 0x02);
    static const uint8_t regs[12] = { 0x35, 0x2D, 0x2E, 0x07, 0x5B, 0x02,
                                      0x57, 0x57, 0x02, 0x03, 0x00, 0x00 };
    for (int i = 0; i < 12; i++) {
        out8(0x3B4, (uint8_t)i);
        out8(0x3B5, regs[i]);
    }
    out8(0x3B8, 0x0A);
    frame_case("H", 2, 720, 348, seq);
}

static void test_names(void)
{
    uint8_t rgb[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    time_t when = (time_t)1600000000;
    char want[1024], stamp[32], first[1024];
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", localtime(&when));

    CHECK(save(SCREENSHOT_PNG, when, rgb, 2, 2) == 0);
    snprintf(want, sizeof want, "%s/screenshot_%s.png", g_out, stamp);
    CHECK(strcmp(g_path, want) == 0);
    snprintf(first, sizeof first, "%s", g_path);
    size_t n1 = 0, n2 = 0;
    uint8_t *before = read_file(first, &n1);

    /* Same second: a new name, and the first file is untouched. */
    rgb[0] = 99;
    CHECK(save(SCREENSHOT_PNG, when, rgb, 2, 2) == 0);
    snprintf(want, sizeof want, "%s/screenshot_%s_02.png", g_out, stamp);
    CHECK(strcmp(g_path, want) == 0);
    CHECK(save(SCREENSHOT_PNG, when, rgb, 2, 2) == 0);
    snprintf(want, sizeof want, "%s/screenshot_%s_03.png", g_out, stamp);
    CHECK(strcmp(g_path, want) == 0);
    uint8_t *after = read_file(first, &n2);
    CHECK(before && after && n1 == n2 && memcmp(before, after, n1) == 0);
    free(before);
    free(after);
    CHECK(save(SCREENSHOT_BMP, when, rgb, 2, 2) == 0);
    snprintf(want, sizeof want, "%s/screenshot_%s.bmp", g_out, stamp);
    CHECK(strcmp(g_path, want) == 0);

    ScreenshotFormat f = SCREENSHOT_BMP;
    CHECK(screenshot_parse_format("PNG", &f) == 0 && f == SCREENSHOT_PNG);
    CHECK(screenshot_parse_format("bmp", &f) == 0 && f == SCREENSHOT_BMP);
    CHECK(screenshot_parse_format("", &f) == -1);
    CHECK(screenshot_parse_format("pn", &f) == -1);
    CHECK(screenshot_parse_format("pngx", &f) == -1);
    CHECK(screenshot_parse_format(NULL, &f) == -1);
}

static void test_failures(void)
{
    const uint8_t rgb[3] = { 1, 2, 3 };
    char dir[1024], path[1024], tiny[8];
    g_err[0] = '\0';
    snprintf(dir, sizeof dir, "%s/no_such_dir", g_out);
    CHECK(screenshot_save(dir, SCREENSHOT_PNG, 0, rgb, 1, 1, path, sizeof path,
                          g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "cannot create") != NULL);
    /* A file where the directory should be. */
    snprintf(dir, sizeof dir, "%s/plain_file", g_out);
    FILE *f = fopen(dir, "wb");
    if (f) fclose(f);
    CHECK(screenshot_save(dir, SCREENSHOT_PNG, 0, rgb, 1, 1, path, sizeof path,
                          g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "cannot create") != NULL);
    CHECK(screenshot_save(g_out, SCREENSHOT_PNG, 0, rgb, 1, 1, tiny, sizeof tiny,
                          g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "too long") != NULL);
    CHECK(save(SCREENSHOT_PNG, 0, rgb, 0, 1) == -1);
    CHECK(save(SCREENSHOT_PNG, 0, NULL, 1, 1) == -1);
}

struct Stub {
    int copies, reveals, fail;
    uint8_t dib[256];
    size_t n;
    char path[1024];
};

static int stub_copy(void *user, const uint8_t *dib, size_t n, char *err, size_t sz)
{
    struct Stub *s = (struct Stub *)user;
    s->copies++;
    s->n = n;
    if (n <= sizeof s->dib) memcpy(s->dib, dib, n);
    if (s->fail) snprintf(err, sz, "stub failure");
    return s->fail ? -1 : 0;
}

static int stub_reveal(void *user, const char *path, char *err, size_t sz)
{
    struct Stub *s = (struct Stub *)user;
    s->reveals++;
    snprintf(s->path, sizeof s->path, "%s", path);
    if (s->fail) snprintf(err, sz, "stub failure");
    return s->fail ? -1 : 0;
}

/* Runs first: nothing has been saved yet. */
static void test_nothing_saved(void)
{
    struct Stub s;
    memset(&s, 0, sizeof s);
    ScreenshotProvider p = { stub_copy, stub_reveal, &s };
    CHECK(screenshot_copy_last(&p, g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "no screenshot") != NULL);
    g_err[0] = '\0';
    CHECK(screenshot_reveal_last(&p, g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "no screenshot") != NULL);
    CHECK(s.copies == 0 && s.reveals == 0);
}

static void test_providers(void)
{
    /* 3x2 needs row padding: 9 bytes of pixels in a 12-byte row. */
    const uint8_t rgb[18] = { 1, 2, 3, 4, 5, 6, 7, 8, 9,
                              11, 12, 13, 14, 15, 16, 17, 18, 19 };
    const uint8_t rows[24] = { 13, 12, 11, 16, 15, 14, 19, 18, 17, 0, 0, 0,
                               3, 2, 1, 6, 5, 4, 9, 8, 7, 0, 0, 0 };
    struct Stub s;
    memset(&s, 0, sizeof s);
    ScreenshotProvider p = { stub_copy, stub_reveal, &s };
    CHECK(save(SCREENSHOT_PNG, 5000000, rgb, 3, 2) == 0);
    CHECK(screenshot_copy_last(&p, g_err, sizeof g_err) == 0);
    CHECK(s.copies == 1 && s.n == 40 + sizeof rows);
    CHECK(s.dib[0] == 40 && s.dib[4] == 3 && s.dib[8] == 2 &&
          s.dib[12] == 1 && s.dib[14] == 24);
    CHECK(memcmp(s.dib + 40, rows, sizeof rows) == 0);
    CHECK(screenshot_reveal_last(&p, g_err, sizeof g_err) == 0);
    const char *base = g_path + strlen(g_out) + 1;
    CHECK(s.reveals == 1 && strstr(s.path, base) != NULL);
    size_t n = 0;
    uint8_t *b = read_file(s.path, &n);
    CHECK(b && n > 8);
    free(b);

    /* A failed save keeps the previous screenshot available. */
    CHECK(save(SCREENSHOT_PNG, 5000000, rgb, 0, 0) == -1);
    s.fail = 1;
    CHECK(screenshot_copy_last(&p, g_err, sizeof g_err) == -1);
    CHECK(s.copies == 2 && strcmp(g_err, "stub failure") == 0);
    CHECK(screenshot_reveal_last(&p, g_err, sizeof g_err) == -1);

    ScreenshotProvider none = screenshot_null_provider("not here");
    CHECK(screenshot_copy_last(&none, g_err, sizeof g_err) == -1);
    CHECK(strcmp(g_err, "not here") == 0);
    CHECK(screenshot_reveal_last(&none, g_err, sizeof g_err) == -1);

#ifdef _WIN32
    /* The real CF_DIB path, on the clipboard of a private window station: the
     * user's clipboard and desktop are never touched. */
    HWINSTA old = GetProcessWindowStation();
    HWINSTA ws = CreateWindowStationA(NULL, 0, WINSTA_ALL_ACCESS, NULL);
    HDESK desk = NULL;
    HWND owner = NULL;
    if (ws && SetProcessWindowStation(ws)) {
        desk = CreateDesktopA("shot", NULL, NULL, 0, GENERIC_ALL, NULL);
        if (desk && SetThreadDesktop(desk))
            owner = CreateWindowExA(0, "STATIC", "", 0, 0, 0, 0, 0,
                                    HWND_MESSAGE, NULL, NULL, NULL);
    }
    if (!owner) {
        printf("SKIP real CF_DIB: no private window station (error %lu)\n",
               GetLastError());
    } else {
        ScreenshotProvider real = screenshot_desktop_provider(owner);
        g_err[0] = '\0';
        CHECK(screenshot_copy_last(&real, g_err, sizeof g_err) == 0);
        if (g_err[0]) printf("  %s\n", g_err);
        CHECK(OpenClipboard(owner));
        HANDLE h = GetClipboardData(CF_DIB);
        const uint8_t *d = h ? (const uint8_t *)GlobalLock(h) : NULL;
        CHECK(d && GlobalSize(h) >= 40 + sizeof rows && d[4] == 3 && d[8] == 2 &&
              memcmp(d + 40, rows, sizeof rows) == 0);
        if (d) GlobalUnlock(h);
        CloseClipboard();
        printf("CF_DIB verified on a private window station\n");
        DestroyWindow(owner);
    }
    if (ws) SetProcessWindowStation(old);
#else
    ScreenshotProvider real = screenshot_desktop_provider(NULL);
    CHECK(screenshot_copy_last(&real, g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "not supported") != NULL);
#endif
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--save-into")) {
        const uint8_t rgb[3] = { 1, 2, 3 };
        int rc = screenshot_save(argv[2], SCREENSHOT_PNG, time(NULL), rgb, 1, 1,
                                 g_path, sizeof g_path, g_err, sizeof g_err);
        printf("%s\n", rc == 0 ? g_path : g_err);
        return rc == 0 ? 0 : 1;
    }
    if (argc != 2) return 2;
    g_out = argv[1];
    test_nothing_saved();
    test_encoder();
    test_modes();
    test_names();
    test_failures();
    test_providers();
    if (g_failures) {
        printf("screenshot selftest: %d of %d checks FAILED\n", g_failures, g_checks);
        return 1;
    }
    printf("screenshot selftest: ok, %d checks\n", g_checks);
    return 0;
}
