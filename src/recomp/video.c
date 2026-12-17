/*
 * video.c - EGA/VGA planar framebuffer + hardware register model + BMP dump.
 *
 * The lifted game writes video memory through the pcrecomp RECOMP_MEM_HOOK
 * (recomp_mem_write8 / recomp_mem_read8) and programs the chip through x86
 * port I/O (routed here by port_out8/port_in8).  This models the parts an EGA
 * 16-colour game uses: four bitplanes, map mask, set/reset, read map select,
 * write mode 0/1/2, latches, bit mask, CRTC start/offset, attribute palette and
 * DAC.  A Mode 13h-style chained mode falls back to flat mem[0xA0000].
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VGA_BASE 0xA0000u

static uint8_t g_mode = 0x03;
static int g_planar = 0;
static int g_width = 640, g_height = 350, g_stride = 80;

static uint8_t g_plane[4][0x10000];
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
static unsigned long g_port_counts[16];
/* diagnostic counters for what the game actually programs/uses */
static unsigned long g_hist_gc5[4], g_hist_gc3[16], g_hist_gc8[256];
static unsigned long g_hist_gc1[16], g_hist_gc0[16], g_hist_mask[16];
static unsigned long g_hist_wr_logop[4];

static void default_palette(void)
{
    /* Standard 16-colour EGA palette, 6-bit DAC values. */
    static const uint8_t ega[16][3] = {
        {0,0,0}, {0,0,42}, {0,42,0}, {0,42,42},
        {42,0,0}, {42,0,42}, {42,21,0}, {42,42,42},
        {21,21,21}, {21,21,63}, {21,63,21}, {21,63,63},
        {63,21,21}, {63,21,63}, {63,63,21}, {63,63,63},
    };
    memset(g_dac, 0, sizeof g_dac);
    for (int i = 0; i < 16; i++) {
        g_dac[i][0] = ega[i][0];
        g_dac[i][1] = ega[i][1];
        g_dac[i][2] = ega[i][2];
    }
    for (int i = 0; i < 16; i++) g_attr[i] = (uint8_t)i;
    for (int i = 16; i < 0x20; i++) g_attr[i] = 0;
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
    g_mode = 0x03;
    g_planar = 0;
    g_chain4 = 1;
    g_width = 640; g_height = 350; g_stride = 80;
    return 0;
}

void video_shutdown(void) { }

void video_set_mode(uint8_t mode)
{
    g_mode = mode;
    reset_planes();
    switch (mode) {
        case 0x0D: /* 320x200 16-colour EGA */
            g_planar = 1; g_chain4 = 0; g_width = 320; g_height = 200; g_stride = 40;
            break;
        case 0x0E: /* 640x200 16-colour */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 200; g_stride = 80;
            break;
        case 0x0F: /* 640x350 mono */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 350; g_stride = 80;
            break;
        case 0x10: /* 640x350 16-colour EGA */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 350; g_stride = 80;
            break;
        case 0x11: /* 640x480 mono */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 480; g_stride = 80;
            break;
        case 0x12: /* 640x480 16-colour VGA */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 480; g_stride = 80;
            break;
        case 0x13: /* 320x200x256 chained VGA */
            g_planar = 0; g_chain4 = 1; g_width = 320; g_height = 200; g_stride = 320;
            break;
        case 0x03:
        case 0x02:
        case 0x07:
            g_planar = 0; g_chain4 = 1; g_width = 720; g_height = 400; g_stride = 80;
            break;
        default:
            /* Unknown mode: keep an EGA-compatible 640x350 plane setup so the
               game can still draw and we can see the picture in a snapshot. */
            g_planar = 1; g_chain4 = 0; g_width = 640; g_height = 350; g_stride = 80;
            break;
    }
    trace_log("[VIDEO] mode %02X -> %dx%d %s\n", mode, g_width, g_height,
              g_planar ? "planar" : "linear");
}

uint8_t video_get_mode(void) { return g_mode; }

/* ---------- memory hook for the VGA window ----------------------------- */

static uint8_t plane_read(int p, uint32_t off)
{
    return g_plane[p & 3][off & 0xFFFF];
}

static void plane_write(int p, uint32_t off, uint8_t v)
{
    g_plane[p & 3][off & 0xFFFF] = v;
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

int recomp_mem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    if (lowmem_write8(cpu, addr, val)) return 1;
    if (addr < VGA_BASE || addr >= VGA_BASE + 0x10000u) return 0;
    if (!g_planar) return 0;                 /* chained: flat CPU memory */
    uint32_t off = addr - VGA_BASE;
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
    uint32_t off = addr - VGA_BASE;
    for (int p = 0; p < 4; p++) g_latch[p] = plane_read(p, off);
    *out = g_latch[g_read_plane & 3];
    return 1;
}

/* ---------- EGA/VGA registers ------------------------------------------ */

uint8_t video_port_in8(CPU *cpu, uint16_t port)
{
    (void)cpu;
    g_port_counts[port & 15]++;
    switch (port) {
        case 0x3DA: /* input status 1: retrace toggle */
            g_retrace ^= 0x09;
            return g_retrace;
        case 0x3C2: /* input status 0 */
            return 0;
        case 0x3C5:
            return 0x0F;
        case 0x3CF:
            return g_gc[g_gc_idx & 0x0F];
        case 0x3C9:
            return g_dac[g_dac_rd & 0xFF][g_dac_comp & 3] & 0x3F;
        case 0x3D5:
            return g_crtc[g_crtc_idx & 0x1F];
        case 0x3C1:
            return g_attr[g_attr_idx & 0x1F];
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
        case 0x3D4: g_crtc_idx = val; break;
        case 0x3D5: g_crtc[g_crtc_idx & 0x1F] = val; break;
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
    int di = (g_mode == 0x13 || g_mode == 0x03) ? (index & 0xFF)
                                                : (g_attr[index & 0x0F] & 0x3F);
    if (g_mode == 0x13) {
        *r = chan8(g_dac[index & 0xFF][0]);
        *g = chan8(g_dac[index & 0xFF][1]);
        *b = chan8(g_dac[index & 0xFF][2]);
    } else {
        uint8_t ar = g_dac[di & 0x3F][0];
        uint8_t ag = g_dac[di & 0x3F][1];
        uint8_t ab = g_dac[di & 0x3F][2];
        *r = chan8(ar); *g = chan8(ag); *b = chan8(ab);
    }
}

static uint8_t compose_pixel(CPU *cpu, int x, int y)
{
    if (!g_planar) {
        if (g_mode == 0x13) return cpu->mem[VGA_BASE + y * 320 + x];
        if (g_mode == 0x03 || g_mode == 0x02 || g_mode == 0x07) {
            /* text mode: render 8x8 font not available here; show characters
               as bright pixels would be misleading, so return 0 (black). */
            return 0;
        }
        return cpu->mem[VGA_BASE + y * g_stride + x];
    }
    unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : (unsigned)g_stride;
    if (row == 0) row = g_stride;
    unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
    uint32_t off = (start + (uint32_t)y * row + (x >> 3)) & 0xFFFF;
    uint8_t bit = (uint8_t)(0x80 >> (x & 7));
    uint8_t color = 0;
    for (int p = 0; p < 4; p++)
        if (g_plane[p][off] & bit) color |= (uint8_t)(1u << p);
    return color;
}

int video_write_bmp(const char *path, const uint8_t *pixels_rgb, int w, int h)
{
    int pad = (4 - (w * 3) % 4) % 4;
    unsigned size = 54u + (unsigned)(w * 3 + pad) * (unsigned)h;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(&hdr[2], &size, 4);
    hdr[10] = 54; hdr[14] = 40;
    memcpy(&hdr[18], &w, 4);
    int32_t hh = h;
    memcpy(&hdr[22], &hh, 4);
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, sizeof hdr, f);
    uint8_t zero[3] = {0, 0, 0};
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

/* Fill a top-down RGB24 buffer with the current composed frame. */
void video_render_rgb(CPU *cpu, uint8_t *rgb)
{
    if (!cpu || !cpu->mem || !rgb) return;
    int w = g_width, h = g_height;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t idx = compose_pixel(cpu, x, y);
            uint8_t r, g, b;
            lookup_rgb(idx, &r, &g, &b);
            size_t k = ((size_t)y * w + x) * 3;
            rgb[k + 0] = r; rgb[k + 1] = g; rgb[k + 2] = b;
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
    fprintf(stderr, "[VIDEO] mode=%02X planar=%d %dx%d ports: ", g_mode, g_planar, g_width, g_height);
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
