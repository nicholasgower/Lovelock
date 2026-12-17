/*
 * runtime16.c - DOS/BIOS/mouse/timer/overlay runtime for SimEarth recomp.
 *
 * First-boot implementation modelled on pcrecomp's recomp16/DinoPark hosts:
 * the lifted code calls int_handler (INTS), port_in8/out8 (hardware), and
 * overlay_load (generated far-call thunks).  Unhandled services are logged
 * through SIMEARTH_TRACE and stubbed so the boot can be driven forward.
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <setjmp.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define PSP_SEG   0xFFF0   /* DOS load segment = PSP+0x10 wraps to 0 */
#define ENV_SEG   0xF000   /* environment block above video memory */
#define TOP_SEG   0xA000
#define HDR_SIZE  0x5200
#define OVL_DESC_SEG 0x29D9
#define OVL_DESC_LIN (OVL_DESC_SEG * 16)
#define OVL_TABLE_OFF 0x8A2
#define OVL_COUNT_OFF 0x89E

static CPU *g_cpu;
int g_sim_exit_active;
int g_sim_exit_code;
static jmp_buf *g_exit_jmp;
void sim_set_exit_jmp(jmp_buf *jb) { g_exit_jmp = jb; }
void sim_terminate(int code) {
    g_sim_exit_code = code;
    if (g_exit_jmp && !g_sim_exit_active) { g_sim_exit_active = 1; longjmp(*g_exit_jmp, 1); }
}

static void mouse_poll_callbacks(CPU *cpu);
static void timer_irq_poll(CPU *cpu);

#ifdef RECOMP_TRACE
#define TRACE_RING 4096
static const char *g_fn_ring[TRACE_RING];
static unsigned g_fn_pos;
void recomp_enter(const char *fn) {
    if (g_cpu) timer_irq_poll(g_cpu);
    if (g_cpu) mouse_poll_callbacks(g_cpu);
    if (trace_enabled() && g_fn_pos < 140 && g_cpu) {
        fprintf(stderr, "[sp] %2u %s sp=%04X ax=%04X bx=%04X ds=%04X es=%04X\n",
                g_fn_pos, fn, g_cpu->sp, g_cpu->ax, g_cpu->bx, g_cpu->ds, g_cpu->es);
    }
    g_fn_ring[g_fn_pos++ % TRACE_RING] = fn;
}

#ifdef RECOMP_TRACE
static void trace_recent(const char *tag) {
    if (!trace_enabled()) return;
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    fprintf(stderr, "[recent] %s:", tag);
    for (unsigned i = 0; i < n && i < 24; i++) {
        unsigned k = (start + n - 24 + i) % TRACE_RING;
        fprintf(stderr, " %s", g_fn_ring[k]);
    }
    fprintf(stderr, "\n");
}
#else
static void trace_recent(const char *tag) { (void)tag; }
#endif

void recomp_trace_dump(const char *why) {
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    fprintf(stderr, "[trace] %s: last %u lifted calls (oldest first):", why, n);
    for (unsigned i = 0; i < n; i++)
        fprintf(stderr, " %s", g_fn_ring[(start + i) % TRACE_RING]);
    fprintf(stderr, "\n");
}
void recomp_debug_recent(const char *tag)
{
#ifdef RECOMP_TRACE
    if (!trace_enabled()) return;
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    fprintf(stderr, "[ctx] %s:", tag);
    unsigned show = n < 16 ? n : 16;
    for (unsigned i = 0; i < show; i++) {
        unsigned k = (start + n - show + i) % TRACE_RING;
        fprintf(stderr, " %s", g_fn_ring[k]);
    }
    fprintf(stderr, "\n");
#else
    (void)tag;
#endif
}

#endif
static char g_game_dir[600];
static int g_trace = -1;
static unsigned long g_int_calls[256];
static int g_unhandled_int21[256];

int trace_enabled(void)
{
    if (g_trace < 0) g_trace = getenv("SIMEARTH_TRACE") ? 1 : 0;
    return g_trace;
}

void trace_log(const char *fmt, ...)
{
    if (!trace_enabled()) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

unsigned long host_ms(void)
{
#ifdef _WIN32
    return (unsigned long)GetTickCount64();
#else
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) == TIME_UTC)
        return (unsigned long)((unsigned long long)ts.tv_sec * 1000ULL +
                               (unsigned long long)ts.tv_nsec / 1000000ULL);
    return (unsigned long)(clock() * 1000ULL / CLOCKS_PER_SEC);
#endif
}

static unsigned long g_start_ms;
unsigned long host_elapsed_ms(void)
{
    unsigned long now = host_ms();
    if (!g_start_ms) g_start_ms = now;
    return now - g_start_ms;
}

static unsigned long g_last_ticks;
unsigned long vga_ticks(void)
{
    /* 18.2 Hz BIOS ticks since boot, derived from wall time */
    static unsigned long t0;
    unsigned long now = host_ms();
    if (!t0) t0 = now;
    return (unsigned long)(((now - t0) * 1193ULL) / 65536ULL);
}

unsigned long sim_int_calls(int vec) { return g_int_calls[vec & 0xFF]; }

void sim_runtime_set_game_dir(const char *dir)
{
    if (dir) snprintf(g_game_dir, sizeof g_game_dir, "%s", dir);
}

/* ---- helpers ----------------------------------------------------------- */

static void read_dos_string(CPU *cpu, uint16_t seg, uint16_t off, char *out, int n)
{
    if (n <= 0) return;
    uint32_t a = seg_off(seg, off);
    int i = 0;
    for (; i < n - 1 && cpu->mem[a + i]; i++) out[i] = (char)cpu->mem[a + i];
    out[i] = 0;
}

static const char *strip_dos_path(const char *name)
{
    const char *base = name;
    if (base[0] && base[1] == ':') base += 2;
    for (const char *p = base; *p; p++)
        if (*p == '\\' || *p == '/') base = p + 1;
    return base;
}

static FILE *open_game_file(const char *name, const char *mode)
{
    char norm[512];
    size_t j = 0;
    for (size_t i = 0; name[i] && i < sizeof norm - 1; i++)
        norm[j++] = (name[i] == '\\') ? '/' : name[i];
    norm[j] = 0;
    FILE *f = fopen(norm, mode);
    if (f) return f;
    const char *base = strip_dos_path(name);
    char path[1024];
    if (g_game_dir[0]) {
        snprintf(path, sizeof path, "%s/%s", g_game_dir, base);
        f = fopen(path, mode);
        if (f) return f;
    }
    return fopen(base, mode);
}

/* ---- DOS file handles -------------------------------------------------- */

#define MAXFH 40
static FILE *g_fh[MAXFH];

static int fh_alloc(FILE *f)
{
    for (int i = 5; i < MAXFH; i++)
        if (!g_fh[i]) { g_fh[i] = f; return i; }
    return -1;
}

static FILE *fh_get(int h)
{
    if (h >= 5 && h < MAXFH) return g_fh[h];
    return NULL;
}

static void fh_close(int h)
{
    if (h >= 5 && h < MAXFH && g_fh[h]) {
        fclose(g_fh[h]);
        g_fh[h] = NULL;
    }
}

/* ---- interrupts vectors ------------------------------------------------ */

static uint16_t g_vec_seg[256], g_vec_off[256];

static void note_vector_dump(void)
{
    trace_log("[int] calls by vector:");
    for (int v = 0; v < 256; v++)
        if (g_int_calls[v]) trace_log(" %02X=%lu", v, g_int_calls[v]);
    trace_log("\n");
}

/* ---- overlay loader (SimEarth custom OVL sections) --------------------- */

typedef struct {
    int used;
    uint16_t seg;
    unsigned base_linear;
    unsigned code_len;
    unsigned code_off;
    unsigned relcnt;
    uint32_t file_off;
    char name[32];
    int active;         /* current overlay for its base segment range */
} OvDesc;

static OvDesc g_ovl[32];
static int g_ovl_n;
static int g_ovl_parsed;
static unsigned char *g_ovl_file[32];
static long g_ovl_file_len[32];

static uint16_t lin16(CPU *cpu, unsigned a)
{
    return (uint16_t)(cpu->mem[a] | (cpu->mem[a + 1] << 8));
}

static int same_base(int j, unsigned base_linear)
{
    return g_ovl[j].used && g_ovl[j].base_linear == base_linear;
}

static void overlays_parse(void)
{
    if (g_ovl_parsed || !g_cpu || !g_cpu->mem) return;
    g_ovl_parsed = 1;
    uint8_t *m = g_cpu->mem;
    unsigned count = lin16(g_cpu, OVL_DESC_LIN + OVL_COUNT_OFF);
    if (count > 30) count = 30;
    for (unsigned k = 0; k < count; k++) {
        unsigned eoff = OVL_DESC_LIN + OVL_TABLE_OFF + k * 16;
        uint16_t seg = lin16(g_cpu, eoff + 0);
        uint16_t p2  = lin16(g_cpu, eoff + 2);
        uint16_t w4  = lin16(g_cpu, eoff + 4);
        uint16_t fl  = lin16(g_cpu, eoff + 6);
        uint16_t size = lin16(g_cpu, eoff + 8);
        uint16_t relcnt = lin16(g_cpu, eoff + 10);
        (void)fl;
        if (!seg) break;
        OvDesc *d = &g_ovl[k];
        memset(d, 0, sizeof *d);
        d->used = 1;
        d->seg = seg;
        d->base_linear = (unsigned)seg * 16;
        d->code_len = (unsigned)size * 16;
        d->relcnt = relcnt;
        d->file_off = (uint32_t)w4 * 16;
        d->code_off = d->file_off + ((relcnt + 3u) / 4u) * 16u;
        /* filename: descriptor+2 points one byte before the ASCIIZ string */
        unsigned noff = OVL_DESC_LIN + p2 + 1;
        int i = 0;
        while (i < (int)sizeof d->name - 1 && m[noff + i]) {
            d->name[i] = (char)m[noff + i];
            i++;
        }
        d->name[i] = 0;
        /* cache the file */
        for (int prev = 0; prev < k; prev++)
            if (g_ovl[prev].used && !strcmp(g_ovl[prev].name, d->name)) {
                g_ovl_file[k] = g_ovl_file[prev];
                g_ovl_file_len[k] = g_ovl_file_len[prev];
                break;
            }
        if (!g_ovl_file[k]) {
            char path[1024];
            /* The game's overlay manager can rewrite descriptor names with a
               drive/root prefix ("C:\\GR.OVL" / "C:\\"); the host files sit
               next to SIMEARTH.EXE, so try the basename in g_game_dir too. */
            const char *base = d->name;
            for (const char *q = d->name; *q; q++)
                if (*q == '\\' || *q == '/' || *q == ':') base = q + 1;
            snprintf(path, sizeof path, "%s/%s", g_game_dir, base);
            FILE *f = fopen(path, "rb");
            if (!f) f = fopen(d->name, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long len = ftell(f);
                fseek(f, 0, SEEK_SET);
                unsigned char *buf = (unsigned char *)malloc((size_t)(len > 0 ? len : 1));
                if (buf && fread(buf, 1, (size_t)(len > 0 ? len : 0), f) == (size_t)(len > 0 ? len : 0)) {
                    g_ovl_file[k] = buf;
                    g_ovl_file_len[k] = len;
                } else {
                    free(buf);
                }
                fclose(f);
            }
            if (!g_ovl_file[k])
                fprintf(stderr, "[OVL] cannot load overlay file '%s' (dir '%s')\n", d->name, g_game_dir);
        }
    }
    g_ovl_n = (int)count;
    if (trace_enabled()) {
        trace_log("[OVL] %d overlay descriptors parsed:", g_ovl_n);
        for (int k = 0; k < g_ovl_n; k++)
            if (g_ovl[k].used)
                trace_log(" [%d:%s seg=%04X len=%X rel=%u]", k, g_ovl[k].name,
                          g_ovl[k].seg, g_ovl[k].code_len, g_ovl[k].relcnt);
        trace_log("\n");
    }
}

void overlay_load(CPU *cpu, int idx)
{
    if (idx < 0 || idx >= 32) return;
    overlays_parse();
    if (idx >= g_ovl_n || !g_ovl[idx].used) {
        fprintf(stderr, "[OVL] bad overlay index %d\n", idx);
        return;
    }
    OvDesc *d = &g_ovl[idx];
    if (!g_ovl_file[idx]) {
        fprintf(stderr, "[OVL] overlay %d file %s not available\n", idx, d->name);
        return;
    }
    /* Load code bytes at segment:0 (linear = seg*16), contiguous, padding
       past EOF with zeros (the final sections in a file end just short of a
       full paragraph). */
    unsigned char *dst = cpu->mem + d->base_linear;
    unsigned ncopy = d->code_len;
    if (d->code_off < (unsigned long)g_ovl_file_len[idx]) {
        long avail = g_ovl_file_len[idx] - (long)d->code_off;
        if ((unsigned)avail < ncopy) {
            memcpy(dst, g_ovl_file[idx] + d->code_off, (size_t)avail);
            memset(dst + avail, 0, ncopy - (unsigned)avail);
        } else {
            memcpy(dst, g_ovl_file[idx] + d->code_off, ncopy);
        }
    } else {
        memset(dst, 0, ncopy);
    }
    /* Apply the section's relocation records the way the DOS overlay manager
       does: each 4-byte record is (offset, segment) naming a word in the loaded
       block; the loader adds the program load segment.  We load the module at
       segment 0, so load_seg is 0 and relocated words are already correct; we
       still walk the records for validation/logging. */
    if (trace_enabled()) {
        unsigned bad = 0;
        for (unsigned i = 0; i < d->relcnt; i++) {
            long ro = (long)d->file_off + (long)i * 4;
            if (ro + 4 > g_ovl_file_len[idx]) { bad++; continue; }
            uint16_t off = (uint16_t)(g_ovl_file[idx][ro] | (g_ovl_file[idx][ro + 1] << 8));
            uint16_t sg = (uint16_t)(g_ovl_file[idx][ro + 2] | (g_ovl_file[idx][ro + 3] << 8));
            unsigned lin = (unsigned)sg * 16 + off;
            if (lin + 1 >= d->base_linear + d->code_len && !(lin >= 0 && lin < 0x110000)) bad++;
        }
        if (bad) trace_log("[OVL] %d odd relocation records in %s\n", bad, d->name);
    }
    /* Mark the descriptor loaded bit and make this the active overlay for its
       base range (overlays sharing a segment overwrite each other in DOS). */
    unsigned eoff = OVL_DESC_LIN + OVL_TABLE_OFF + (unsigned)idx * 16;
    cpu->mem[eoff + 7] |= 0x02;
    for (int j = 0; j < g_ovl_n; j++)
        if (j != idx && same_base(j, d->base_linear)) g_ovl[j].active = 0;
    d->active = 1;
    trace_log("[OVL] load %d %s at %04X:0000 (%u bytes)\n", idx, d->name, d->seg, d->code_len);
}

int recomp_overlay_active(unsigned addr)
{
    if (!g_ovl_parsed) return -1;
    for (int k = 0; k < g_ovl_n; k++) {
        if (!g_ovl[k].used || !g_ovl[k].active) continue;
        if (addr >= g_ovl[k].base_linear && addr < g_ovl[k].base_linear + g_ovl[k].code_len)
            return k;
    }
    return -1;
}

/* ---- DOS INT 21h ------------------------------------------------------- */

static uint16_t g_dta_seg = PSP_SEG, g_dta_off = 0x80;
static uint16_t g_alloc_next = 0x5FD0;   /* just above initial stack top 0x5FCD0 */
static int g_argc = 0;

static void dos_fail(CPU *cpu, uint16_t err)
{
    cpu->ax = err;
    cpu->flags |= FLAG_CF;
}

static void dos_ok(CPU *cpu)
{
    cpu->flags &= ~FLAG_CF;
}

static void dos_int21_impl(CPU *cpu)
{
    uint8_t ah = cpu->ah;
    switch (ah) {
        case 0x00:
        case 0x4C:
            trace_recent("terminate");
            fprintf(stderr, "[DOS] terminate (%02X) code=%d\n", ah, cpu->al);
#ifdef RECOMP_TRACE
            recomp_trace_dump("dos terminate");
#endif
            cpu->halted = 1;
            sim_terminate(cpu->al);
            break;
        case 0x01:
        case 0x07:
        case 0x08: {
            /* blocking char input */
            int ch = platform_wait_key();
            cpu->al = (uint8_t)ch;
            if (ah == 0x01) fputc(ch, stdout);
            break;
        }
        case 0x02:
            trace_log("[DOS] char out '%c'\n", (char)cpu->dl);
            break;
        case 0x09: {
            char buf[1024];
            read_dos_string(cpu, cpu->ds, cpu->dx, buf, sizeof buf);
            trace_log("[DOS] print '%s'\n", buf);
            break;
        }
        case 0x0A: {
            /* buffered input: DS:DX, [0]=max, [1]=len, [2..]=chars */
            uint32_t a = seg_off(cpu->ds, cpu->dx);
            uint8_t max = cpu->mem[a];
            int ch = platform_wait_key();
            cpu->mem[a + 1] = 1;
            cpu->mem[a + 2] = (uint8_t)ch;
            cpu->mem[a + 3] = 0x0D;
            cpu->dx = a;
            (void)max;
            break;
        }
        case 0x0B:
            cpu->al = platform_key_pending() ? 0xFF : 0x00;
            break;
        case 0x0E:
            cpu->al = 0;
            break;
        case 0x19:
            cpu->al = 2; /* C: */
            break;
        case 0x1A:
            g_dta_seg = cpu->ds;
            g_dta_off = cpu->dx;
            break;
        case 0x25: {
            uint8_t vec = cpu->al;
            g_vec_off[vec] = cpu->dx;
            g_vec_seg[vec] = cpu->ds;
            trace_log("[DOS] set vector %02X -> %04X:%04X\n", vec, cpu->ds, cpu->dx);
            break;
        }
        case 0x2F:
            cpu->bx = g_dta_off;
            cpu->es = g_dta_seg;
            break;
        case 0x35:
            cpu->bx = g_vec_off[cpu->al];
            cpu->es = g_vec_seg[cpu->al];
            break;
        case 0x2A: {
            time_t t = time(NULL);
            struct tm *tm = localtime(&t);
            cpu->cx = (uint16_t)(tm->tm_year + 1900);
            cpu->dx = (uint16_t)(((tm->tm_mon + 1) << 8) | tm->tm_mday);
            cpu->al = (uint8_t)tm->tm_wday;
            break;
        }
        case 0x2C: {
            time_t t = time(NULL);
            struct tm *tm = localtime(&t);
            cpu->cx = (uint16_t)((tm->tm_hour << 8) | tm->tm_min);
            cpu->dx = (uint16_t)((tm->tm_sec << 8) | 0);
            break;
        }
        case 0x30:
            /* MS-DOS 5.0 is enough for every startup check in this binary */
            cpu->ax = 0x0005;
            cpu->bx = 0;
            cpu->cx = 0;
            break;
        case 0x33: /* Ctrl-Break check */
            cpu->dl = 0;
            break;
        case 0x3C: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            FILE *f = open_game_file(name, "wb+");
            trace_log("[DOS] create '%s' -> %s\n", name, f ? "ok" : "fail");
            if (!f) { dos_fail(cpu, 3); break; }
            int h = fh_alloc(f);
            if (h < 0) { fclose(f); dos_fail(cpu, 4); break; }
            cpu->ax = (uint16_t)h;
            dos_ok(cpu);
            break;
        }
        case 0x3D: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            const char *mode = (cpu->al & 3) == 0 ? "rb" : "r+b";
            FILE *f = open_game_file(name, mode);
            if (!f && (cpu->al & 3)) f = open_game_file(name, "rb");
            trace_recent(ah==0x3C?"create":"open");
            trace_log("[DOS] open '%s' mode=%d -> %s\n", name, cpu->al, f ? "ok" : "fail");
#ifdef RECOMP_TRACE
            if (trace_enabled() && strstr(name, "falloc")) recomp_trace_dump("falloc open");
#endif
            if (!f) { dos_fail(cpu, 2); break; }
            int h = fh_alloc(f);
            if (h < 0) { fclose(f); dos_fail(cpu, 4); break; }
            cpu->ax = (uint16_t)h;
            dos_ok(cpu);
            break;
        }
        case 0x3E: {
            int h = cpu->bx;
            fh_close(h);
            dos_ok(cpu);
            break;
        }
        case 0x3F: {
            int h = cpu->bx;
            unsigned cnt = cpu->cx;
            uint32_t a = seg_off(cpu->ds, cpu->dx);
            FILE *f = fh_get(h);
            long got = 0;
            if (h == 0) {
                int ch = platform_wait_key();
                if (a < MEM_SIZE) cpu->mem[a] = (uint8_t)ch;
                got = 1;
            } else if (f) {
                got = (long)fread(cpu->mem + a, 1, cnt, f);
            }
            if (got < 0) got = 0;
            cpu->ax = (uint16_t)got;
            dos_ok(cpu);
            if (trace_enabled() && got != (long)cnt)
                trace_log("[DOS] read h=%d %u -> %ld\n", h, cnt, got);
            break;
        }
        case 0x40: {
            int h = cpu->bx;
            unsigned cnt = cpu->cx;
            uint32_t a = seg_off(cpu->ds, cpu->dx);
            long put = 0;
            FILE *f = fh_get(h);
            if (h == 1 || h == 2) {
                if (trace_enabled() && cnt < 300) {
                    fprintf(stderr, "[DOS] write h=%d: ", h);
                    for (unsigned i = 0; i < cnt; i++) {
                        uint8_t c = cpu->mem[a + i];
                        fputc((c >= 32 || c == '\n' || c == '\r' || c == '\t') ? c : '.', stderr);
                    }
                    fprintf(stderr, "\n");
                }
                fwrite(cpu->mem + a, 1, cnt, stdout);
                put = (long)cnt;
            } else if (f) {
                put = (long)fwrite(cpu->mem + a, 1, cnt, f);
            }
            cpu->ax = (uint16_t)put;
            dos_ok(cpu);
            break;
        }
        case 0x41: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            const char *base = strip_dos_path(name);
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", g_game_dir, base);
            if (remove(path) != 0 && remove(name) != 0) dos_fail(cpu, 2);
            else dos_ok(cpu);
            break;
        }
        case 0x42: {
            int h = cpu->bx;
            FILE *f = fh_get(h);
            if (!f) { dos_fail(cpu, 6); break; }
            long off = (long)(((uint32_t)cpu->cx << 16) | cpu->dx);
            int whence = (cpu->al == 0) ? SEEK_SET : (cpu->al == 1) ? SEEK_CUR : SEEK_END;
            if (fseek(f, off, whence) != 0) { dos_fail(cpu, 2); break; }
            long pos = ftell(f);
            cpu->ax = (uint16_t)(pos & 0xFFFF);
            cpu->dx = (uint16_t)(((unsigned long)pos >> 16) & 0xFFFF);
            dos_ok(cpu);
            break;
        }
        case 0x43: {
            if (cpu->al == 0) { cpu->cx = 0; dos_ok(cpu); }
            else { dos_ok(cpu); }
            break;
        }
        case 0x44: {
            if (cpu->al == 0) { cpu->dx = (cpu->bx < 5) ? 0x80D3 : 0; dos_ok(cpu); }
            else { dos_ok(cpu); }
            break;
        }
        case 0x47: {
            /* get current directory: return "\" at DS:SI */
            uint32_t a = seg_off(cpu->ds, cpu->si);
            if (a + 2 < MEM_SIZE) { cpu->mem[a] = '\\'; cpu->mem[a + 1] = 0; }
            cpu->ax = 0x0100;
            dos_ok(cpu);
            break;
        }
        case 0x48: {
            unsigned paras = cpu->bx;
            trace_recent("int21_48");
            trace_log("[DOS] int21/48 request %u paras (free %u)\n", paras,
                      (unsigned)(TOP_SEG - g_alloc_next));
            if (paras == 0) {
                /* query largest block in paragraphs */
                cpu->bx = (uint16_t)(TOP_SEG - g_alloc_next);
                dos_ok(cpu);
                break;
            }
            if (g_alloc_next + paras > TOP_SEG) {
                cpu->bx = (uint16_t)(TOP_SEG - g_alloc_next);
                trace_log("[DOS] int21/48 FAIL ask=%u largest=%04X\n", paras, cpu->bx);
                dos_fail(cpu, 8);
                break;
            }
            cpu->ax = g_alloc_next;
            g_alloc_next = (uint16_t)(g_alloc_next + paras);
            trace_recent("alloc");
            trace_log("[DOS] alloc %u paras -> seg %04X (next %04X)\n", paras, cpu->ax, g_alloc_next);
            dos_ok(cpu);
            break;
        }
        case 0x49:
            trace_log("[DOS] int21/49 free seg=%04X\n", cpu->es);
            dos_ok(cpu);
            break;
        case 0x4A:
            trace_recent("int21_4A");
            trace_log("[DOS] int21/4A resize seg=%04X paras=%u\n", cpu->es, cpu->bx);
            dos_ok(cpu);
            break;
        case 0x62:
            cpu->bx = PSP_SEG;
            break;
        case 0x4E:
        case 0x4F: {
            trace_log("[DOS] find %s '%s' -> none\n", ah == 0x4E ? "first" : "next", "");
            dos_fail(cpu, 18);
            break;
        }
        default:
            if (!g_unhandled_int21[ah]++) {
                trace_log("[DOS] unhandled INT 21h AH=%02X (ax=%04X bx=%04X cx=%04X dx=%04X)\n",
                          ah, cpu->ax, cpu->bx, cpu->cx, cpu->dx);
            }
            dos_ok(cpu);
            break;
    }
}

/* ---- BIOS / mouse / timer --------------------------------------------- */

static uint8_t g_video_mode = 0x03;

static void bios_int10_impl(CPU *cpu)
{
    switch (cpu->ah) {
        case 0x00:
            g_video_mode = cpu->al;
            video_set_mode(cpu->al);
            trace_log("[INT10] set mode %02X\n", cpu->al);
            break;
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x06:
        case 0x07:
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0C:
        case 0x0D:
            /* text/cursor/graphics primitives: logged only */
            trace_log("[INT10] AH=%02X AL=%02X\n", cpu->ah, cpu->al);
            break;
        case 0x0F:
            cpu->al = g_video_mode;
            cpu->ah = (g_video_mode == 0x13 || g_video_mode == 0x0D) ? 40 : 80;
            cpu->bh = 0;
            break;
        case 0x10:
            trace_log("[INT10] palette AH=10 AL=%02X BX=%04X CX=%04X\n", cpu->al, cpu->bx, cpu->cx);
            break;
        case 0x11:
            trace_log("[INT10] chargen AH=11 AL=%02X\n", cpu->al);
            break;
        case 0x12:
            if (cpu->bl == 0x10) { /* get EGA info */
                cpu->bh = 0;       /* colour mode */
                cpu->bl = 3;       /* 256K */
                cpu->cx = 0;
            } else {
                trace_log("[INT10] AH=12 BL=%02X\n", cpu->bl);
            }
            break;
        case 0x13:
            trace_log("[INT10] write string\n");
            break;
        case 0x1A:
            if (cpu->al == 0x00) {
                cpu->al = 0x1A;
                cpu->bl = 0x08; /* VGA colour */
                cpu->bh = 0;
            }
            break;
        case 0x1B:
            /* get state table: return AL=1B */
            break;
        default:
            trace_log("[INT10] unhandled AH=%02X AL=%02X\n", cpu->ah, cpu->al);
            break;
    }
}

static uint16_t g_key_pending;
static int g_wait_hook(void);

static void bios_int16_impl(CPU *cpu)
{
    if (cpu->ah == 0x01 || cpu->ah == 0x11) {
        /* Peek: keep a pending key until the guest consumes it with AH=00/10. */
        if (!g_key_pending) {
            int k = platform_pop_key();
            if (k >= 0) g_key_pending = (uint16_t)k;
        }
        if (g_key_pending) { cpu->ax = g_key_pending; cpu->flags &= ~FLAG_ZF; }
        else { cpu->ax = 0; cpu->flags |= FLAG_ZF; }
    } else if (cpu->ah == 0x00 || cpu->ah == 0x10) {
        int ch;
        if (g_key_pending) { ch = g_key_pending; g_key_pending = 0; }
        else ch = platform_wait_key();
        cpu->ax = (uint16_t)ch;
        cpu->flags &= ~FLAG_ZF;
    } else if (cpu->ah == 0x02) {
        cpu->al = 0;
    } else if (cpu->ah == 0x12) {
        cpu->al = 0;
    } else {
        trace_log("[INT16] unhandled AH=%02X\n", cpu->ah);
    }
}

/* Mouse: INT 33h.  State is in device units the game sets with functions 7/8;
 * platform_mouse gives host coordinates in the game's video pixels. */
static int g_mx_min, g_mx_max = 639, g_my_min, g_my_max = 199;
static int g_m_lastx, g_m_lasty;
static int g_m_prev;
static int g_m_press[2], g_m_rel[2];
static int g_m_fn[0x40];
/* INT 33h function 0Ch user event handler (called by the driver on events). */
static uint16_t g_mouse_cb_mask, g_mouse_cb_off, g_mouse_cb_seg;
static int g_mouse_cb_busy, g_mouse_cb_init;
static int g_mouse_cb_prev, g_mouse_cb_lx, g_mouse_cb_ly;

static void mouse_map_coords(int hx, int hy, int *x, int *y)
{
    int bw = g_mx_max > 0 ? (g_mx_max + 1) : 640;
    int bh = g_my_max > 0 ? (g_my_max + 1) : 350;
    int xx = g_mx_min + (int)((long)hx * (bw - g_mx_min) / 640);
    int yy = g_my_min + (int)((long)hy * (bh - g_my_min) / 350);
    if (xx < g_mx_min) xx = g_mx_min;
    if (xx > g_mx_max) xx = g_mx_max;
    if (yy < g_my_min) yy = g_my_min;
    if (yy > g_my_max) yy = g_my_max;
    *x = xx; *y = yy;
}

static void mouse_note_buttons(int hb)
{
    for (int i = 0; i < 2; i++) {
        int mask = 1 << i;
        if ((hb & mask) && !(g_m_prev & mask)) g_m_press[i]++;
        if (!(hb & mask) && (g_m_prev & mask)) g_m_rel[i]++;
    }
    g_m_prev = hb;
}

static int g_timer_irq_busy;
static unsigned long g_timer_irq_last;

/* Deliver the guest's INT 08h hook at the BIOS 18.2 Hz rate.  Observed game
 * paths install 1692:05F0 at vector 08 via INT 21h/AH=25h; its handler keeps
 * the game timer counter (CS:0127/0129) and per-tick animation/simulation
 * state moving, and chains to the old vector at the end.  Run it on the main
 * thread at lifted-function boundaries and restore registers/stack afterward,
 * keeping the handler's memory side effects. */
static void timer_irq_poll(CPU *cpu)
{
    if (g_timer_irq_busy || !cpu) return;
    uint16_t off = g_vec_off[0x08], seg = g_vec_seg[0x08];
    if (!off) return;
    unsigned long now = vga_ticks();
    if (g_timer_irq_last == 0) { g_timer_irq_last = now; return; }
    if (now == g_timer_irq_last) return;
    unsigned long ticks = now - g_timer_irq_last;
    if (ticks > 4) { ticks = 4; g_timer_irq_last = now - ticks; }
    while (ticks--) {
        g_timer_irq_last++;
        CPU saved = *cpu;
        g_timer_irq_busy = 1;
        push16(cpu, (uint16_t)(cpu->flags | 0x0002));
        push16(cpu, cpu->cs);
        push16(cpu, 0xFFFF);
        recomp_dispatch(cpu, seg, off);
        *cpu = saved;
        g_timer_irq_busy = 0;
        if (cpu->halted) return;
    }
}

static void mouse_poll_callbacks(CPU *cpu)
{
    if (g_mouse_cb_busy || !g_mouse_cb_seg || !g_mouse_cb_mask) return;
    int hx, hy, hb, x, y;
    platform_mouse(&hx, &hy, &hb);
    mouse_map_coords(hx, hy, &x, &y);
    if (!g_mouse_cb_init) {
        g_mouse_cb_init = 1;
        g_mouse_cb_prev = hb; g_mouse_cb_lx = x; g_mouse_cb_ly = y;
        return;
    }
    unsigned ev = 0;
    if (x != g_mouse_cb_lx || y != g_mouse_cb_ly) ev |= 0x0001;
    if ((hb & 1) && !(g_mouse_cb_prev & 1)) ev |= 0x0002;
    if (!(hb & 1) && (g_mouse_cb_prev & 1)) ev |= 0x0004;
    if ((hb & 2) && !(g_mouse_cb_prev & 2)) ev |= 0x0008;
    if (!(hb & 2) && (g_mouse_cb_prev & 2)) ev |= 0x0010;
    if ((ev & g_mouse_cb_mask) == 0) return;
    /* Update polled button counts too, then call the user handler as a far
       call whose return address is our C-unwind sentinel. */
    mouse_note_buttons(hb);
    g_mouse_cb_lx = x; g_mouse_cb_ly = y; g_mouse_cb_prev = hb;
    CPU saved = *cpu;
    g_mouse_cb_busy = 1;
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    cpu->ax = (uint16_t)(ev & g_mouse_cb_mask);
    cpu->bx = (uint16_t)hb;
    cpu->cx = (uint16_t)x;
    cpu->dx = (uint16_t)y;
    recomp_dispatch(cpu, g_mouse_cb_seg, g_mouse_cb_off);
    *cpu = saved;
    g_mouse_cb_busy = 0;
}

static void mouse_int33_impl(CPU *cpu)
{
    if (cpu->ax < 0x40) g_m_fn[cpu->ax]++;
    int hx, hy, hb;
    platform_mouse(&hx, &hy, &hb);
    int x, y;
    mouse_map_coords(hx, hy, &x, &y);
    mouse_note_buttons(hb);
    switch (cpu->ax) {
        case 0x0000:
            cpu->ax = 0xFFFF;
            cpu->bx = 2;
            g_mx_min = g_my_min = 0;
            g_mx_max = 639; g_my_max = 199;
            break;
        case 0x0001: case 0x0002: break;
        case 0x0003:
            cpu->bx = (uint16_t)hb;
            cpu->cx = (uint16_t)x;
            cpu->dx = (uint16_t)y;
            break;
        case 0x0004: break;
        case 0x0005: case 0x0006: {
            int i = cpu->bx & 1;
            int press = cpu->ax == 0x0005;
            cpu->ax = (uint16_t)hb;
            cpu->bx = (uint16_t)(press ? g_m_press[i] : g_m_rel[i]);
            cpu->cx = (uint16_t)x;
            cpu->dx = (uint16_t)y;
            if (press) g_m_press[i] = 0; else g_m_rel[i] = 0;
            break;
        }
        case 0x0007:
            g_mx_min = cpu->cx; g_mx_max = cpu->dx;
            trace_log("[MOUSE] x range %d..%d\n", g_mx_min, g_mx_max);
            break;
        case 0x0008:
            g_my_min = cpu->cx; g_my_max = cpu->dx;
            trace_log("[MOUSE] y range %d..%d\n", g_my_min, g_my_max);
            break;
        case 0x000C:
            g_mouse_cb_mask = cpu->cx;
            g_mouse_cb_off = cpu->dx;
            g_mouse_cb_seg = cpu->es;
            trace_log("[MOUSE] user handler %04X:%04X mask %04X\n",
                      g_mouse_cb_seg, g_mouse_cb_off, g_mouse_cb_mask);
            break;
        case 0x000F: case 0x0013: case 0x0014: case 0x0024:
            break;
        case 0x000B:
            cpu->cx = (uint16_t)(int16_t)(x - g_m_lastx);
            cpu->dx = (uint16_t)(int16_t)(y - g_m_lasty);
            g_m_lastx = x; g_m_lasty = y;
            break;
        default:
            trace_log("[MOUSE] unhandled AX=%04X\n", cpu->ax);
            break;
    }
}

void int_handler(CPU *cpu, int vec)
{
    g_int_calls[vec & 0xFF]++;
    video_tick_registers(cpu);
    platform_ui_poll(cpu);
    switch (vec) {
        case 0x21: dos_int21_impl(cpu); break;
        case 0x10: bios_int10_impl(cpu); break;
        case 0x16: bios_int16_impl(cpu); break;
        case 0x33: mouse_int33_impl(cpu); break;
        case 0x1A: {
            unsigned long t = vga_ticks();
            cpu->cx = (uint16_t)(t >> 16);
            cpu->dx = (uint16_t)t;
            cpu->al = 0;
            break;
        }
        case 0x03:
            trace_log("[INT] breakpoint\n");
            cpu->halted = 1;
            break;
        default:
            trace_log("[INT %02X] AH=%02X (unhandled)\n", vec, cpu->ah);
            break;
    }
}

void dos_int21(CPU *cpu)  { int_handler(cpu, 0x21); }
void bios_int10(CPU *cpu) { int_handler(cpu, 0x10); }
void bios_int16(CPU *cpu){ int_handler(cpu, 0x16); }
void mouse_int33(CPU *cpu){ int_handler(cpu, 0x33); }

/* ---- port I/O ---------------------------------------------------------- */

static uint8_t g_seq_idx, g_gc_idx, g_crtc_idx;
static uint8_t g_pit_latch_lo, g_pit_latch_hi;
static int g_pit_hi;
static uint16_t g_pit_counter;
/* PC speaker / PIT channel 2 state (ports 0x42, 0x43, 0x61). */
static uint8_t g_port61 = 0x20;
static int g_pit2_wait_hi;
static uint8_t g_pit2_lo;
static unsigned g_pit2_div = 0x1000;
static uint8_t g_pit2_ctl;
static int g_speaker_trace_count;

static void speaker_refresh(void)
{
    /* bit0 gates PIT channel 2, bit1 enables the speaker path; sound needs both */
    int on = ((g_port61 & 0x03) == 0x03);
    unsigned freq = g_pit2_div ? (1193182u / g_pit2_div) : 291u;
    audio_set_speaker(on, freq);
}

static uint16_t pit_counter(void)
{
    unsigned long long t = (unsigned long long)host_ms() * 1193182ULL / 1000ULL;
    return (uint16_t)(0xFFFFu - (uint16_t)(t & 0xFFFFu));
}

static int is_video_port(uint16_t port)
{
    switch (port) {
        case 0x3C0: case 0x3C1: case 0x3C2: case 0x3C4: case 0x3C5:
        case 0x3C7: case 0x3C8: case 0x3C9: case 0x3CE: case 0x3CF:
        case 0x3D4: case 0x3D5: case 0x3D8: case 0x3D9: case 0x3DA:
        /* Hercules/alternate-display adapters: CRTC 3B4/3B5, mode/status
           3B8/3BA and configuration 3BF (Hercules Graphics Card); 3D8/3D9
           are the CGA mode/colour-select registers. */
        case 0x3B4: case 0x3B5: case 0x3B8: case 0x3BA: case 0x3BF:
            return 1;
    }
    return 0;
}

uint8_t port_in8(CPU *cpu, uint16_t port)
{
    if (is_video_port(port)) return video_port_in8(cpu, port);
    switch (port) {
        case 0x40:
            if (!g_pit_hi) {
                g_pit_counter = pit_counter();
                g_pit_hi = 1;
                return (uint8_t)g_pit_counter;
            } else {
                g_pit_hi = 0;
                return (uint8_t)(g_pit_counter >> 8);
            }
        case 0x60: { /* keyboard data port: our controller never sends raw */
            return 0;
        }
        case 0x61: return g_port61;
        case 0x64: return 0x14; /* keyboard controller status */
        case 0x20: case 0x21: case 0xA0: case 0xA1:
            return 0;
        default:
            trace_log("[PORT] in  %04X\n", port);
            return 0xFF;
    }
}

void port_out8(CPU *cpu, uint16_t port, uint8_t val)
{
    if (is_video_port(port)) { video_port_out8(cpu, port, val); return; }
    switch (port) {
        case 0x43:
            if ((val & 0xC0) == 0) { g_pit_counter = pit_counter(); g_pit_hi = 0; }
            else if ((val & 0xC0) == 0x80) { g_pit2_ctl = val; g_pit2_wait_hi = 0; }
            if (trace_enabled()) trace_log("[PIT] ctrl %02X\n", val);
            break;
        case 0x40:
            /* PIT channel 0 count write: timing is derived from host time, so
               the reload value is accepted without changing the tick source. */
            break;
        case 0x42:
            if (!g_pit2_wait_hi) {
                g_pit2_lo = val;
                g_pit2_wait_hi = 1;
            } else {
                g_pit2_div = ((unsigned)val << 8) | g_pit2_lo;
                if (g_pit2_div == 0) g_pit2_div = 65536u;
                g_pit2_wait_hi = 0;
                speaker_refresh();
                if (trace_enabled() && g_speaker_trace_count++ < 40)
                    trace_log("[PIT] ch2 divisor=%u\n", g_pit2_div);
            }
            break;
        case 0x61:
            g_port61 = val;
            speaker_refresh();
            if (trace_enabled() && g_speaker_trace_count++ < 40)
                trace_log("[PIT] port61=%02X\n", val);
            break;
        case 0x20: case 0x21: case 0xA0: case 0xA1: case 0x64:
            break; /* PIC/keyboard: accepted silently */
        default:
            trace_log("[PORT] out %04X <- %02X\n", port, val);
            break;
    }
}

uint16_t port_in16(CPU *cpu, uint16_t port)
{
    uint16_t lo = port_in8(cpu, port);
    return (uint16_t)(lo | (port_in8(cpu, (uint16_t)(port + 1)) << 8));
}

void port_out16(CPU *cpu, uint16_t port, uint16_t val)
{
    port_out8(cpu, port, (uint8_t)val);
    port_out8(cpu, (uint16_t)(port + 1), (uint8_t)(val >> 8));
}

/* ---- image loader ------------------------------------------------------ */

int sim_load_image(CPU *cpu, const char *path)
{
    g_cpu = cpu;
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return -1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = (unsigned char *)malloc((size_t)sz);
    if (!file) { fclose(f); return -1; }
    if (fread(file, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(file); return -1; }
    fclose(f);
    if (sz < 0x1C || file[0] != 'M' || file[1] != 'Z') {
        fprintf(stderr, "not an MZ file\n"); free(file); return -1;
    }
    uint16_t reloc_cnt = (uint16_t)(file[6] | (file[7] << 8));
    uint16_t reloc_off = (uint16_t)(file[0x18] | (file[0x19] << 8));
    uint16_t hdr_para = (uint16_t)(file[8] | (file[9] << 8));
    unsigned long img_off = (unsigned long)hdr_para * 16;
    if (img_off >= (unsigned long)sz) { fprintf(stderr, "bad MZ header\n"); free(file); return -1; }
    long img_sz = sz - (long)img_off;
    if (img_sz > MEM_SIZE) { fprintf(stderr, "image too large\n"); free(file); return -1; }
    memcpy(cpu->mem, file + img_off, (size_t)img_sz);
    /* Load segment is 0, so every MZ relocation adds 0; validate the table
       range anyway so a malformed image is rejected like DOS would. */
    if ((unsigned long)reloc_off + (unsigned long)reloc_cnt * 4ul > img_off) {
        fprintf(stderr, "bad MZ relocation table\n"); free(file); return -1;
    }
    for (uint16_t i = 0; i < reloc_cnt; i++) {
        unsigned long ro = (unsigned long)reloc_off + (unsigned long)i * 4ul;
        uint16_t off = (uint16_t)(file[ro] | (file[ro + 1] << 8));
        uint16_t seg = (uint16_t)(file[ro + 2] | (file[ro + 3] << 8));
        unsigned long lin = (unsigned long)seg * 16ul + off;
        if (lin + 1 >= (unsigned long)img_sz) {
            fprintf(stderr, "bad MZ relocation entry %u\n", i); free(file); return -1;
        }
    }
    free(file);

    /* PSP + environment, like Dinopark's loader (image at linear 0, loadseg 0) */
    uint32_t psp = seg_off(PSP_SEG, 0), env = seg_off(ENV_SEG, 0);
    memset(&cpu->mem[psp], 0, 0x100);
    cpu->mem[psp + 0x00] = 0xCD; cpu->mem[psp + 0x01] = 0x20;
    cpu->mem[psp + 0x02] = TOP_SEG & 0xFF; cpu->mem[psp + 0x03] = TOP_SEG >> 8;
    cpu->mem[psp + 0x2C] = ENV_SEG & 0xFF; cpu->mem[psp + 0x2D] = ENV_SEG >> 8;
    cpu->mem[psp + 0x80] = 0; cpu->mem[psp + 0x81] = 0x0D;
    static const char *const envv[] = {
        "COMSPEC=C:\\COMMAND.COM", "PATH=C:\\DOS", "PROMPT=$p$g",
    };
    static const char progpath[] = "C:\\SIMEARTH\\SIMEARTH.EXE";
    memset(&cpu->mem[env], 0, 0x400);
    uint32_t e = env;
    for (size_t i = 0; i < sizeof envv / sizeof *envv; i++) {
        size_t n = strlen(envv[i]) + 1;
        memcpy(&cpu->mem[e], envv[i], n); e += n;
    }
    cpu->mem[e++] = 0;
    cpu->mem[e++] = 1; cpu->mem[e++] = 0;
    memcpy(&cpu->mem[e], progpath, sizeof progpath);

    /* default vectors: INT 33 present; others zero unless our runtime handles */
    memset(g_vec_seg, 0, sizeof g_vec_seg);
    memset(g_vec_off, 0, sizeof g_vec_off);
    g_vec_seg[0x33] = 0xC000; g_vec_off[0x33] = 0x0100;

    /* MZ initial registers for load_seg 0 */
    cpu->cs = 0x29D9;
    cpu->ip = 0x035F;
    cpu->ss = 0x5E8D;
    cpu->sp = 0x1400;
    cpu->ds = PSP_SEG;
    cpu->es = PSP_SEG;
    printf("loaded %ld image bytes at linear 0; entry %04X:%04X SS:SP %04X:%04X DS=%04X\n",
           img_sz, cpu->cs, cpu->ip, cpu->ss, cpu->sp, cpu->ds);
    return 0;
}

void recomp_div0(const char *kind)
{
    static int fired;
    if (fired++ < 16)
        fprintf(stderr, "[DIV0] guest %s fault at CS:IP %04X:%04X\n", kind,
                g_cpu ? g_cpu->cs : 0, g_cpu ? g_cpu->ip : 0);
}

void catz_div0(const char *kind)
{
    recomp_div0(kind);
}

/* memory hooks are in video.c; the default fallback flat write/read path in
   cpu.h is used for all non-VGA addresses when RECOMP_MEM_HOOK is defined. */

/* dump helpers used by main/watchdog */
void runtime_report(CPU *cpu)
{
    note_vector_dump();
    video_port_report();
    audio_report();
    fprintf(stderr, "[MOUSE] INT33 funcs:");
    for (int i = 0; i < 0x40; i++) if (g_m_fn[i]) fprintf(stderr, " %02X=%d", i, g_m_fn[i]);
    fprintf(stderr, "\n");
    (void)cpu;
}

/* platform_wait_key / platform_pop_key / platform_mouse live in main.c */
