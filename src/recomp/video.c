/*
 * video.c - EGA/VGA/Tandy/CGA/Hercules framebuffer + register model + BMP dump.
 *
 * The lifted game writes video memory through the pcrecomp RECOMP_MEM_HOOK
 * (recomp_mem_write8 / recomp_mem_read8) and programs the chip through x86
 * port I/O (routed here by port_out8/port_in8).  This models the display
 * modes SimEarth can select through SIMEARTH.CFG / INT 10h:
 *
 *   mode 10h  Hires EGA       640x350x16  four EGA bitplanes at A000:0000
 *   mode 12h  VGA Color       640x480x16  four EGA/VGA bitplanes at A000:0000
 *   mode 0Dh  Lores EGA       320x200x16  four EGA bitplanes at A000:0000
 *   mode 0Eh  EGA             640x200x16  four EGA bitplanes at A000:0000
 *   mode 0Fh  Mono EGA        640x350x1   four EGA bitplanes at A000:0000
 *   mode 11h  MCGA/VGA mono   640x480x1   four EGA/VGA bitplanes at A000:0000
 *   mode 13h  MCGA/VGA Color  320x200x256 linear A000:0000, 256-entry DAC
 *   mode 09h  Tandy           320x200x16  packed 4bpp in four 8K banks B800:0000
 *   mode 04h/05h CGA          320x200x4   2bpp, 2 interleaved banks B800:0000
 *   mode 06h  CGA             640x200x2   1bpp, 2 interleaved banks B800:0000
 *   Hercules                  720x348x1   4-bank interleaved B000:0000, ports
 *                                         3B4/3B5/3B8/3BF (no INT 10h mode set)
 *
 * The EGA/VGA planar modes model map mask, set/reset, read map select, write
 * modes 0/1/2, latches, bit mask, logical ops, data rotate, CRTC start/offset,
 * attribute palette and DAC.  A Mode 13h-style chained mode falls back to flat
 * mem[0xA0000].  Ports not used by a given display still accept writes so the
 * lifted driver probes remain harmless.
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VGA_BASE 0xA0000u
#if defined(RECOMP_MEM_HOOK) && VGA_BASE < RECOMP_PLAIN_HI
#error "cpu.h would bypass the video memory hook"
#endif

typedef enum {
    VID_TEXT = 0,
    VID_PLANAR,      /* EGA/VGA four-plane planar modes at A000:0000 */
    VID_VGA13,       /* 320x200x256 linear A000:0000 */
    VID_TANDY,       /* Tandy mode 09h: packed 4bpp, 4 banks at B800:0000 */
    VID_HERCULES,    /* HGC 720x348 1bpp, 4 banks at B000:0000 */
    VID_CGA4,        /* CGA 320x200 2bpp, 2 banks at B800:0000 */
    VID_CGA6,        /* CGA 640x200 1bpp, 2 banks at B800:0000 */
    VID_LINEAR       /* other linear framebuffer */
} VideoKind;

static VideoKind g_kind = VID_TEXT;
static uint8_t g_mode = 0x03;
static int g_planar = 0;
static int g_width = 640, g_height = 350, g_stride = 80;
static int g_native_stride = 80;
static int g_native_width = 640, g_native_height = 350;

static uint8_t g_plane[4][0x20000];
static uint8_t g_latch[4];
static uint8_t g_seq_idx, g_gc_idx, g_crtc_idx;
static uint8_t g_gc[0x10];
static uint8_t g_crtc[0x20];
static uint8_t g_attr[0x20];
static uint8_t g_attr_idx;
static int g_attr_flip;          /* 0 = next 0x3C0 write is the index */
static uint8_t g_dac[256][3];
static uint8_t g_dac_wr, g_dac_rd, g_dac_comp;
static uint8_t g_chain4 = 1;
static uint8_t g_map_mask = 0x0F;
static uint8_t g_read_plane = 0;
static uint8_t g_retrace;
static uint8_t g_hgc_retrace;
/* Hercules Graphics Card control registers (ports 3BF/3B8), and the CGA
 * mode/colour select registers (ports 3D8/3D9).  The Hercules driver does not
 * call INT 10h AH=00; it enables graphics itself through 3BF and 3B8. */
static uint8_t g_hgc_config;
static uint8_t g_hgc_mode;
static uint8_t g_cga_mode;
static uint8_t g_cga_color;
static unsigned long g_port_counts[16];
/* diagnostic counters for what the game actually programs/uses */
static unsigned long g_hist_gc5[4], g_hist_gc3[16], g_hist_gc8[256];
static unsigned long g_hist_gc1[16], g_hist_gc0[16], g_hist_mask[16];

static const char *kind_name(void)
{
    switch (g_kind) {
        case VID_PLANAR: return "planar";
        case VID_VGA13: return "linear";
        case VID_TANDY: return "tandy";
        case VID_HERCULES: return "hercules";
        case VID_CGA4: return "cga4";
        case VID_CGA6: return "cga2";
        case VID_LINEAR: return "linear";
        case VID_TEXT:
        default: return "text";
    }
}

static void default_palette(void)
{
    /* Standard 16-colour EGA palette, 6-bit DAC values. */
    static const uint8_t ega[16][3] = {
        {0,0,0}, {0,0,42}, {0,42,0}, {0,42,42},
        {42,0,0}, {42,0,42}, {42,21,0}, {42,42,42},
        {21,21,21}, {21,21,63}, {21,63,21}, {21,63,63},
        {63,21,21}, {63,21,63}, {63,63,21}, {63,63,63},
    };
    /* A reasonable VGA 256-colour default: 16 EGA colours, 16 grey shades,
     * a 6x6x6 colour cube (entries 32..247) and black entries 248..255. */
    static const uint8_t cube[6] = { 0, 12, 25, 38, 51, 63 };
    memset(g_dac, 0, sizeof g_dac);
    for (int i = 0; i < 16; i++) {
        g_dac[i][0] = ega[i][0];
        g_dac[i][1] = ega[i][1];
        g_dac[i][2] = ega[i][2];
    }
    for (int i = 0; i < 16; i++) {
        uint8_t v = (uint8_t)((i * 63 + 7) / 15);
        g_dac[16 + i][0] = v;
        g_dac[16 + i][1] = v;
        g_dac[16 + i][2] = v;
    }
    int idx = 32;
    for (int r = 0; r < 6; r++)
        for (int gr = 0; gr < 6; gr++)
            for (int b = 0; b < 6; b++, idx++) {
                g_dac[idx][0] = cube[r];
                g_dac[idx][1] = cube[gr];
                g_dac[idx][2] = cube[b];
            }
    for (int i = 0; i < 16; i++) g_attr[i] = (uint8_t)i;
    for (int i = 16; i < 0x20; i++) g_attr[i] = 0;
    g_cga_color = 0x00;   /* palette 0, normal intensity, black background */
    g_cga_mode = 0x28;
}

static void reset_planes(void)
{
    memset(g_plane, 0, sizeof g_plane);
    memset(g_latch, 0, sizeof g_latch);
    memset(g_gc, 0, sizeof g_gc);
    memset(g_crtc, 0, sizeof g_crtc);
    g_seq_idx = g_gc_idx = g_crtc_idx = 0;
    g_map_mask = 0x0F;
    g_read_plane = 0;
    g_attr_flip = 0;
    g_attr_idx = 0;
    g_gc[5] = 0;      /* write mode 0 */
    g_gc[1] = 0;      /* set/reset off */
    g_gc[3] = 0;      /* data rotate */
    g_gc[8] = 0xFF;   /* bit mask */
    g_seq_idx = 0;
}

int video_init(void)
{
    default_palette();
    reset_planes();
    g_kind = VID_TEXT;
    g_mode = 0x03;
    g_planar = 0;
    g_chain4 = 1;
    g_width = 640; g_height = 350; g_stride = 80; g_native_stride = 80;
    g_native_width = 640; g_native_height = 350;
    g_hgc_config = g_hgc_mode = 0;
    g_hgc_retrace = 0;
    return 0;
}

void video_shutdown(void) { }

void video_set_mode(uint8_t mode)
{
    g_mode = mode;
    reset_planes();
    g_hgc_config = 0;
    g_hgc_mode = 0;
    g_native_stride = 80;
    g_kind = VID_PLANAR;
    switch (mode) {
        case 0x04: /* CGA 320x200 4-colour */
        case 0x05:
            g_kind = VID_CGA4; g_planar = 0; g_chain4 = 1;
            g_width = 320; g_height = 200; g_stride = 80;
            break;
        case 0x06: /* CGA 640x200 2-colour */
            g_kind = VID_CGA6; g_planar = 0; g_chain4 = 1;
            g_width = 640; g_height = 200; g_stride = 80;
            break;
        case 0x09: /* Tandy 320x200 16-colour (4 banks at B800:0000) */
            g_kind = VID_TANDY; g_planar = 0; g_chain4 = 1;
            g_width = 320; g_height = 200; g_stride = 160;
            break;
        case 0x0D: /* 320x200 16-colour EGA (Lores EGA) */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 320; g_height = 200; g_stride = 40; g_native_stride = 40;
            break;
        case 0x0E: /* 640x200 16-colour EGA */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 200; g_stride = 80;
            break;
        case 0x0F: /* 640x350 mono EGA */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 350; g_stride = 80;
            break;
        case 0x10: /* 640x350 16-colour EGA (Hires EGA) */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 350; g_stride = 80;
            break;
        case 0x11: /* 640x480 mono VGA / MCGA mono */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 480; g_stride = 80;
            break;
        case 0x12: /* 640x480 16-colour VGA (VGA Colour) */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 480; g_stride = 80;
            break;
        case 0x13: /* 320x200x256 chained VGA/MCGA (MCGA/VGA Colour) */
            g_kind = VID_VGA13; g_planar = 0; g_chain4 = 1;
            g_width = 320; g_height = 200; g_stride = 320;
            break;
        case 0x03:
        case 0x02:
        case 0x07:
            g_kind = VID_TEXT; g_planar = 0; g_chain4 = 1;
            g_width = 720; g_height = 400; g_stride = 80;
            break;
        default:
            /* Unknown mode: keep an EGA-compatible 640x350 plane setup so the
               game can still draw and we can see the picture in a snapshot. */
            g_kind = VID_PLANAR; g_planar = 1; g_chain4 = 0;
            g_width = 640; g_height = 350; g_stride = 80;
            break;
    }
    g_native_width = g_width;
    g_native_height = g_height;
    trace_log("[VIDEO] mode %02X -> %dx%d %s\n", mode, g_width, g_height,
              kind_name());
}

static int cache_region_active_for(int stride, int height)
{
    return g_kind == VID_PLANAR && g_native_stride == 80 &&
           (long)stride * height > 0xA000L;
}

/* Read one EGA pixel directly from a plane layout without touching latches. */
static uint8_t planar_pixel_at(int x, int y, int stride)
{
    uint32_t off = (uint32_t)y * (uint32_t)stride + (uint32_t)(x >> 3);
    uint8_t bit = (uint8_t)(0x80u >> (x & 7));
    uint8_t color = 0;
    for (int p = 0; p < 4; p++)
        if (g_plane[p][off & 0xFFFFu] & bit) color |= (uint8_t)(1u << p);
    return color;
}

/* Desktop chrome palette indices: light cyan header band, light gray
 * workspace. */
#define DESKTOP_HEADER_COLOR 11
#define DESKTOP_GRAY_COLOR   7
#define DESKTOP_HEADER_ROWS  18

static int desktop_header_rows(int w, int h, int stride)
{
    int rows = 0;
    while (rows < h && rows < 64 &&
           planar_pixel_at(w - 1, rows, stride) == DESKTOP_HEADER_COLOR)
        rows++;
    return rows > 0 ? rows : DESKTOP_HEADER_ROWS;
}

/* Fill the workspace below the header band with the desktop gray, leaving the
 * guest to repaint its windows on top. */
void video_clear_workspace(void)
{
    if (g_kind != VID_PLANAR || !g_planar) return;
    size_t start = (size_t)desktop_header_rows(g_width, g_height, g_stride) *
                   (size_t)g_stride;
    size_t end = (size_t)g_height * (size_t)g_stride;
    if (start >= end) return;
    for (int p = 0; p < 4; p++)
        memset(g_plane[p] + start,
               (DESKTOP_GRAY_COLOR >> p) & 1 ? 0xFF : 0x00, end - start);
}

/* Move an existing EGA UI frame to a new virtual stride/height in place.
 * SimEarth's window toolkit only repaints dirty windows, so a live resize must
 * carry the current desktop pixels over to the new row layout, fill newly
 * exposed workspace with the desktop gray, extend the cyan header bar across
 * the new top width, and preserve the relocated font/UI cache at plane offset
 * 0xA000 when the canvas crosses the 64 KiB plane boundary. */
static void migrate_planar_canvas(int old_w, int old_h, int old_stride,
                                  int new_w, int new_h, int new_stride)
{
    if (old_w <= 0 || old_h <= 0 || old_stride <= 0) return;
    if (old_w == new_w && old_h == new_h && old_stride == new_stride) return;
    size_t old_bytes = (size_t)old_stride * (size_t)old_h;
    int any = 0;
    for (int p = 0; p < 4 && !any; p++)
        for (size_t i = 0; i < old_bytes; i++)
            if (g_plane[p][i]) { any = 1; break; }
    if (!any) return;               /* mode reset / blank canvas: nothing to keep */
    int old_cache = cache_region_active_for(old_stride, old_h);
    int new_cache = cache_region_active_for(new_stride, new_h);
    const uint8_t header = DESKTOP_HEADER_COLOR, gray = DESKTOP_GRAY_COLOR;
    int header_h = desktop_header_rows(old_w, old_h, old_stride);
    uint8_t *scratch = (uint8_t *)malloc(old_bytes ? old_bytes : 1);
    if (!scratch) return;
    for (int p = 0; p < 4; p++) {
        uint8_t *plane = g_plane[p];
        if (!old_cache && new_cache)
            memcpy(plane + 0x1A000u, plane + 0xA000u, 0x6000u);
        memcpy(scratch, plane, old_bytes);
        memset(plane, 0, (size_t)new_stride * (size_t)new_h);
        for (int y = 0; y < new_h; y++) {
            uint8_t *dst = plane + (size_t)y * (size_t)new_stride;
            int copy_bytes = 0;
            if (y < old_h) {
                copy_bytes = old_stride < new_stride ? old_stride : new_stride;
                if (copy_bytes > 0)
                    memcpy(dst, scratch + (size_t)y * (size_t)old_stride,
                           (size_t)copy_bytes);
            }
            for (int bx = copy_bytes; bx < new_stride; bx++) {
                int color = gray;
                if (y < old_h && y < header_h && bx >= old_stride)
                    color = header;
                if (p == 0) color = color & 1;
                else if (p == 1) color = (color >> 1) & 1;
                else if (p == 2) color = (color >> 2) & 1;
                else color = (color >> 3) & 1;
                dst[bx] = color ? 0xFFu : 0x00u;
            }
        }
        if (old_cache && !new_cache)
            memcpy(plane + 0xA000u, plane + 0x1A000u, 0x6000u);
    }
    free(scratch);
    trace_log("[VIDEO] remapped UI canvas %dx%d/%d -> %dx%d/%d "
              "header_h=%d cache=%d->%d\n",
              old_w, old_h, old_stride, new_w, new_h, new_stride,
              header_h, old_cache, new_cache);
}

void video_set_custom_size(int w, int h, int stride)
{
    if (w <= 0 || h <= 0 || stride <= 0) return;
    if (g_kind == VID_PLANAR && g_planar &&
        (w != g_width || h != g_height || stride != g_stride))
        migrate_planar_canvas(g_width, g_height, g_stride, w, h, stride);
    g_width = w;
    g_height = h;
    g_stride = stride;
    trace_log("[VIDEO] custom size -> %dx%d stride=%d %s\n", w, h, stride,
              kind_name());
}

void video_get_native_size(int *w, int *h)
{
    if (w) *w = g_native_width;
    if (h) *h = g_native_height;
}

uint8_t video_get_mode(void) { return g_mode; }

/* ---------- memory hook for the VGA window ----------------------------- */

static uint8_t plane_read(int p, uint32_t off)
{
    return g_plane[p & 3][off & 0x1FFFF];
}

static void plane_write(int p, uint32_t off, uint8_t v)
{
    g_plane[p & 3][off & 0x1FFFF] = v;
}

static uint8_t apply_logop(uint8_t reg, uint8_t a, uint8_t b)
{
    switch ((reg >> 3) & 3) {
        case 0: return b;            /* replace */
        case 1: return (uint8_t)(a & b);  /* AND */
        case 2: return (uint8_t)(a | b);  /* OR */
        default: return (uint8_t)(a ^ b); /* XOR */
    }
}

/* Convert a byte count or offset the guest computed for the original 80-byte
 * row into the live row stride.  tools/lift_simearth.py routes the MAP/GLOBE
 * blitters' hardcoded row constants through this; it is the identity whenever
 * the canvas has its native width. */
uint16_t recomp_row_bytes(uint16_t n)
{
    if (g_kind != VID_PLANAR || g_stride == 80 || g_native_stride != 80)
        return n;
    return (uint16_t)((n / 80u) * (uint32_t)g_stride + n % 80u);
}

static int cache_region_active(void)
{
    return cache_region_active_for(g_stride, g_height);
}

static int cache_write_fn(const char *fn)
{
    return fn && !strcmp(fn, "ovl00_2C1D7");
}

static int cache_read_fn(const char *fn)
{
    return fn && (!strcmp(fn, "ovl00_2B3C1") || !strcmp(fn, "ovl25_2F000"));
}

int recomp_mem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    if (lowmem_write8(cpu, addr, val)) return 1;
    if (addr < VGA_BASE || addr >= VGA_BASE + 0x10000u) return 0;
    if (!g_planar) return 0;                 /* chained: flat CPU memory */
    uint32_t raw = addr - VGA_BASE;
    uint32_t off = raw;
    if (cpu && cache_region_active() && raw >= 0xA000u && raw < 0x10000u &&
        cache_write_fn(runtime_current_fn()))
        off += 0x10000u;
    uint8_t mask = g_map_mask & 0x0F;
    uint8_t gc0 = g_gc[0], gc1 = g_gc[1], gc3 = g_gc[3], gc5 = g_gc[5] & 3, gc8 = g_gc[8];
    uint8_t rot = gc3 & 7;
    uint8_t src = rot ? (uint8_t)((val >> rot) | (val << (8 - rot))) : val;
    for (int p = 0; p < 4; p++) {
        if (!(mask & (1u << p))) continue;
        uint8_t v;
        if (gc5 == 1) {
            v = g_latch[p];                  /* write mode 1: copy latches */
        } else if (gc5 == 2) {
            /* write mode 2: low 4 bits expand to solid 0x00/0xFF per plane */
            v = (val & (1u << p)) ? 0xFF : 0x00;
        } else {
            /* write mode 0 (and fallback for 3) */
            if (gc1 & (1u << p)) v = (gc0 & (1u << p)) ? 0xFF : 0x00;
            else v = src;
        }
        if (gc5 != 1) {
            v = apply_logop(gc3, g_latch[p], v);
            if (gc8 != 0xFF) v = (uint8_t)((v & gc8) | (g_latch[p] & (uint8_t)~gc8));
        }
        plane_write(p, off, v);
    }
    return 1;
}

int recomp_mem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    if (lowmem_read8(cpu, addr, out)) return 1;
    if (addr < VGA_BASE || addr >= VGA_BASE + 0x10000u) return 0;
    if (!g_planar) return 0;
    uint32_t raw = addr - VGA_BASE;
    uint32_t off = raw;
    if (cpu && cache_region_active() && raw >= 0xA000u && raw < 0x10000u &&
        cache_read_fn(runtime_current_fn()))
        off += 0x10000u;
    for (int p = 0; p < 4; p++) g_latch[p] = plane_read(p, off);
    *out = g_latch[g_read_plane & 3];
    return 1;
}

/* ---------- EGA/VGA/CGA/Hercules registers ----------------------------- */

uint8_t video_port_in8(CPU *cpu, uint16_t port)
{
    (void)cpu;
    g_port_counts[port & 15]++;
    switch (port) {
        case 0x3DA: /* input status 1: retrace toggle */
            g_retrace ^= 0x09;
            return g_retrace;
        case 0x3BA: /* Hercules/CGA mono input status 1 */
            g_hgc_retrace ^= 0x81;
            return g_hgc_retrace;
        case 0x3C2: /* input status 0 */
            return 0;
        case 0x3C5:
            return 0x0F;
        case 0x3CF:
            return g_gc[g_gc_idx & 0x0F];
        case 0x3C9: {
            uint8_t v = g_dac[g_dac_rd & 0xFF][g_dac_comp & 3] & 0x3F;
            if (++g_dac_comp == 3) {
                g_dac_comp = 0;
                g_dac_rd = (uint8_t)(g_dac_rd + 1);
            }
            return v;
        }
        case 0x3D5:
        case 0x3B5:
            return g_crtc[g_crtc_idx & 0x1F];
        case 0x3C1:
            return g_attr[g_attr_idx & 0x1F];
        case 0x3B8:
            return g_hgc_mode;
        case 0x3BF:
            return g_hgc_config;
        case 0x3D8:
            return g_cga_mode;
        case 0x3D9:
            return g_cga_color;
        default:
            return 0xFF;
    }
}

void video_port_out8(CPU *cpu, uint16_t port, uint8_t val)
{
    (void)cpu;
    g_port_counts[port & 15]++;
    switch (port) {
        case 0x3C4: g_seq_idx = val; break;
        case 0x3C5:
            if (g_seq_idx == 2) { g_map_mask = val; g_hist_mask[val & 15]++; }
            if (g_seq_idx == 4) {
                g_chain4 = (val & 0x08) != 0;
                if (g_planar) trace_log("[VIDEO] sequencer4=%02X chain4=%d\n", val, g_chain4);
            }
            break;
        case 0x3CE: g_gc_idx = val; break;
        case 0x3CF:
            g_gc[g_gc_idx & 0x0F] = val;
            if (g_gc_idx == 5) g_hist_gc5[val & 3]++;
            if (g_gc_idx == 3) g_hist_gc3[val & 15]++;
            if (g_gc_idx == 8) g_hist_gc8[val]++;
            if (g_gc_idx == 1) g_hist_gc1[val & 15]++;
            if (g_gc_idx == 0) g_hist_gc0[val & 15]++;
            if (g_gc_idx == 4) g_read_plane = val & 3;
            break;
        case 0x3D4:
        case 0x3B4:
            g_crtc_idx = val;
            break;
        case 0x3D5:
        case 0x3B5:
            g_crtc[g_crtc_idx & 0x1F] = val;
            break;
        case 0x3B8: /* Hercules mode control */
            g_hgc_mode = val;
            break;
        case 0x3BF: /* Hercules configuration: bit 0 = graphics mode */
            g_hgc_config = val;
            if (val & 0x01) {
                g_kind = VID_HERCULES;
                g_planar = 0;
                g_chain4 = 1;
                g_width = 720;
                g_height = 348;
                g_stride = 90;
            }
            break;
        case 0x3D8: /* CGA mode control */
            g_cga_mode = val;
            break;
        case 0x3D9: /* CGA colour select */
            g_cga_color = val;
            break;
        case 0x3C0:
            if (!g_attr_flip) {
                g_attr_idx = val & 0x1F;
                g_attr_flip = 1;
            } else {
                if (g_attr_idx < 0x20) g_attr[g_attr_idx] = val & 0x3F;
                g_attr_flip = 0;
            }
            break;
        case 0x3C8:
            g_dac_wr = val;
            g_dac_comp = 0;
            break;
        case 0x3C9:
            g_dac[g_dac_wr & 0xFF][g_dac_comp & 3] = val & 0x3F;
            if (++g_dac_comp == 3) {
                g_dac_comp = 0;
                g_dac_wr = (uint8_t)(g_dac_wr + 1);
            }
            break;
        case 0x3C7:
            g_dac_rd = val;
            g_dac_comp = 0;
            break;
        default:
            break;
    }
}

/* Called from the runtime whenever the CPU polls or an interrupt runs: keep
 * the port-0x3DA refresh toggle honest enough for pacing loops. */
void video_tick_registers(CPU *cpu) { (void)cpu; }

/* ---------- composing the picture -------------------------------------- */

static uint8_t chan8(uint8_t v6)
{
    return (uint8_t)((v6 << 2) | (v6 >> 4));
}

static void lookup_rgb(int index, uint8_t *r, uint8_t *g, uint8_t *b)
{
    int di;
    switch (g_kind) {
        case VID_VGA13:
            *r = chan8(g_dac[index & 0xFF][0]);
            *g = chan8(g_dac[index & 0xFF][1]);
            *b = chan8(g_dac[index & 0xFF][2]);
            return;
        case VID_CGA4: {
            /* 3D9 bit 5 selects palette 0/1, bit 4 selects intensity. */
            static const uint8_t map[4][4] = {
                { 0, 2, 4, 6 },   /* palette 0 normal: black/green/red/brown */
                { 0, 10, 12, 14 },/* palette 0 bright: black/lightgreen/lightred/yellow */
                { 0, 3, 5, 7 },   /* palette 1 normal: black/cyan/magenta/lightgray */
                { 0, 11, 13, 15 } /* palette 1 bright: black/lightcyan/lightmagenta/white */
            };
            int p = ((g_cga_color & 0x20) ? 2 : 0) | ((g_cga_color & 0x10) ? 1 : 0);
            di = map[p][index & 3];
            break;
        }
        case VID_CGA6:
            di = (index & 1) ? 15 : 0;
            break;
        case VID_HERCULES:
            di = (index & 1) ? 15 : 0;
            break;
        case VID_TANDY:
            di = index & 0x0F;
            break;
        case VID_PLANAR:
            di = g_attr[index & 0x0F] & 0x3F;
            break;
        case VID_LINEAR:
            di = index & 0x3F;
            break;
        case VID_TEXT:
        default:
            di = 0;
            break;
    }
    uint8_t ar = g_dac[di & 0x3F][0];
    uint8_t ag = g_dac[di & 0x3F][1];
    uint8_t ab = g_dac[di & 0x3F][2];
    *r = chan8(ar); *g = chan8(ag); *b = chan8(ab);
}

static uint8_t compose_pixel(CPU *cpu, int x, int y)
{
    switch (g_kind) {
        case VID_TEXT:
            return 0;
        case VID_VGA13:
            return cpu->mem[VGA_BASE + (size_t)y * (size_t)g_stride + (size_t)x];
        case VID_LINEAR:
            return cpu->mem[VGA_BASE + (size_t)y * (size_t)g_stride + (size_t)x];
        case VID_TANDY: {
            /* Tandy mode 09h: four 8K banks at B800:0000; scanline y is in
             * bank (y & 3) at offset (y >> 2) * 160 bytes, 160 bytes/row with
             * two 4-bit pixels per byte (high nibble = even x). */
            unsigned row = ((unsigned)(y & 3) << 13) + (unsigned)(y >> 2) * 0xA0u;
            uint32_t off = 0xB8000u + row + (unsigned)(x >> 1);
            uint8_t v = (off < MEM_SIZE) ? cpu->mem[off] : 0;
            return (x & 1) ? (uint8_t)(v & 0x0F) : (uint8_t)(v >> 4);
        }
        case VID_HERCULES: {
            /* HGC 720x348: four 8K banks at B000:0000; scanline y is in bank
             * (y & 3) at offset (y >> 2) * 90 bytes; bit 7 is leftmost. */
            unsigned row = ((unsigned)(y & 3) << 13) + (unsigned)(y >> 2) * 90u;
            uint32_t off = 0xB0000u + row + (unsigned)(x >> 3);
            uint8_t v = (off < MEM_SIZE) ? cpu->mem[off] : 0;
            return (v & (uint8_t)(0x80u >> (x & 7))) ? 1 : 0;
        }
        case VID_CGA4: {
            /* CGA 320x200x4: 80 bytes/row, even rows in bank 0 (0x0000),
             * odd rows in bank 1 (0x2000), 4 pixels per byte (2bpp). */
            unsigned row = ((y & 1) ? 0x2000u : 0u) + (unsigned)(y >> 1) * 80u;
            uint32_t off = 0xB8000u + row + (unsigned)(x >> 2);
            uint8_t v = (off < MEM_SIZE) ? cpu->mem[off] : 0;
            return (uint8_t)((v >> (6 - 2 * (x & 3))) & 3);
        }
        case VID_CGA6: {
            unsigned row = ((y & 1) ? 0x2000u : 0u) + (unsigned)(y >> 1) * 80u;
            uint32_t off = 0xB8000u + row + (unsigned)(x >> 3);
            uint8_t v = (off < MEM_SIZE) ? cpu->mem[off] : 0;
            return (v & (uint8_t)(0x80u >> (x & 7))) ? 1 : 0;
        }
        case VID_PLANAR:
        default: {
            unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : (unsigned)g_stride;
            if (row == 0) row = g_stride;
            unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
            uint32_t off = (start + (uint32_t)y * row + (uint32_t)(x >> 3)) & 0xFFFF;
            uint8_t bit = (uint8_t)(0x80 >> (x & 7));
            uint8_t color = 0;
            for (int p = 0; p < 4; p++)
                if (g_plane[p][off] & bit) color |= (uint8_t)(1u << p);
            return color;
        }
    }
}

/* One scanline as colour indices.  Planar modes take eight pixels at a time:
 * spread[b] holds the bits of a plane byte as eight 0/1 bytes. */
static void compose_row(CPU *cpu, int y, uint8_t *out)
{
    static uint8_t spread[256][8];
    static int ready;
    int x = 0;
    if (g_kind == VID_PLANAR) {
        if (!ready) {
            for (int b = 0; b < 256; b++)
                for (int i = 0; i < 8; i++) spread[b][i] = (b >> (7 - i)) & 1;
            ready = 1;
        }
        unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : (unsigned)g_stride;
        unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
        uint32_t off = start + (uint32_t)y * row;
        for (; x + 8 <= g_width; x += 8, off++) {
            uint64_t p0, p1, p2, p3;
            memcpy(&p0, spread[g_plane[0][off & 0xFFFF]], 8);
            memcpy(&p1, spread[g_plane[1][off & 0xFFFF]], 8);
            memcpy(&p2, spread[g_plane[2][off & 0xFFFF]], 8);
            memcpy(&p3, spread[g_plane[3][off & 0xFFFF]], 8);
            p0 |= p1 << 1 | p2 << 2 | p3 << 3;
            memcpy(out + x, &p0, 8);
        }
    }
    for (; x < g_width; x++) out[x] = compose_pixel(cpu, x, y);
}

/* Copy the whole visible frame as colour indices (g_width * g_height bytes). */
void video_read_indices(CPU *cpu, uint8_t *out)
{
    for (int y = 0; y < g_height; y++, out += g_width) compose_row(cpu, y, out);
}

static void put_bits(CPU *cpu, uint32_t off, int shift, int bits, uint8_t v)
{
    uint8_t mask = (uint8_t)(((1u << bits) - 1u) << shift);
    if (off < MEM_SIZE)
        cpu->mem[off] = (uint8_t)((cpu->mem[off] & ~mask) | ((v << shift) & mask));
}

/* Store one colour index straight into the framebuffer: the inverse of
 * compose_pixel().  Leaves the emulated latches and registers untouched. */
void video_write_index(CPU *cpu, int x, int y, uint8_t v)
{
    if (x < 0 || y < 0 || x >= g_width || y >= g_height) return;
    uint32_t bank4 = ((uint32_t)(y & 3) << 13);
    uint32_t bank2 = (y & 1) ? 0x2000u : 0u;
    switch (g_kind) {
        case VID_TEXT:
            return;
        case VID_VGA13:
        case VID_LINEAR:
            cpu->mem[VGA_BASE + (size_t)y * (size_t)g_stride + (size_t)x] = v;
            return;
        case VID_TANDY:
            put_bits(cpu, 0xB8000u + bank4 + (uint32_t)(y >> 2) * 160u +
                     (uint32_t)(x >> 1), (x & 1) ? 0 : 4, 4, v);
            return;
        case VID_HERCULES:
            put_bits(cpu, 0xB0000u + bank4 + (uint32_t)(y >> 2) * 90u +
                     (uint32_t)(x >> 3), 7 - (x & 7), 1, v);
            return;
        case VID_CGA4:
            put_bits(cpu, 0xB8000u + bank2 + (uint32_t)(y >> 1) * 80u +
                     (uint32_t)(x >> 2), 6 - 2 * (x & 3), 2, v);
            return;
        case VID_CGA6:
            put_bits(cpu, 0xB8000u + bank2 + (uint32_t)(y >> 1) * 80u +
                     (uint32_t)(x >> 3), 7 - (x & 7), 1, v);
            return;
        case VID_PLANAR:
        default: {
            unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : (unsigned)g_stride;
            unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
            uint32_t off = (start + (uint32_t)y * row + (uint32_t)(x >> 3)) & 0xFFFF;
            uint8_t bit = (uint8_t)(0x80 >> (x & 7));
            for (int p = 0; p < 4; p++) {
                if (v & (1u << p)) g_plane[p][off] |= bit;
                else g_plane[p][off] &= (uint8_t)~bit;
            }
            return;
        }
    }
}

int video_write_bmp(const char *path, const uint8_t *pixels_rgb, int w, int h)
{
    int pad = (4 - (w * 3) % 4) % 4;
    unsigned size = 54u + (unsigned)(w * 3 + pad) * (unsigned)h;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint8_t hdr[54];
    uint32_t w32 = (uint32_t)w;
    uint32_t h32 = (uint32_t)h;
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    /* BMP headers are little-endian regardless of host byte order. */
    hdr[2] = (uint8_t)(size & 0xFF); hdr[3] = (uint8_t)((size >> 8) & 0xFF);
    hdr[4] = (uint8_t)((size >> 16) & 0xFF); hdr[5] = (uint8_t)((size >> 24) & 0xFF);
    hdr[10] = 54; hdr[14] = 40;
    hdr[18] = (uint8_t)(w32 & 0xFF); hdr[19] = (uint8_t)((w32 >> 8) & 0xFF);
    hdr[20] = (uint8_t)((w32 >> 16) & 0xFF); hdr[21] = (uint8_t)((w32 >> 24) & 0xFF);
    hdr[22] = (uint8_t)(h32 & 0xFF); hdr[23] = (uint8_t)((h32 >> 8) & 0xFF);
    hdr[24] = (uint8_t)((h32 >> 16) & 0xFF); hdr[25] = (uint8_t)((h32 >> 24) & 0xFF);
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, sizeof hdr, f);
    uint8_t *row = (uint8_t *)malloc((size_t)w * 3 + pad);
    if (!row) { fclose(f); return -1; }
    for (int y = h - 1; y >= 0; y--) {
        memset(row, 0, (size_t)w * 3 + pad);
        for (int x = 0; x < w; x++) {
            const uint8_t *c = &pixels_rgb[(y * w + x) * 3];
            row[x * 3 + 0] = c[2];
            row[x * 3 + 1] = c[1];
            row[x * 3 + 2] = c[0];
        }
        fwrite(row, 1, (size_t)w * 3 + pad, f);
    }
    free(row);
    fclose(f);
    return 0;
}

void video_get_size(int *w, int *h)
{
    if (w) *w = g_width;
    if (h) *h = g_height;
}

void video_get_palette16(uint8_t rgb[48])
{
    for (int i = 0; i < 16; i++)
        lookup_rgb(i, &rgb[3 * i], &rgb[3 * i + 1], &rgb[3 * i + 2]);
}

/* Fill a top-down RGB24 buffer with the current composed frame. */
void video_render_rgb(CPU *cpu, uint8_t *rgb)
{
    if (!cpu || !cpu->mem || !rgb) return;
    static uint8_t idx[2048];
    uint8_t pal[256][3];
    int w = g_width, h = g_height;
    if (w > (int)sizeof idx) return;
    for (int i = 0; i < 256; i++)
        lookup_rgb(i, &pal[i][0], &pal[i][1], &pal[i][2]);
    for (int y = 0; y < h; y++) {
        compose_row(cpu, y, idx);
        for (int x = 0; x < w; x++, rgb += 3) {
            const uint8_t *c = pal[idx[x]];
            rgb[0] = c[0]; rgb[1] = c[1]; rgb[2] = c[2];
        }
    }
}

void video_snapshot(CPU *cpu, const char *path)
{
    if (!cpu || !cpu->mem) return;
    int w = g_width, h = g_height;
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * h * 3);
    if (!rgb) return;
    video_render_rgb(cpu, rgb);
    video_write_bmp(path, rgb, w, h);
    free(rgb);
    trace_log("[VIDEO] snapshot %s (%dx%d mode %02X)\n", path, w, h, g_mode);
}

void video_flush(CPU *cpu)
{
    (void)cpu;
}

void video_poll(CPU *cpu)
{
    (void)cpu;
}

void video_port_report(void)
{
    fprintf(stderr, "[VIDEO] mode=%02X kind=%s planar=%d %dx%d ports: ",
            g_mode, kind_name(), g_planar, g_width, g_height);
    for (int i = 0; i < 16; i++)
        if (g_port_counts[i]) fprintf(stderr, "%X=%lu ", i, g_port_counts[i]);
    if (!trace_enabled()) { fprintf(stderr, "\n"); return; }
    fprintf(stderr, "\n[VIDEO] hist gc5:"); for (int i=0;i<4;i++) if (g_hist_gc5[i]) fprintf(stderr," m%d=%lu",i,g_hist_gc5[i]);
    fprintf(stderr, " gc3:"); for (int i=0;i<16;i++) if (g_hist_gc3[i]) fprintf(stderr," %X=%lu",i,g_hist_gc3[i]);
    fprintf(stderr, " gc1:"); for (int i=0;i<16;i++) if (g_hist_gc1[i]) fprintf(stderr," %X=%lu",i,g_hist_gc1[i]);
    fprintf(stderr, " gc0:"); for (int i=0;i<16;i++) if (g_hist_gc0[i]) fprintf(stderr," %X=%lu",i,g_hist_gc0[i]);
    fprintf(stderr, " mask:"); for (int i=1;i<16;i++) if (g_hist_mask[i]) fprintf(stderr," %X=%lu",i,g_hist_mask[i]);
    fprintf(stderr, " gc8distinct:"); int _n=0; for (int i=0;i<256;i++) if (g_hist_gc8[i]) { if (i!=0xFF || g_hist_gc8[i]>1) { if(_n<12) { fprintf(stderr," %02X=%lu",i,g_hist_gc8[i]); _n++; } } }
    fprintf(stderr, "\n");
}
