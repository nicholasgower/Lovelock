/*
 * runtime_selftest.c - game-free unit tests for the DOS/BIOS runtime in
 * src/recomp/runtime16.c (plus src/recomp/video.c integration and the pure
 * ui_geometry.h helpers).
 *
 * Built and run by tools/run_runtime_selftest.py from a fresh sandbox under
 * work/runtime_selftest/run with a synthetic read-only game directory at
 * work/runtime_selftest/game (path in RUNTIME_SELFTEST_GAME_DIR).  No lifted
 * game code or original SimEarth files are used.
 *
 * Coverage:
 *   - MZ loader init, virtual low-memory IVT/BDA, BDA tick dword updates;
 *   - INT 21h misc services, vector 25h/35h, memory allocation, date/time;
 *   - pure keymap.h host->guest translation (HID scans, shifted/non-US
 *     Unicode to CP437, SSAA remap parser/loader/error diagnostics);
 *   - built-in F000:E0xx vector dispatch, software INT frames, guest handler
 *     dispatch, INT 03/24/10/16/1A, INT 09 keyboard IRQ + BDA ring/shift flags;
 *   - DOS file handles (create/open/read/write/seek/close, limit, reuse,
 *     unbuffered visibility, close-on-terminate), cwd/game-dir fallback and
 *     write/delete traversal isolation, wildcard find-first/next DTA records;
 *   - INT 33 mouse range mapping/clamping, motion counters, press/release
 *     counters, AX=0Ch callback event masks/dispatch, and window-client to
 *     guest-pixel geometry helpers (including native-size fitting);
 *   - INT 10h mode/BDA/font-info/EGA-info services, runtime port routing to
 *     the planar EGA/HGC registers and memory hook, and BMP snapshot output;
 *   - self-modifying 2-byte 8-bit ALU dispatch (AND/OR/XOR/NOT/NEG register
 *     forms selected at run time from guest code bytes);
 *   - vga_ticks 18.2 Hz conversion with SIMEARTH_TIME_SCALE clamping, INT 1Ah
 *     tick readback and INT 08h timer catch-up capping;
 *   - PIT channel 2/port 61 PC-speaker divisor/frequency updates.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "recomp/host/host_path.h"
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/audio_mixer.h"
#include "recomp/enhancements.h"
#include "recomp/crash_report.h"
#include "recomp/file_dialog.h"
#include "recomp/host/assist.h"
#include "recomp/host/event_log.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/guest_speed.h"
#include "recomp/host/guest_state.h"
#include "recomp/host/guest_wheel.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_txn.h"
#include "recomp/ui_geometry.h"
#include "recomp/keymap.h"
#include "recomp/bios_font.h"
#include "recomp_symbols.h"
#include <time.h>
#ifdef _WIN32
#include <sys/utime.h>
#define utimbuf _utimbuf
#define utime _utime
#else
#include <utime.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <setjmp.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

void sim_set_exit_jmp(jmp_buf *jb);

static int g_checks;
static int g_failures;

static void check_impl(const char *what, int cond, const char *file, int line)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("FAIL %s:%d: %s\n", file, line, what);
    }
}
#define CHECK(cond) check_impl(#cond, (cond) != 0, __FILE__, __LINE__)

/* ---- host file helpers -------------------------------------------------- */
static int host_read_file(const char *path, void *buf, size_t cap, size_t *out_n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    if (out_n) *out_n = n;
    return 1;
}

static int host_file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int host_write_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t w = fwrite(data, 1, n, f);
    fclose(f);
    return w == n;
}

static int host_file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long n = ftell(f);
    fclose(f);
    return (int)n;
}

static uint16_t rd16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---- environment helpers ------------------------------------------------ */
static void set_env(const char *name, const char *val)
{
#ifdef _WIN32
    (void)_putenv_s(name, val ? val : "");
#else
    if (val && *val) setenv(name, val, 1);
    else unsetenv(name);
#endif
}

/* ---- runtime/platform stubs -------------------------------------------- */
static uint8_t g_mem[MEM_SIZE];
static CPU g_cpu;

/* Keyboard event queue fed to platform_next_key_event(). */
static uint16_t g_keyq[64];
static int g_keyq_head, g_keyq_tail;
static int g_unexpected_wait_key;

static void queue_key(uint16_t ax)
{
    if (g_keyq_tail < (int)(sizeof g_keyq / sizeof g_keyq[0]))
        g_keyq[g_keyq_tail++] = ax;
}

static void clear_keys(void)
{
    g_keyq_head = g_keyq_tail = 0;
    g_unexpected_wait_key = 0;
}

int platform_next_key_event(uint16_t *ax)
{
    if (g_keyq_head >= g_keyq_tail) return 0;
    if (ax) *ax = g_keyq[g_keyq_head++];
    return 1;
}

int platform_wait_key(void)
{
    /* Tests pre-queue keys; an empty wait is recorded then returns 0 (which
       still terminates because keyboard_deliver_event inserts a 0 key). */
    g_unexpected_wait_key++;
    return 0;
}

static void platform_ui_poll_stub(CPU *cpu) { (void)cpu; }
void platform_ui_poll(CPU *cpu) { platform_ui_poll_stub(cpu); }
void platform_file_dialog_begin(void) {}
void platform_file_dialog_leave(void) {}
void *platform_main_window_handle(void) { return NULL; }

/* Host mouse state returned by platform_mouse(). */
static int g_host_mx = 320, g_host_my = 175, g_host_mb = 0;
void platform_mouse(int *x, int *y, int *buttons)
{
    if (x) *x = g_host_mx;
    if (y) *y = g_host_my;
    if (buttons) *buttons = g_host_mb;
}
/* Wheel events are queued by tests through queue_wheel() below. */
static int g_wheelq_x[8], g_wheelq_y[8], g_wheelq_d[8];
static int g_wheelq_head, g_wheelq_tail;
int platform_next_wheel_event(int *x, int *y, int *delta)
{
    if (g_wheelq_head >= g_wheelq_tail) return 0;
    int i = g_wheelq_head++;
    if (x) *x = g_wheelq_x[i];
    if (y) *y = g_wheelq_y[i];
    if (delta) *delta = g_wheelq_d[i];
    return 1;
}
static void clear_wheels(void)
{
    g_wheelq_head = g_wheelq_tail = 0;
}
static void queue_wheel(int x, int y, int delta)
{
    if (g_wheelq_head == g_wheelq_tail) g_wheelq_head = g_wheelq_tail = 0;
    if (g_wheelq_tail >= (int)(sizeof g_wheelq_x / sizeof g_wheelq_x[0]))
        return;
    g_wheelq_x[g_wheelq_tail] = x;
    g_wheelq_y[g_wheelq_tail] = y;
    g_wheelq_d[g_wheelq_tail] = delta;
    g_wheelq_tail++;
    runtime_wheel_notify();
}

/* Dispatch recorder / simulated guest handlers. */
static int g_disp_count;
static unsigned g_disp_seg, g_disp_off;
static uint16_t g_disp_ax, g_disp_bx, g_disp_cx, g_disp_dx;
static uint16_t g_disp_flags, g_disp_sp, g_disp_cs;
static uint16_t g_disp_frame_ip, g_disp_frame_cs, g_disp_frame_flags;
static int g_disp_if_violations;
static int g_disp_chain_kbd_builtin;
static int g_disp_timer_mode;
static unsigned long g_timer_disp_count;

static void reset_dispatch(void)
{
    g_disp_count = 0;
    g_disp_seg = g_disp_off = 0;
    g_disp_ax = g_disp_bx = g_disp_cx = g_disp_dx = 0;
    g_disp_flags = g_disp_sp = g_disp_cs = 0;
    g_disp_frame_ip = g_disp_frame_cs = g_disp_frame_flags = 0;
    g_disp_if_violations = 0;
    g_disp_chain_kbd_builtin = 0;
    g_disp_timer_mode = 0;
    g_timer_disp_count = 0;
}

/* Live window drag test: stand in for the guest redraw callback by painting
 * the rectangle the dragged window was hiding. */
static int g_disp_drag_paint;
static int g_disp_drag_cursor_calls;

int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{
    if (g_disp_drag_paint) {
        if (seg == 0x1692 && (off == 0x02A5 || off == 0x01E8))
            g_disp_drag_cursor_calls++;
        if (seg == 0x1B26 && off == 0x048E)
            for (int y = 100; y < 140; y++)
                for (int x = 200; x < 264; x++)
                    video_write_index(cpu, x, y, 3);
    }
    g_disp_count++;
    g_disp_seg = seg;
    g_disp_off = off;
    g_disp_ax = cpu->ax;
    g_disp_bx = cpu->bx;
    g_disp_cx = cpu->cx;
    g_disp_dx = cpu->dx;
    g_disp_flags = cpu->flags;
    g_disp_sp = cpu->sp;
    g_disp_cs = cpu->cs;
    if (cpu->flags & FLAG_IF) g_disp_if_violations++;
    g_disp_frame_ip = mem_read16(cpu, cpu->ss, cpu->sp);
    g_disp_frame_cs = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2));
    g_disp_frame_flags = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    if (g_disp_timer_mode) {
        g_timer_disp_count++;
        if (cpu->mem) cpu->mem[0x18000] = (uint8_t)(cpu->mem[0x18000] + 1);
    }
    if (g_disp_chain_kbd_builtin) {
        /* Simulate the guest INT 09h hook chaining to the saved old BIOS
           vector (F000:E009), which pushes the key and consumes the frame. */
        (void)runtime_dispatch_builtin(cpu, 0xF000u, 0xE009u);
    }
    return 0;
}

/* Audio stub: records PC-speaker updates and master mute/volume state. */
static int g_spk_calls;
static int g_spk_on;
static unsigned g_spk_freq;
static unsigned g_mute_source_state;
static int g_master_mute_calls;
static float g_master_gain_state = 1.0f;
void audio_set_speaker(int on, unsigned freq)
{
    g_spk_calls++;
    g_spk_on = on;
    g_spk_freq = freq;
}
void audio_set_master_volume(float gain) { g_master_gain_state = gain; }
void audio_set_mute_source(unsigned source, int on)
{
    g_master_mute_calls++;
    g_mute_source_state = on ? g_mute_source_state | source
                             : g_mute_source_state & ~source;
}
unsigned audio_mute_sources(void) { return g_mute_source_state; }
void audio_set_master_mute(int mute)
{
    audio_set_mute_source(AUDIO_MUTE_USER, mute);
}
int audio_get_master_mute(void) { return (g_mute_source_state & AUDIO_MUTE_USER) != 0; }
static int g_reference_synth;
void audio_set_reference_synth(int on) { g_reference_synth = on; }
int audio_get_reference_synth(void) { return g_reference_synth; }
static AudioPcmHookFn g_audio_pcm_hook_fn;
static void *g_audio_pcm_hook_user;
static int g_audio_pcm_hook_sets;
int audio_set_pcm_hook(AudioPcmHookFn fn, void *user)
{
    g_audio_pcm_hook_fn = fn;
    g_audio_pcm_hook_user = user;
    g_audio_pcm_hook_sets++;
    return 0;
}
void audio_report(void) { }
int audio_sound_port_in8(uint16_t port, uint8_t *val)
{
    if (port == 0x388 || port == 0x220 || port == 0xC0) {
        if (val) *val = 0;
        return 1;
    }
    return 0;
}
int audio_sound_port_out8(uint16_t port, uint8_t val)
{
    (void)val;
    if (port == 0x388 || port == 0x389 ||
        (port >= 0x220 && port <= 0x22F) || port == 0xC0 || port == 0xC1)
        return 1;
    return 0;
}
void audio_init(void) { }
void audio_shutdown(void) { }

/* ---- CPU / guest memory helpers ---------------------------------------- */
static void put_bytes(uint16_t seg, uint16_t off, const void *data, size_t n)
{
    memcpy(g_mem + seg_off(seg, off), data, n);
}

static void put_cstr(uint16_t seg, uint16_t off, const char *s)
{
    size_t n = strlen(s) + 1;
    put_bytes(seg, off, s, n);
}

static uint8_t get_u8(uint16_t seg, uint16_t off)
{
    return mem_read8(&g_cpu, seg, off);
}

static void set_str_2000(const char *s)
{
    put_cstr(0x2000, 0x0100, s);
    g_cpu.ds = 0x2000;
    g_cpu.dx = 0x0100;
}

static void clear_cpu_regs(void)
{
    g_cpu.ax = g_cpu.bx = g_cpu.cx = g_cpu.dx = 0;
    g_cpu.si = g_cpu.di = g_cpu.bp = 0;
    g_cpu.cs = 0x1000;
    g_cpu.ds = g_cpu.es = 0x2000;
    g_cpu.ss = 0x8000;
    g_cpu.sp = 0x1000;
    g_cpu.flags = 0x0002;
    g_cpu.halted = 0;
    g_cpu.ret_ip = 0;
}

static int write_fixture_mz(const char *path)
{
    uint8_t img[64];
    memset(img, 0, sizeof img);
    img[0] = 'M'; img[1] = 'Z';
    img[6] = 0; img[7] = 0;          /* relocation count 0 */
    img[8] = 2; img[9] = 0;          /* header paragraphs = 32 bytes */
    img[0x18] = 0x1C; img[0x19] = 0; /* relocation table offset */
    img[32] = 0x90;                  /* one harmless image byte */
    if (!host_write_file(path, img, sizeof img)) return 0;
    return 1;
}

static int init_image(const char *mz_path)
{
    memset(&g_cpu, 0, sizeof g_cpu);
    memset(g_mem, 0, sizeof g_mem);
    g_cpu.mem = g_mem;
    if (sim_load_image(&g_cpu, mz_path) != 0) return -1;
    return 0;
}

static void ivt_write_direct(int vec, uint16_t seg, uint16_t off)
{
    uint32_t a = (uint32_t)(vec & 0xFF) * 4u;
    lowmem_write8(&g_cpu, a + 0, (uint8_t)off);
    lowmem_write8(&g_cpu, a + 1, (uint8_t)(off >> 8));
    lowmem_write8(&g_cpu, a + 2, (uint8_t)seg);
    lowmem_write8(&g_cpu, a + 3, (uint8_t)(seg >> 8));
}

static void push_iret_frame(CPU *cpu, uint16_t flags, uint16_t cs, uint16_t ip)
{
    push16(cpu, flags);
    push16(cpu, cs);
    push16(cpu, ip);
}

/* ---- DOS call helpers --------------------------------------------------- */
static void call_int(int vec)
{
    int_handler(&g_cpu, vec);
}

static int dos_cf(void)
{
    return (g_cpu.flags & FLAG_CF) != 0;
}

static int dos_open_file(const char *name, uint8_t access, uint16_t *handle)
{
    set_str_2000(name);
    g_cpu.ax = (uint16_t)(0x3D00 | access);
    call_int(0x21);
    if (dos_cf()) return -1;
    if (handle) *handle = g_cpu.ax;
    return 0;
}

static int dos_create_file(const char *name, uint16_t *handle)
{
    set_str_2000(name);
    g_cpu.ax = 0x3C00;
    call_int(0x21);
    if (dos_cf()) return -1;
    if (handle) *handle = g_cpu.ax;
    return 0;
}

static long dos_read_file(uint16_t handle, uint16_t buf_off, unsigned count)
{
    g_cpu.ax = 0x3F00;
    g_cpu.bx = handle;
    g_cpu.ds = 0x2000;
    g_cpu.dx = buf_off;
    g_cpu.cx = (uint16_t)count;
    call_int(0x21);
    if (dos_cf()) return -1;
    return (long)g_cpu.ax;
}

static long dos_write_file(uint16_t handle, const void *data, unsigned count)
{
    put_bytes(0x2000, 0x0400, data, count);
    g_cpu.ax = 0x4000;
    g_cpu.bx = handle;
    g_cpu.ds = 0x2000;
    g_cpu.dx = 0x0400;
    g_cpu.cx = (uint16_t)count;
    call_int(0x21);
    if (dos_cf()) return -1;
    return (long)g_cpu.ax;
}

static long dos_seek_file(uint16_t handle, uint8_t whence, int32_t offset)
{
    uint32_t u = (uint32_t)offset;
    g_cpu.ax = (uint16_t)(0x4200 | whence);
    g_cpu.bx = handle;
    g_cpu.cx = (uint16_t)(u >> 16);
    g_cpu.dx = (uint16_t)(u & 0xFFFF);
    call_int(0x21);
    if (dos_cf()) return -1;
    return (long)(((uint32_t)g_cpu.dx << 16) | g_cpu.ax);
}

static int dos_close_file(uint16_t handle)
{
    g_cpu.ax = 0x3E00;
    g_cpu.bx = handle;
    call_int(0x21);
    return dos_cf() ? -1 : 0;
}

static int dos_delete_file(const char *name)
{
    set_str_2000(name);
    g_cpu.ax = 0x4100;
    call_int(0x21);
    return dos_cf() ? -1 : 0;
}

static int dos_create_write_close(const char *name, const void *data, size_t n)
{
    uint16_t h = 0;
    if (dos_create_file(name, &h) != 0) return -1;
    long w = dos_write_file(h, data, (unsigned)n);
    int c = dos_close_file(h);
    if (w != (long)n || c != 0) return -1;
    return 0;
}

static void dos_set_dta(uint16_t seg, uint16_t off)
{
    g_cpu.ax = 0x1A00;
    g_cpu.ds = seg;
    g_cpu.dx = off;
    call_int(0x21);
}

static int dos_find_first(const char *pattern)
{
    set_str_2000(pattern);
    g_cpu.ax = 0x4E00;
    call_int(0x21);
    return dos_cf() ? -1 : 0;
}

static int dos_find_next(void)
{
    g_cpu.ax = 0x4F00;
    call_int(0x21);
    return dos_cf() ? -1 : 0;
}

static void read_guest_cstr(uint16_t seg, uint16_t off, char *out, int cap)
{
    int i = 0;
    for (; i < cap - 1; i++) {
        uint8_t c = get_u8(seg, (uint16_t)(off + i));
        if (!c) break;
        out[i] = (char)c;
    }
    out[i] = 0;
}

/* ---- tests -------------------------------------------------------------- */

static void test_lowmem_and_bda(void)
{
    uint8_t v = 0;

    CHECK(SIMEARTH_SYM_MZ_ENTRY_SEGMENT == 0x29D9u &&
          SIMEARTH_SYM_MZ_ENTRY_OFFSET == 0x035Fu);
    CHECK(g_cpu.cs == SIMEARTH_SYM_MZ_ENTRY_SEGMENT &&
          g_cpu.ip == SIMEARTH_SYM_MZ_ENTRY_OFFSET);
    CHECK(g_cpu.ss == 0x5E8D && g_cpu.sp == 0x1400);
    CHECK(g_cpu.ds == 0xFFF0 && g_cpu.es == 0xFFF0);
    CHECK(g_mem[0xFFF00] == 0xCD && g_mem[0xFFF01] == 0x20);
    CHECK(rd16le(&g_mem[0xFFF02]) == 0xA000);
    CHECK(rd16le(&g_mem[0xFFF2C]) == 0xF000);
    CHECK(strcmp((char *)(g_mem + 0xF0000), "COMSPEC=C:\\COMMAND.COM") == 0);

    /* Virtual low memory range and BDA defaults. */
    CHECK(lowmem_read8(&g_cpu, 0x000, &v) == 1);
    CHECK(lowmem_write8(&g_cpu, 0x4FF, 0x5A) == 1);
    CHECK(lowmem_read8(&g_cpu, 0x4FF, &v) == 1 && v == 0x5A);
    CHECK(lowmem_read8(&g_cpu, 0x500, &v) == 0);
    CHECK(lowmem_write8(&g_cpu, 0x500, 0x11) == 0);

    CHECK(lowmem_read8(&g_cpu, 0x449, &v) == 1 && v == 0x03); /* video mode text */
    CHECK(lowmem_read8(&g_cpu, 0x44A, &v) == 1 && v == 80);
    CHECK(lowmem_read8(&g_cpu, 0x44C, &v) == 1 && v == 0x00);
    CHECK(lowmem_read8(&g_cpu, 0x44D, &v) == 1 && v == 0x10);
    CHECK(lowmem_read8(&g_cpu, 0x463, &v) == 1 && v == 0xD4);
    CHECK(lowmem_read8(&g_cpu, 0x464, &v) == 1 && v == 0x03);

    /* BDA keyboard ring init: head/tail 0x1E, start/end 0x1E/0x3E. */
    {
        uint8_t b[8];
        int ok = 1;
        for (int i = 0; i < 8; i++)
            if (lowmem_read8(&g_cpu, 0x41A + (uint32_t)i, &b[i]) != 1) ok = 0;
        CHECK(ok);
        CHECK(rd16le(&b[0]) == 0x1E); /* head */
        CHECK(rd16le(&b[2]) == 0x1E); /* tail */
        uint8_t sb[4];
        int sok = 1;
        for (int i = 0; i < 4; i++)
            if (lowmem_read8(&g_cpu, 0x480 + (uint32_t)i, &sb[i]) != 1) sok = 0;
        CHECK(sok);
        CHECK(rd16le(&sb[0]) == 0x1E); /* start */
        CHECK(rd16le(&sb[2]) == 0x3E); /* end */
    }

    /* Default IVT entries point at built-in F000:E000+vec ROM vectors. */
    {
        uint8_t e[4];
        CHECK(lowmem_read8(&g_cpu, 8 * 4 + 0, &e[0]) == 1);
        CHECK(lowmem_read8(&g_cpu, 8 * 4 + 1, &e[1]) == 1);
        CHECK(lowmem_read8(&g_cpu, 8 * 4 + 2, &e[2]) == 1);
        CHECK(lowmem_read8(&g_cpu, 8 * 4 + 3, &e[3]) == 1);
        CHECK(rd16le(&e[0]) == 0xE008);
        CHECK(rd16le(&e[2]) == 0xF000);
        {
            uint8_t f[4];
            CHECK(lowmem_read8(&g_cpu, 0x21 * 4, &f[0]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0x21 * 4 + 1, &f[1]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0x21 * 4 + 2, &f[2]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0x21 * 4 + 3, &f[3]) == 1);
            CHECK(rd16le(&f[0]) == 0xE021 && rd16le(&f[2]) == 0xF000);
        }
        {
            uint8_t z[4];
            CHECK(lowmem_read8(&g_cpu, 0xFF * 4, &z[0]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0xFF * 4 + 1, &z[1]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0xFF * 4 + 2, &z[2]) == 1);
            CHECK(lowmem_read8(&g_cpu, 0xFF * 4 + 3, &z[3]) == 1);
            CHECK(rd16le(&z[0]) == 0xE0FF && rd16le(&z[2]) == 0xF000);
        }
    }

    /* ROM font areas populated at C000/C100/C200 with the embedded glyphs. */
    CHECK(memcmp(g_mem + 0xC0000, bios_font_8x16, sizeof bios_font_8x16) == 0);
    CHECK(memcmp(g_mem + 0xC1000, bios_font_8x14, sizeof bios_font_8x14) == 0);
    CHECK(memcmp(g_mem + 0xC2000, bios_font_8x8, sizeof bios_font_8x8) == 0);

    /* runtime_set_bda_ticks writes a little-endian dword at 0040:006C and the
       guest memory hook sees the same bytes. */
    runtime_set_bda_ticks(&g_cpu, 0x11223344UL);
    {
        uint8_t t[4];
        for (int i = 0; i < 4; i++)
            CHECK(lowmem_read8(&g_cpu, 0x46C + (uint32_t)i, &t[i]) == 1);
        CHECK(t[0] == 0x44 && t[1] == 0x33 && t[2] == 0x22 && t[3] == 0x11);
        CHECK(mem_read8(&g_cpu, 0x40, 0x6C) == 0x44);
        CHECK(mem_read8(&g_cpu, 0x40, 0x6D) == 0x33);
        CHECK(mem_read8(&g_cpu, 0x40, 0x6E) == 0x22);
        CHECK(mem_read8(&g_cpu, 0x40, 0x6F) == 0x11);
        CHECK(lowmem_read8(&g_cpu, 0x470, &v) == 1 && v == 0);
        mem_write8(&g_cpu, 0x40, 0x6C, 0xAA);
        CHECK(lowmem_read8(&g_cpu, 0x46C, &v) == 1 && v == 0xAA);
    }
    runtime_set_bda_ticks(&g_cpu, 0xFFFFFFFFUL);
    CHECK(mem_read8(&g_cpu, 0x40, 0x6C) == 0xFF);
    CHECK(mem_read8(&g_cpu, 0x40, 0x6F) == 0xFF);
    runtime_set_bda_ticks(&g_cpu, 0);
    CHECK(mem_read8(&g_cpu, 0x40, 0x6C) == 0);
}

static void test_dos_misc_and_vectors(void)
{
    uint8_t v = 0;

    /* Version, default drive, break flag, PSP, DTA. */
    g_cpu.ax = 0x3000;
    call_int(0x21);
    CHECK(g_cpu.ax == 0x0005 && g_cpu.bx == 0 && g_cpu.cx == 0);
    g_cpu.ax = 0x1900;
    call_int(0x21);
    CHECK(g_cpu.al == 2);
    g_cpu.ax = 0x3300;
    g_cpu.dx = 0x1234;
    call_int(0x21);
    CHECK(g_cpu.dl == 0);
    g_cpu.ax = 0x6200;
    call_int(0x21);
    CHECK(g_cpu.bx == 0xFFF0);
    g_cpu.ax = 0x2F00;
    call_int(0x21);
    CHECK(g_cpu.bx == 0x0080 && g_cpu.es == 0xFFF0);
    dos_set_dta(0x2500, 0x0100);
    g_cpu.ax = 0x2F00;
    call_int(0x21);
    CHECK(g_cpu.bx == 0x0100 && g_cpu.es == 0x2500);

    /* get current directory at DS:SI, chdir stub, file attrs/device info. */
    put_cstr(0x2500, 0x0200, "XXXXXXXX");
    g_cpu.ax = 0x4700;
    g_cpu.ds = 0x2500;
    g_cpu.si = 0x0200;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.ax == 0x0100);
    CHECK(get_u8(0x2500, 0x0200) == '\\' && get_u8(0x2500, 0x0201) == 0);
    set_str_2000("some\\dir");
    g_cpu.ax = 0x3B00;
    call_int(0x21);
    CHECK(!dos_cf());
    g_cpu.ax = 0x4300;
    g_cpu.al = 0;
    g_cpu.cx = 0x1234;
    set_str_2000("whatever");
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.cx == 0);
    g_cpu.ax = 0x4301;
    g_cpu.cx = 0x20;
    set_str_2000("whatever");
    call_int(0x21);
    CHECK(!dos_cf());
    g_cpu.ax = 0x4400;
    g_cpu.al = 0;
    g_cpu.bx = 0;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.dx == 0x80D3);
    g_cpu.ax = 0x4400;
    g_cpu.al = 0;
    g_cpu.bx = 5;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.dx == 0);
    g_cpu.ax = 0x4401;
    g_cpu.al = 1;
    g_cpu.bx = 5;
    call_int(0x21);
    CHECK(!dos_cf());

    /* Date/time ranges (host clock). */
    g_cpu.ax = 0x2A00;
    call_int(0x21);
    CHECK(g_cpu.cx >= 1990 && g_cpu.cx <= 2200);
    CHECK((g_cpu.dh >= 1 && g_cpu.dh <= 12));
    CHECK((g_cpu.dl >= 1 && g_cpu.dl <= 31));
    CHECK(g_cpu.al <= 6);
    g_cpu.ax = 0x2C00;
    call_int(0x21);
    CHECK(g_cpu.ch < 24 && g_cpu.cl < 60 && g_cpu.dh < 60);

    /* Memory allocation from the initial 5FD0 segment. */
    g_cpu.ax = 0x4800;
    g_cpu.bx = 0;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.bx == 0x4030); /* A000 - 5FD0 */
    g_cpu.ax = 0x4800;
    g_cpu.bx = 0x0010;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.ax == 0x5FD0);
    g_cpu.ax = 0x4800;
    g_cpu.bx = 0x0001;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.ax == 0x5FE0);
    g_cpu.ax = 0x4800;
    g_cpu.bx = 0;
    call_int(0x21);
    CHECK(!dos_cf() && g_cpu.bx == 0x401F);
    g_cpu.ax = 0x4800;
    g_cpu.bx = 0x5000;
    call_int(0x21);
    CHECK(dos_cf() && g_cpu.ax == 8 && g_cpu.bx == 0x401F);
    g_cpu.ax = 0x4900;
    g_cpu.es = 0x5FD0;
    call_int(0x21);
    CHECK(!dos_cf());
    g_cpu.ax = 0x4A00;
    g_cpu.es = 0x5FD0;
    g_cpu.bx = 0x10;
    call_int(0x21);
    CHECK(!dos_cf());
    g_cpu.ax = 0x7F00;
    call_int(0x21);
    CHECK(!dos_cf());

    /* INT 21h AH=25/35 and direct guest IVT writes share the same bytes. */
    g_cpu.ax = 0x2560;
    g_cpu.al = 0x60;
    g_cpu.ds = 0x1234;
    g_cpu.dx = 0x5678;
    call_int(0x21);
    CHECK(lowmem_read8(&g_cpu, 0x60 * 4 + 0, &v) == 1 && v == 0x78);
    CHECK(lowmem_read8(&g_cpu, 0x60 * 4 + 1, &v) == 1 && v == 0x56);
    CHECK(lowmem_read8(&g_cpu, 0x60 * 4 + 2, &v) == 1 && v == 0x34);
    CHECK(lowmem_read8(&g_cpu, 0x60 * 4 + 3, &v) == 1 && v == 0x12);
    g_cpu.ax = 0x3560;
    g_cpu.al = 0x60;
    call_int(0x21);
    CHECK(g_cpu.bx == 0x5678 && g_cpu.es == 0x1234);
    lowmem_write8(&g_cpu, 0x60 * 4 + 0, 0x11);
    lowmem_write8(&g_cpu, 0x60 * 4 + 1, 0x11);
    lowmem_write8(&g_cpu, 0x60 * 4 + 2, 0xCD);
    lowmem_write8(&g_cpu, 0x60 * 4 + 3, 0xAB);
    g_cpu.ax = 0x3560;
    g_cpu.al = 0x60;
    call_int(0x21);
    CHECK(g_cpu.bx == 0x1111 && g_cpu.es == 0xABCD);
    ivt_write_direct(0x60, 0xF000, 0xE060);
}

static void test_interrupt_vectors_and_builtins(void)
{
    uint16_t sp0;
    unsigned long before;

    /* Some built-in/unknown vectors and return 0 outside F000:E0xx. */
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    sp0 = g_cpu.sp;
    push_iret_frame(&g_cpu, 0x0202, 0x1111, 0x2222);
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE008) == 1);
    CHECK(g_cpu.sp == sp0);
    CHECK(g_cpu.flags == 0x0202);
    g_cpu.sp = sp0;
    push_iret_frame(&g_cpu, 0x0046, 0x3333, 0x4444);
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE024) == 1);
    CHECK(g_cpu.al == 3); /* default critical error = fail */
    CHECK(g_cpu.sp == sp0 && g_cpu.flags == 0x0046);
    g_cpu.sp = sp0;
    push_iret_frame(&g_cpu, 0x0002, 0x5555, 0x6666);
    g_cpu.ax = 0x3000;
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE021) == 1);
    CHECK(g_cpu.ax == 0x0005);
    CHECK(g_cpu.sp == sp0 && g_cpu.flags == 0x0002);
    g_cpu.sp = sp0;
    push_iret_frame(&g_cpu, 0x0002, 0x7777, 0x8888);
    g_cpu.halted = 0;
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE003) == 1);
    CHECK(g_cpu.halted == 1);
    CHECK(g_cpu.sp == sp0);
    g_cpu.halted = 0;
    g_cpu.sp = sp0;
    push_iret_frame(&g_cpu, 0x0002, 0x1111, 0x2222);
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE063) == 1);
    CHECK(g_cpu.sp == sp0);
    g_cpu.sp = sp0;
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xE100) == 0);
    CHECK(runtime_dispatch_builtin(&g_cpu, 0x1234, 0xE008) == 0);
    CHECK(runtime_dispatch_builtin(&g_cpu, 0xF000, 0xDFFF) == 0);
    CHECK(g_cpu.sp == sp0);

    /* Built-in software INTs invoked through int_handler. */
    clear_cpu_regs();
    g_cpu.ax = 0x2400;
    call_int(0x24);
    CHECK(g_cpu.al == 3);
    g_cpu.halted = 0;
    call_int(0x03);
    CHECK(g_cpu.halted == 1);
    g_cpu.halted = 0;

    /* Dynamic stack INT thunk ("int 10h; retf" = CD 10 CB), as generated by
     * fn_26024 for mode-driver palette/setup calls: execute the interrupt
     * service and consume the generated far-return frame. */
    clear_cpu_regs();
    g_cpu.ss = 0x8000;
    g_mem[seg_off(0x8000, 0x2FF0)] = 0xCD;
    g_mem[seg_off(0x8000, 0x2FF1)] = 0x10;
    g_mem[seg_off(0x8000, 0x2FF2)] = 0xCB;
    g_cpu.sp = 0x3000;
    mem_write16(&g_cpu, 0x8000, 0x3000, 0xFFFF);
    mem_write16(&g_cpu, 0x8000, 0x3002, 0x2444);
    g_cpu.ax = 0x0F00; /* INT 10h AH=0Fh get mode */
    CHECK(runtime_dispatch_builtin(&g_cpu, 0x8000, 0x2FF0) == 1);
    CHECK(g_cpu.sp == 0x3004);
    CHECK(g_cpu.al == 0x03 && g_cpu.ah == 80); /* mode 03 active, 80 cols */
    CHECK(runtime_dispatch_builtin(&g_cpu, 0x8000, 0x2FF1) == 0);

    /* Counters and guest-installed software INT dispatch frame. */
    before = sim_int_calls(0x61);
    ivt_write_direct(0x61, 0x1234, 0x5678);
    reset_dispatch();
    clear_cpu_regs();
    g_cpu.ax = 0x1111; g_cpu.bx = 0x2222; g_cpu.cx = 0x3333; g_cpu.dx = 0x4444;
    g_cpu.cs = 0x3333; g_cpu.ds = 0x4444; g_cpu.flags = 0x0202;
    g_cpu.ss = 0x8000; g_cpu.sp = 0x2000;
    call_int(0x61);
    CHECK(sim_int_calls(0x61) == before + 1);
    CHECK(g_disp_count == 1 && g_disp_seg == 0x1234 && g_disp_off == 0x5678);
    CHECK(g_disp_ax == 0x1111 && g_disp_bx == 0x2222 &&
          g_disp_cx == 0x3333 && g_disp_dx == 0x4444);
    CHECK(g_disp_flags == 0x0002); /* IF cleared on handler entry */
    CHECK(g_disp_if_violations == 0);
    CHECK(g_disp_sp == 0x1FFA);
    CHECK(g_disp_frame_ip == 0xFFFF);
    CHECK(g_disp_frame_cs == 0x3333);
    CHECK(g_disp_frame_flags == 0x0202);
    CHECK(g_cpu.sp == 0x1FFA); /* handler frame stays for lifted iret */

    /* Void IVT entry falls back to built-in service handling. */
    for (int i = 0; i < 4; i++) lowmem_write8(&g_cpu, 0x62 * 4 + (uint32_t)i, 0);
    clear_cpu_regs();
    g_cpu.ax = 0x9900;
    call_int(0x62);
    CHECK(!g_cpu.halted);
}

static void test_keymap_helpers(void)
{
    struct KeyMap km;
    char err[256];

    /* SDL physical USB-HID usages -> PC set-1 scan codes (layout
       independent positions used by the guest hotkey table). */
    CHECK(keymap_scan_from_hid(4) == 0x1E);    /* A physical */
    CHECK(keymap_scan_from_hid(20) == 0x10);   /* Q physical */
    CHECK(keymap_scan_from_hid(28) == 0x15);   /* Y physical */
    CHECK(keymap_scan_from_hid(29) == 0x2C);   /* Z physical */
    CHECK(keymap_scan_from_hid(30) == 0x02);   /* 1 */
    CHECK(keymap_scan_from_hid(40) == 0x1C);   /* Enter */
    CHECK(keymap_scan_from_hid(41) == 0x01);   /* Escape */
    CHECK(keymap_scan_from_hid(58) == 0x3B);   /* F1 */
    CHECK(keymap_scan_from_hid(79) == 0x4D);   /* Right */
    CHECK(keymap_scan_from_hid(82) == 0x48);   /* Up */
    CHECK(keymap_scan_from_hid(224) == 0x1D);  /* LeftCtrl */
    CHECK(keymap_scan_from_hid(229) == 0x36);  /* RightShift */
    CHECK(keymap_scan_from_hid(230) == 0x38);  /* RightAlt */
    CHECK(keymap_scan_from_hid(0) == 0);
    CHECK(keymap_scan_from_hid(255) == 0);

    /* Translated text + physical scan compose the guest AX word. */
    CHECK(((keymap_scan_from_hid(4) << 8) |
           keymap_unicode_to_dos(0x0071)) == 0x1E71);  /* AZERTY A -> q */
    CHECK(((keymap_scan_from_hid(20) << 8) |
           keymap_unicode_to_dos(0x0061)) == 0x1061);  /* AZERTY Q -> a */
    CHECK(((keymap_scan_from_hid(28) << 8) |
           keymap_unicode_to_dos(0x007A)) == 0x157A);  /* QWERTZ Y -> z */
    CHECK(((keymap_scan_from_hid(29) << 8) |
           keymap_unicode_to_dos(0x0079)) == 0x2C79);  /* QWERTZ Z -> y */
    CHECK(((keymap_scan_from_hid(30) << 8) |
           keymap_unicode_to_dos(0x0021)) == 0x0221);  /* shifted 1 -> ! */
    CHECK(((keymap_scan_from_hid(4) << 8) |
           keymap_unicode_to_dos(0x0041)) == 0x1E41);  /* shifted/caps A */

    /* Host Unicode/UTF-8 -> DOS CP437 guest characters. */
    CHECK(keymap_unicode_to_dos(0x0041) == 0x41);
    CHECK(keymap_unicode_to_dos(0x00E9) == 0x82);  /* e acute */
    CHECK(keymap_unicode_to_dos(0x00C9) == 0x90);  /* E acute */
    CHECK(keymap_unicode_to_dos(0x00FC) == 0x81);  /* u diaeresis */
    CHECK(keymap_unicode_to_dos(0x00DF) == 0xE1);  /* sharp s */
    CHECK(keymap_unicode_to_dos(0x00F1) == 0xA4);  /* n tilde */
    CHECK(keymap_unicode_to_dos(0x00C7) == 0x80);  /* C cedilla */
    CHECK(keymap_unicode_to_dos(0x00A0) == 0x20);  /* NBSP */
    CHECK(keymap_unicode_to_dos(0x2019) == 0x27);  /* curly apostrophe */
    CHECK(keymap_unicode_to_dos(0x20AC) == 0x3F);  /* euro -> ? */
    CHECK(keymap_unicode_to_dos(0x0301) == 0);     /* combining mark */
    CHECK(keymap_unicode_to_dos(0x0001) == 0x01);  /* control */
    CHECK(keymap_utf8_first("\xC3\xA9x", 3) == 0x00E9);
    CHECK(keymap_utf8_first("\xE2\x82\xAC", 3) == 0x20AC);
    CHECK(keymap_utf8_first("\xF0\x9F\x98\x80", 4) == 0x1F600);

    /* Remap syntax: host names, 0xNN/two-digit hex scans, SSAA, SS:AA and
       bare-scan guest words; comments/blank lines; last duplicate wins. */
    keymap_init(&km);
    CHECK(keymap_parse_line("# comment", 1, "t", &km, err, sizeof err) == 0);
    CHECK(keymap_parse_line("   ; comment", 2, "t", &km, err, sizeof err) == 0);
    CHECK(km.count == 0);
    CHECK(keymap_parse_line("a = 1C0D", 3, "t", &km, err, sizeof err) == 0);
    CHECK(keymap_parse_line("0x2C = 1C:0D", 4, "t", &km, err, sizeof err) == 0);
    CHECK(keymap_parse_line("F1 = 3B00", 5, "t", &km, err, sizeof err) == 0);
    CHECK(keymap_parse_line("9 = 3920", 6, "t", &km, err, sizeof err) == 0);
    CHECK(keymap_parse_line("2C = 1234", 7, "t", &km, err, sizeof err) == 0);
    CHECK(km.count == 4);
    CHECK(keymap_apply(&km, 0x1E, 0x1E61) == 0x1C0D);
    CHECK(keymap_apply(&km, 0x2C, 0x2C7A) == 0x1234);  /* last wins */
    CHECK(keymap_apply(&km, 0x3B, 0x3B00) == 0x3B00);
    CHECK(keymap_apply(&km, 0x0A, 0x0A39) == 0x3920);  /* host name 9 */
    CHECK(keymap_apply(&km, 0x1F, 0x1F73) == 0x1F73);  /* unmapped S */
    CHECK(keymap_parse_guest_word("1C0D") == 0x1C0D);
    CHECK(keymap_parse_guest_word("0x1C0D") == 0x1C0D);
    CHECK(keymap_parse_guest_word("1C:0D") == 0x1C0D);
    CHECK(keymap_parse_guest_word("39") == 0x3900);
    CHECK(keymap_parse_guest_word("0") == 0);
    CHECK(keymap_parse_guest_word("801C") == 0);
    CHECK(keymap_parse_guest_word("1C:100") == 0);
    CHECK(keymap_parse_guest_word("ZZ") == 0);

    /* Invalid entries fail with line-numbered diagnostics. */
    keymap_init(&km);
    CHECK(keymap_parse_line("missing equals", 10, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(strstr(err, "map.txt:10:") != NULL);
    CHECK(keymap_parse_line("ZZ = 1C0D", 11, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(strstr(err, "unknown or invalid host key") != NULL);
    CHECK(keymap_parse_line("A = 0000", 12, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(strstr(err, "invalid guest AX word") != NULL);
    CHECK(keymap_parse_line("A = 801C", 13, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(keymap_parse_line("0x80 = 1C0D", 14, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(keymap_parse_line("A = 1C0D junk", 15, "map.txt", &km, err,
                            sizeof err) == -1);
    CHECK(km.count == 0);

    /* File loader: UTF-8 BOM + CRLF, comments, mixed host forms, missing
       file error, and invalid line reports the real path/line. */
    {
        static const char good[] =
            "\xEF\xBB\xBF# selftest keymap\r\n"
            "A = 1C0D\r\n"
            "0x2C = 1C:0D\r\n"
            "F1 = 3B00\r\n"
            "9 = 3920\r\n";
        CHECK(host_write_file("selftest.keys", good, sizeof good - 1));
        keymap_init(&km);
        err[0] = '\0';
        CHECK(keymap_load_file("selftest.keys", &km, err, sizeof err) == 0);
        CHECK(km.count == 4);
        CHECK(keymap_apply(&km, 0x1E, 0x1E61) == 0x1C0D);
        CHECK(keymap_apply(&km, 0x2C, 0x2C7A) == 0x1C0D);
        CHECK(keymap_apply(&km, 0x0A, 0x0A39) == 0x3920);
        remove("selftest.keys");

        static const char bad[] = "A = 1C0D\nbroken line\n";
        CHECK(host_write_file("selftest_bad.keys", bad, sizeof bad - 1));
        keymap_init(&km);
        CHECK(keymap_load_file("selftest_bad.keys", &km, err,
                               sizeof err) == -1);
        CHECK(strstr(err, "selftest_bad.keys:2:") != NULL);
        remove("selftest_bad.keys");

        keymap_init(&km);
        err[0] = '\0';
        CHECK(keymap_load_file("selftest_missing.keys", &km, err,
                               sizeof err) == -1);
        CHECK(strstr(err, "cannot read keymap file") != NULL);
    }
}

static void test_keyboard_irq_and_int16(void)
{
    uint8_t v = 0;

    /* Start from a fresh low-memory image for clean BDA ring/IVT/shift flags. */
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();

    /* Default vector 09 = built-in F000:E009: make pushes into BDA ring, break
       only updates flags. CPU state is restored around the IRQ. */
    queue_key(0x1E61); /* 'a' make */
    queue_key(0x9E00); /* 'a' break */
    g_cpu.ax = 0x1234; g_cpu.bx = 0x5678; g_cpu.cx = 0x9ABC; g_cpu.dx = 0xDEF0;
    g_cpu.cs = 0x1000; g_cpu.ds = 0x2000; g_cpu.es = 0x2000;
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    recomp_enter("fn_kbd_test");
    CHECK(g_keyq_head == g_keyq_tail);
    CHECK(port_in8(&g_cpu, 0x60) == 0x9E); /* last injected scancode */
    CHECK(g_cpu.ax == 0x1234 && g_cpu.bx == 0x5678 && g_cpu.cx == 0x9ABC &&
          g_cpu.dx == 0xDEF0 && g_cpu.cs == 0x1000 && g_cpu.sp == 0x1000 &&
          g_cpu.flags == 0x0202);
    CHECK(lowmem_read8(&g_cpu, 0x41A, &v) == 1 && v == 0x1E); /* head */
    CHECK(lowmem_read8(&g_cpu, 0x41C, &v) == 1 && v == 0x20); /* tail */
    CHECK(lowmem_read8(&g_cpu, 0x41E, &v) == 1 && v == 0x61); /* ascii */
    CHECK(lowmem_read8(&g_cpu, 0x41F, &v) == 1 && v == 0x1E); /* scan */

    /* INT 16h peek/pop/status. */
    clear_cpu_regs();
    g_cpu.ax = 0x0100;
    call_int(0x16);
    CHECK(!(g_cpu.flags & FLAG_ZF));
    CHECK(g_cpu.ax == 0x1E61);
    g_cpu.ax = 0x0100; /* peek does not consume */
    call_int(0x16);
    CHECK(g_cpu.ax == 0x1E61);
    g_cpu.ax = 0x0000;
    call_int(0x16);
    CHECK(!(g_cpu.flags & FLAG_ZF) && g_cpu.ax == 0x1E61);
    g_cpu.ax = 0x0100;
    call_int(0x16);
    CHECK((g_cpu.flags & FLAG_ZF) != 0 && g_cpu.ax == 0);
    /* AH=11h peek and AH=10h pop behave like 01h/00h. */
    queue_key(0x3062);
    g_cpu.ax = 0x1100;
    call_int(0x16);
    CHECK(!(g_cpu.flags & FLAG_ZF) && g_cpu.ax == 0x3062);
    g_cpu.ax = 0x1000;
    call_int(0x16);
    CHECK(g_cpu.ax == 0x3062);
    /* AH=00h with only a host-queued key goes through INT 09h first. */
    queue_key(0x1C0D);
    g_cpu.ax = 0x0000;
    call_int(0x16);
    CHECK(g_cpu.ax == 0x1C0D);
    CHECK(g_unexpected_wait_key == 0);

    /* Modifier/shift flags at 0040:0417 and lock toggles. */
    queue_key(0x2A00); /* left shift make */
    recomp_enter("fn_mod1");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x02);
    g_cpu.ax = 0x0100; /* modifier is not in key ring */
    call_int(0x16);
    CHECK((g_cpu.flags & FLAG_ZF) != 0);
    queue_key(0x3600); /* right shift make */
    recomp_enter("fn_mod2");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x03);
    queue_key(0xAA00); /* left shift break */
    recomp_enter("fn_mod3");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x01);
    queue_key(0xB600); /* right shift break */
    recomp_enter("fn_mod4");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x00);
    queue_key(0x1D00); queue_key(0x3800); queue_key(0x4600); queue_key(0x4500);
    recomp_enter("fn_mod5");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x3C); /* ctrl+alt+scroll+num */
    queue_key(0x3A00); /* caps make toggles */
    recomp_enter("fn_mod6");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x7C);
    queue_key(0xBA00); /* caps break does not toggle */
    recomp_enter("fn_mod7");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x7C);
    queue_key(0x3A00); /* toggle off */
    recomp_enter("fn_mod8");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0x3C);
    queue_key(0x5200); /* insert toggles bit 0x80 */
    recomp_enter("fn_mod9");
    queue_key(0xD200); /* break leaves unlock state unchanged */
    recomp_enter("fn_mod10");
    lowmem_read8(&g_cpu, 0x417, &v);
    CHECK(v == 0xBC);
    g_cpu.ax = 0x0200;
    call_int(0x16);
    CHECK(g_cpu.al == 0xBC);
    g_cpu.ax = 0x1200;
    call_int(0x16);
    CHECK(g_cpu.al == (0xBC & 0x73));
    /* Clear modifier flags for clarity. */
    for (int i = 0; i < 4; i++) {
        queue_key(0x1D80); queue_key(0xB880); queue_key(0xC680); queue_key(0xC580);
    }
    recomp_enter("fn_mod11");

    /* Guest INT 09h hook dispatch: IF cleared, real frame, chaining through
       runtime_dispatch_builtin(F000:E009) inserts the key. */
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    ivt_write_direct(0x09, 0x1234, 0x5678);
    g_disp_chain_kbd_builtin = 1;
    queue_key(0x3062); /* 'b' make */
    queue_key(0xB000); /* 'b' break */
    clear_cpu_regs();
    g_cpu.cs = 0x2222; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    recomp_enter("fn_kbd_guest");
    CHECK(g_disp_count == 2);
    CHECK(g_disp_seg == 0x1234 && g_disp_off == 0x5678);
    CHECK(g_disp_if_violations == 0);
    CHECK(g_disp_flags == 0x0002);
    CHECK(g_disp_frame_ip == 0xFFFF);
    CHECK(g_disp_frame_cs == 0x2222);
    CHECK(g_disp_frame_flags == 0x0202);
    CHECK(g_cpu.sp == 0x1000 && g_cpu.cs == 0x2222 && g_cpu.flags == 0x0202);
    g_cpu.ax = 0x0100;
    call_int(0x16);
    CHECK(!(g_cpu.flags & FLAG_ZF) && g_cpu.ax == 0x3062);

    /* INT 21h console status (0Bh), no-echo char input (08h), buffered input
       (0Ah), and multiple queued keys in order. */
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    queue_key(0x1E61);
    g_cpu.ax = 0x0B00;
    call_int(0x21);
    CHECK(g_cpu.al == 0xFF);
    g_cpu.ax = 0x0B00;
    call_int(0x21);
    CHECK(g_cpu.al == 0xFF); /* still buffered */
    g_cpu.ax = 0x0800;
    call_int(0x21);
    CHECK(g_cpu.al == 0x61);
    g_cpu.ax = 0x0B00;
    call_int(0x21);
    CHECK(g_cpu.al == 0x00);
    queue_key(0x3062);
    g_cpu.ax = 0x0A00;
    g_cpu.ds = 0x2000;
    g_cpu.dx = 0x0500;
    mem_write8(&g_cpu, 0x2000, 0x0500, 16);
    call_int(0x21);
    CHECK(get_u8(0x2000, 0x0501) == 0x01);
    CHECK(get_u8(0x2000, 0x0502) == 0x62);
    CHECK(get_u8(0x2000, 0x0503) == 0x0D);
    clear_keys();
    queue_key(0x2D78); /* 'x' */
    queue_key(0x1579); /* 'y' */
    recomp_enter("fn_keys2");
    g_cpu.ax = 0x0100;
    call_int(0x16);
    CHECK(g_cpu.ax == 0x2D78);
    g_cpu.ax = 0x0000;
    call_int(0x16);
    CHECK(g_cpu.ax == 0x2D78);
    g_cpu.ax = 0x0000;
    call_int(0x16);
    CHECK(g_cpu.ax == 0x1579);
    CHECK(g_unexpected_wait_key == 0);
}

/* ---- DOS file/find tests ------------------------------------------------ */
static void test_dos_files(void)
{
    const char *game_dir = getenv("RUNTIME_SELFTEST_GAME_DIR");
    char path[512];
    uint16_t h = 0, h2 = 0;
    uint8_t buf[128];
    size_t n = 0;

    CHECK(game_dir != NULL && *game_dir);
    if (!game_dir) game_dir = "game";
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);

    /* Read-only game fixture sanity (runner creates these). */
    snprintf(path, sizeof path, "%s/GAMEDATA.DAT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 16 &&
          memcmp(buf, "FROMGAME-CONTENT", 16) == 0);
    snprintf(path, sizeof path, "%s/GAMEONLY.TXT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 18 &&
          memcmp(buf, "GAME-ONLY-SENTINEL", 18) == 0);
    snprintf(path, sizeof path, "%s/DELME.TXT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 20 &&
          memcmp(buf, "GAME-DELETE-SENTINEL", 20) == 0);
    snprintf(path, sizeof path, "%s/snap1.pcx", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 19 &&
          memcmp(buf, "SNAP1-GAME-SENTINEL", 19) == 0);

    /* Handle create/write/seek/read/close lifecycle. */
    CHECK(dos_create_file("rwtest.dat", &h) == 0 && h == 5);
    CHECK(dos_write_file(h, "0123456789ABCDEF", 16) == 16);
    CHECK(dos_seek_file(h, 0, 4) == 4);
    CHECK(dos_read_file(h, 0x0210, 4) == 4);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "4567", 4) == 0);
    CHECK(dos_seek_file(h, 1, 2) == 10);
    CHECK(dos_read_file(h, 0x0210, 2) == 2);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "AB", 2) == 0);
    CHECK(dos_seek_file(h, 2, -4) == 12);
    CHECK(dos_read_file(h, 0x0210, 4) == 4);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "CDEF", 4) == 0);
    CHECK(dos_read_file(h, 0x0210, 4) == 0); /* EOF success with 0 bytes */
    CHECK(dos_seek_file(h, 0, 0x00010000L) == 0x00010000L);
    CHECK(dos_seek_file(h, 0, 0) == 0);
    CHECK(dos_close_file(h) == 0);
    CHECK(host_read_file("rwtest.dat", buf, sizeof buf, &n) && n == 16 &&
          memcmp(buf, "0123456789ABCDEF", 16) == 0);
    CHECK(dos_open_file("rwtest.dat", 0, &h) == 0 && h == 5);
    CHECK(dos_close_file(h) == 0);
    /* invalid handle seek fails with AX=6 */
    g_cpu.ax = 0x4200;
    g_cpu.al = 0;
    g_cpu.bx = 0x0100;
    g_cpu.cx = 0;
    g_cpu.dx = 0;
    call_int(0x21);
    CHECK(dos_cf() && g_cpu.ax == 6);

    /* Unbuffered writes are visible to another reader before DOS close. */
    CHECK(dos_create_file("tail.dat", &h) == 0);
    CHECK(dos_write_file(h, "TAIL-BYTES", 10) == 10);
    CHECK(host_read_file("tail.dat", buf, sizeof buf, &n) && n == 10 &&
          memcmp(buf, "TAIL-BYTES", 10) == 0);
    CHECK(dos_close_file(h) == 0);
    CHECK(host_file_size("tail.dat") == 10);

    /* File handle table: 35 slots from 5..39, then AX=4 failure; reuse. */
    CHECK(dos_create_write_close("many.tmp", "x", 1) == 0);
    {
        uint16_t handles[35];
        int ok = 1;
        for (int i = 0; i < 35; i++) {
            if (dos_open_file("many.tmp", 0, &handles[i]) != 0 ||
                handles[i] != (uint16_t)(5 + i)) {
                ok = 0;
                break;
            }
        }
        CHECK(ok);
        CHECK(dos_open_file("many.tmp", 0, &h2) != 0);
        CHECK(dos_cf() && g_cpu.ax == 4);
        if (ok) {
            int close_ok = 1;
            for (int i = 0; i < 35; i++)
                if (dos_close_file(handles[i]) != 0) close_ok = 0;
            CHECK(close_ok);
        }
        CHECK(dos_open_file("many.tmp", 0, &h) == 0 && h == 5);
        CHECK(dos_close_file(h) == 0);
    }

    /* Safe write isolation: drive/absolute/traversal paths reduce to cwd
       basename, never escape the process cwd. */
    CHECK(dos_create_write_close("..\\escape.dat", "ESC", 3) == 0);
    CHECK(host_read_file("escape.dat", buf, sizeof buf, &n) && n == 3 &&
          memcmp(buf, "ESC", 3) == 0);
    CHECK(!host_file_exists("../escape.dat"));
    CHECK(dos_create_write_close("C:\\FAKE\\DIR\\save.dat", "SAVE", 4) == 0);
    CHECK(host_read_file("save.dat", buf, sizeof buf, &n) && n == 4 &&
          memcmp(buf, "SAVE", 4) == 0);
    CHECK(dos_create_write_close("C:drive.dat", "DRV", 3) == 0);
    CHECK(host_read_file("drive.dat", buf, sizeof buf, &n) && n == 3 &&
          memcmp(buf, "DRV", 3) == 0);
    CHECK(dos_create_write_close("/abs.dat", "ABS", 3) == 0);
    CHECK(host_read_file("abs.dat", buf, sizeof buf, &n) && n == 3 &&
          memcmp(buf, "ABS", 3) == 0);
    CHECK(dos_create_write_close("sub/../nested.dat", "NEST", 4) == 0);
    CHECK(host_read_file("nested.dat", buf, sizeof buf, &n) && n == 4 &&
          memcmp(buf, "NEST", 4) == 0);

    /* Read-only open fallback order: cwd first, then game dir; drive-qualified
       read names resolve in the game dir; write-intent opens stay cwd-only. */
    CHECK(dos_open_file("GAMEDATA.DAT", 0, &h) == 0);
    memset(buf, 0, sizeof buf);
    CHECK(dos_read_file(h, 0x0210, 16) == 16);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "FROMGAME-CONTENT", 16) == 0);
    CHECK(dos_close_file(h) == 0);

    CHECK(dos_create_write_close("GAMEDATA.DAT", "FROMCWD-CONTENT", 15) == 0);
    CHECK(dos_open_file("GAMEDATA.DAT", 0, &h) == 0);
    CHECK(dos_read_file(h, 0x0210, 15) == 15);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "FROMCWD-CONTENT", 15) == 0);
    CHECK(dos_close_file(h) == 0);
    CHECK(dos_delete_file("GAMEDATA.DAT") == 0);
    CHECK(!host_file_exists("GAMEDATA.DAT"));
    CHECK(dos_open_file("C:\\SOMEWHERE\\GAMEDATA.DAT", 0, &h) == 0);
    CHECK(dos_read_file(h, 0x0210, 16) == 16);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "FROMGAME-CONTENT", 16) == 0);
    CHECK(dos_close_file(h) == 0);

    CHECK(dos_open_file("GAMEONLY.TXT", 1, &h) != 0);
    CHECK(dos_cf() && g_cpu.ax == 2);
    CHECK(dos_open_file("C:\\X\\GAMEONLY.TXT", 1, &h) != 0);
    CHECK(dos_cf() && g_cpu.ax == 2);
    CHECK(dos_open_file("GAMEONLY.TXT", 2, &h) == 0);
    CHECK(dos_read_file(h, 0x0210, 18) == 18);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), "GAME-ONLY-SENTINEL", 18) == 0);
    CHECK(dos_close_file(h) == 0);
    CHECK(dos_open_file("doesnotexist.dat", 2, &h) != 0);
    CHECK(dos_cf() && g_cpu.ax == 2);
    snprintf(path, sizeof path, "%s/GAMEONLY.TXT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 18 &&
          memcmp(buf, "GAME-ONLY-SENTINEL", 18) == 0);

    /* Delete isolation: removes only cwd basename; missing game file fails. */
    CHECK(dos_create_write_close("DELME.TXT", "CWD", 3) == 0);
    CHECK(dos_delete_file("DELME.TXT") == 0);
    CHECK(!host_file_exists("DELME.TXT"));
    snprintf(path, sizeof path, "%s/DELME.TXT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 20 &&
          memcmp(buf, "GAME-DELETE-SENTINEL", 20) == 0);
    CHECK(dos_create_write_close("DELME.TXT", "CWD", 3) == 0);
    CHECK(dos_delete_file("..\\game\\DELME.TXT") == 0);
    CHECK(!host_file_exists("DELME.TXT"));
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 20 &&
          memcmp(buf, "GAME-DELETE-SENTINEL", 20) == 0);
    CHECK(dos_delete_file("C:\\NO\\GAMEONLY.TXT") != 0);
    CHECK(dos_cf() && g_cpu.ax == 2);
    CHECK(!host_file_exists("GAMEONLY.TXT"));
    snprintf(path, sizeof path, "%s/GAMEONLY.TXT", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 18 &&
          memcmp(buf, "GAME-ONLY-SENTINEL", 18) == 0);
    CHECK(dos_delete_file("missing.tmp") != 0 && dos_cf() && g_cpu.ax == 2);
    CHECK(dos_create_write_close("snap1.pcx", "CWD-SNAP", 8) == 0);
    CHECK(dos_delete_file("..\\game\\snap1.pcx") == 0);
    CHECK(!host_file_exists("snap1.pcx"));
    snprintf(path, sizeof path, "%s/snap1.pcx", game_dir);
    CHECK(host_read_file(path, buf, sizeof buf, &n) && n == 19 &&
          memcmp(buf, "SNAP1-GAME-SENTINEL", 19) == 0);

    /* Find first/next: cwd-only, case-insensitive wildcards, sorted DTA. */
    CHECK(host_write_file("ft_alpha.txt", "AAA", 3));
    CHECK(host_write_file("ft_beta.txt", "BBBBB", 5));
    CHECK(host_write_file("ft_gamma.dat", "GGGGGGG", 7));
    CHECK(host_write_file("foo.bin", "ZZ", 2));
    dos_set_dta(0x2500, 0x0100);
    g_cpu.ax = 0x2F00;
    call_int(0x21);
    CHECK(g_cpu.bx == 0x0100 && g_cpu.es == 0x2500);
    CHECK(dos_find_first("ft_*.txt") == 0);
    {
        char name[32];
        uint8_t attr;
        uint16_t sz;
        read_guest_cstr(0x2500, 0x011E, name, sizeof name);
        CHECK(strcmp(name, "FT_ALPHA.TXT") == 0);
        CHECK(rd16le(&g_mem[seg_off(0x2500, 0x011A)]) == 3);
        attr = get_u8(0x2500, 0x0115);
        CHECK(attr == 0);
        sz = 0;
        for (int i = 0; i < 4; i++)
            if (get_u8(0x2500, (uint16_t)(0x0116 + i)) != 0) sz = 1;
        CHECK(sz == 0);
        CHECK(dos_find_next() == 0);
        read_guest_cstr(0x2500, 0x011E, name, sizeof name);
        CHECK(strcmp(name, "FT_BETA.TXT") == 0);
        CHECK(rd16le(&g_mem[seg_off(0x2500, 0x011A)]) == 5);
        CHECK(dos_find_next() != 0 && dos_cf() && g_cpu.ax == 18);
    }
    CHECK(dos_find_first("FT_A*.*") == 0);
    {
        char name[32];
        read_guest_cstr(0x2500, 0x011E, name, sizeof name);
        CHECK(strcmp(name, "FT_ALPHA.TXT") == 0);
        CHECK(dos_find_next() != 0);
    }
    CHECK(dos_find_first("ft_*") == 0);
    {
        char name[32];
        int count = 0;
        const char *expect[3] = { "FT_ALPHA.TXT", "FT_BETA.TXT", "FT_GAMMA.DAT" };
        do {
            read_guest_cstr(0x2500, 0x011E, name, sizeof name);
            CHECK(count < 3 && strcmp(name, expect[count]) == 0);
            if (count == 2)
                CHECK(rd16le(&g_mem[seg_off(0x2500, 0x011A)]) == 7);
            count++;
        } while (dos_find_next() == 0);
        CHECK(count == 3 && dos_cf() && g_cpu.ax == 18);
    }
    CHECK(dos_find_first("nomatch_zzz.*") != 0 && dos_cf() && g_cpu.ax == 18);
    CHECK(dos_find_next() != 0);
    /* game-dir-only file is not visible through cwd find */
    CHECK(dos_find_first("GAMEONLY.TXT") != 0 && dos_cf() && g_cpu.ax == 18);

    /* DOS terminate closes all handles and keeps unbuffered tail bytes. */
    {
        jmp_buf jb;
        static const char tail_data[] = "TERM-TAIL";
        uint16_t th = 0;
        int reached = 0;
        sim_set_exit_jmp(&jb);
        if (setjmp(jb) == 0) {
            CHECK(dos_create_file("term.dat", &th) == 0);
            CHECK(dos_write_file(th, tail_data, sizeof tail_data - 1) ==
                  (long)(sizeof tail_data - 1));
            g_cpu.ax = (uint16_t)(0x4C00 | 7);
            call_int(0x21);
        } else {
            reached = 1;
        }
        CHECK(reached == 1);
        CHECK(g_sim_exit_active == 1);
        CHECK(g_sim_exit_code == 7);
        CHECK(g_cpu.halted == 1);
        CHECK(host_read_file("term.dat", buf, sizeof buf, &n) &&
              n == sizeof tail_data - 1 &&
              memcmp(buf, tail_data, sizeof tail_data - 1) == 0);
        sim_set_exit_jmp(NULL);
        g_sim_exit_active = 0;
        g_cpu.halted = 0;
        CHECK(dos_open_file("term.dat", 0, &h) == 0 && h == 5);
        CHECK(dos_close_file(h) == 0);
    }
}

/* ---- atomic .pla saves --------------------------------------------------- */

static uint8_t g_pla_old[PLA_FILE_SIZE], g_pla_new[PLA_FILE_SIZE];

static void make_pla(uint8_t *p, const char *name, uint8_t fill)
{
    memset(p, fill, PLA_FILE_SIZE);
    memset(p + PLA_NAME_OFFSET, 0, PLA_NAME_LEN);
    memcpy(p + PLA_NAME_OFFSET, name, strlen(name));
    memcpy(p + 0x41, "CITYMCRP", 8);
    /* A timescale and a clock that the game accepts, see pla_load_check(). */
    p[39156] = 1;
    p[39157] = 0;
    memset(p + 39810, 0, 14);
}

static int file_equals(const char *path, const uint8_t *data, size_t n)
{
    static uint8_t got[PLA_FILE_SIZE + 64];
    size_t len = 0;
    return host_read_file(path, got, sizeof got, &len) && len == n &&
           memcmp(got, data, n) == 0;
}

/* Count names in dir that contain `part`. */
static int count_names(const char *dir, const char *part)
{
    int n = 0;
#ifdef _WIN32
    char pat[512];
    WIN32_FIND_DATAA fd;
    snprintf(pat, sizeof pat, "%s/*", dir);
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (strstr(fd.cFileName, part)) n++; } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    struct dirent *de;
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) if (strstr(de->d_name, part)) n++;
    closedir(d);
#endif
    return n;
}

/* Write the first n bytes in guest-sized pieces; returns the bytes accepted
 * before the first refusal. */
static size_t save_bytes(uint16_t h, const uint8_t *data, size_t n)
{
    size_t done = 0;
    while (done < n) {
        unsigned chunk = n - done > 1152 ? 1152u : (unsigned)(n - done);
        if (dos_write_file(h, data + done, chunk) != (long)chunk) break;
        done += chunk;
    }
    return done;
}

static FileDialogResult fixed_path_provider(void *user,
                                            const FileDialogRequest *req,
                                            char *out, size_t outsz)
{
    (void)req;
    snprintf(out, outsz, "%s", (const char *)user);
    return FILE_DIALOG_RESULT_CHOSEN;
}

/* Notes what the window would start with, and cancels it. */
static FileDialogResult noting_provider(void *user, const FileDialogRequest *req,
                                        char *out, size_t outsz)
{
    (void)out; (void)outsz;
    snprintf((char *)user, HOST_PATH_MAX, "%s", req->default_path ? req->default_path :
             req->initial_dir ? req->initial_dir : "");
    return FILE_DIALOG_RESULT_CANCELLED;
}

/* The game's file window; saving: 1 or 0. */
static void ask_file(unsigned saving)
{
    uint16_t sp = g_cpu.sp;
    push16(&g_cpu, (uint16_t)saving);
    push16(&g_cpu, 0x2000);
    push16(&g_cpu, 0x0600);
    push16(&g_cpu, 0x2E55);
    push16(&g_cpu, 0xFFFF);
    CHECK(file_dialog_guest_enter(&g_cpu, "ovl24_2E937") == 1 && g_cpu.ax == 0);
    g_cpu.sp = sp;
}

/* The Save folder setting (issue #74): planets only, and nowhere else. */
static void test_save_folder(void)
{
    static char started[HOST_PATH_MAX], other[HOST_PATH_MAX];
    const size_t size = PLA_FILE_SIZE;
    uint16_t h = 0;
    make_pla(g_pla_new, "New World", 0x22);
    CHECK(host_mkdir("planets") && save_dir_set_player("planets"));
    file_dialog_reset_for_tests();
    file_dialog_set_provider(noting_provider, started);
    ask_file(0);
    CHECK(strcmp(started, "planets") == 0);
    ask_file(1);
    CHECK(strncmp(started, "planets", 7) == 0 && strlen(started) > 12);

    /* DOS names of planets, with or without a path; other files stay. */
    CHECK(dos_create_file("C:\\MINE.PLA", &h) == 0);
    CHECK(save_bytes(h, g_pla_new, size) == size && dos_close_file(h) == 0);
    CHECK(file_equals("planets/MINE.PLA", g_pla_new, size));
    CHECK(!host_file_exists("MINE.PLA"));
    CHECK(dos_open_file("MINE.PLA", 0, &h) == 0 && dos_close_file(h) == 0);
    CHECK(dos_find_first("*.PLA") == 0 && dos_find_first("*.*") == 0 &&
          dos_find_next() != 0);
    CHECK(dos_create_file("SNAP.PCX", &h) == 0 && dos_close_file(h) == 0);
    CHECK(host_file_exists("SNAP.PCX") && dos_delete_file("SNAP.PCX") == 0);
    /* The folder has become a way into the game folder: nothing there is deleted. */
    snprintf(other, sizeof other, "%s", sim_runtime_game_dir());
    sim_runtime_set_game_dir("planets");
    CHECK(dos_delete_file("MINE.PLA") != 0 && host_file_exists("planets/MINE.PLA"));
    sim_runtime_set_game_dir(other);
    CHECK(dos_delete_file("MINE.PLA") == 0 && !host_file_exists("planets/MINE.PLA"));

    /* Gone: the save fails, nothing is made, and the window starts without it. */
    CHECK(rmdir("planets") == 0);
    CHECK(dos_create_file("MINE.PLA", &h) != 0);
    CHECK(!host_file_exists("MINE.PLA") && host_path_kind("planets") == HOST_PATH_ABSENT);
    ask_file(0);
    CHECK(started[0] == 0);
    ask_file(1);
    snprintf(other, sizeof other, "%s", host_path_base(started));
    CHECK(started[0] && strcmp(other, started) == 0);
    file_dialog_set_provider(NULL, NULL);
    file_dialog_reset_for_tests();
    CHECK(save_dir_set_player(""));
}

/* Set a file's time to two days ago. */
static void make_old(const char *path)
{
    struct utimbuf t;
    t.actime = t.modtime = time(NULL) - 2 * 24 * 60 * 60;
    CHECK(utime(path, &t) == 0);
}

static void test_atomic_saves(void)
{
    const char *dos = "C:\\ATOM.PLA", *disk = "ATOM.PLA";
    const size_t size = PLA_FILE_SIZE;
    uint16_t h = 0;

    make_pla(g_pla_old, "Old World", 0x11);
    make_pla(g_pla_new, "New World", 0x22);
    set_env("SIMEARTH_BACKUP_DIR", "atom_backups");
    set_env("SIMEARTH_SAVE_FAULT", NULL);

    /* New save: nothing appears until the last byte, then it is there before
     * the guest closes, with no backup and no temp file. */
    remove(disk);
    CHECK(dos_create_file(dos, &h) == 0);
    CHECK(save_bytes(h, g_pla_old, size - 1) == size - 1);
    CHECK(!host_file_exists(disk) && count_names(".", ".lvtmp") == 1);
    CHECK(dos_find_first("*.*") == 0);
    {
        int seen = 0;
        do {
            char name[32];
            read_guest_cstr(0x2500, 0x011E, name, sizeof name);
            if (strstr(name, "ATOM")) seen = 1;
        } while (dos_find_next() == 0);
        CHECK(!seen);
    }
    CHECK(dos_write_file(h, g_pla_old + size - 1, 1) == 1);
    CHECK(file_equals(disk, g_pla_old, size));
    CHECK(count_names(".", ".lvtmp") == 0);
    CHECK(count_names("atom_backups", "ATOM_") == 0);
    /* The published handle stays reserved until the guest closes it. */
    {
        uint16_t other = 0;
        CHECK(dos_create_file("atom_other.dat", &other) == 0 && other != h);
        CHECK(dos_close_file(other) == 0);
    }
    CHECK(dos_close_file(h) == 0);
    CHECK(file_equals(disk, g_pla_old, size));

    /* OVERWRITE No: open, no write, close. */
    CHECK(dos_open_file(dos, 2, &h) == 0);
    CHECK(dos_read_file(h, 0x0210, 4) == 4);
    CHECK(memcmp(g_mem + seg_off(0x2000, 0x0210), g_pla_old, 4) == 0);
    CHECK(dos_close_file(h) == 0);
    CHECK(file_equals(disk, g_pla_old, size));
    CHECK(count_names("atom_backups", "ATOM_") == 0);

    /* Every failure keeps the old bytes, reports 0 to the guest, removes the
     * temp file and survives the guest's cleanup delete. */
    {
        static const struct { const char *fault; size_t accepted; } cases[] = {
            { "short:20000", 19584 }, { "full:20000", 19584 },
            { "short:40980", 40320 }, { "flush", 40320 }, { "publish", 40320 },
        };
        for (int create = 0; create < 2; create++) {
            for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
                set_env("SIMEARTH_SAVE_FAULT", cases[i].fault);
                CHECK((create ? dos_create_file(dos, &h)
                              : dos_open_file(dos, 2, &h)) == 0);
                CHECK(save_bytes(h, g_pla_new, size) == cases[i].accepted);
                CHECK(dos_write_file(h, g_pla_new, 16) == 0);
                CHECK(count_names(".", ".lvtmp") == 0);
                CHECK(dos_close_file(h) == 0);
                CHECK(dos_delete_file(dos) == 0);
                CHECK(file_equals(disk, g_pla_old, size));
            }
        }
        set_env("SIMEARTH_SAVE_FAULT", "temp");
        CHECK(dos_open_file(dos, 2, &h) != 0 && dos_cf());
        CHECK(dos_create_file(dos, &h) != 0 && dos_cf());
        CHECK(file_equals(disk, g_pla_old, size));
        set_env("SIMEARTH_SAVE_FAULT", NULL);
    }

    /* Closing part-way is an error and never publishes the mixed copy. */
    CHECK(dos_open_file(dos, 2, &h) == 0);
    CHECK(save_bytes(h, g_pla_new, 10000) == 10000);
    CHECK(dos_close_file(h) != 0 && g_cpu.ax == 5);
    CHECK(file_equals(disk, g_pla_old, size));
    CHECK(count_names(".", ".lvtmp") == 0);

    /* Reads come from the bytes that were checked, whatever happens to the file. */
    CHECK(dos_open_file(dos, 0, &h) == 0);
    {
        FILE *f = fopen(disk, "wb");
        CHECK(f && fclose(f) == 0);
    }
    CHECK(dos_read_file(h, 0x0210, 4) == 4 &&
          !memcmp(g_mem + seg_off(0x2000, 0x0210), g_pla_old, 4));
    CHECK(dos_close_file(h) == 0 && host_write_file(disk, g_pla_old, size));

    /* The player's planet hides one of that name in the game folder. */
    {
        char other[1100];
        snprintf(other, sizeof other, "%s/%s", sim_runtime_game_dir(), disk);
        CHECK(host_write_file(other, g_pla_new, size));
        for (int own = 1; own >= 0; own--) {
            if (!own) CHECK(remove(disk) == 0);
            CHECK(dos_open_file(dos, 0, &h) == 0);
            CHECK(dos_read_file(h, 0x0210, 128) == 128 &&
                  !memcmp(g_mem + seg_off(0x2000, 0x0210), own ? g_pla_old : g_pla_new, 128));
            CHECK(dos_close_file(h) == 0);
        }
        CHECK(remove(other) == 0 && host_write_file(disk, g_pla_old, size));
    }

    /* An existing save that cannot be read is not "no such file". */
    set_env("SIMEARTH_SAVE_FAULT", "read");
    CHECK(dos_open_file(dos, 2, &h) != 0);
    set_env("SIMEARTH_SAVE_FAULT", NULL);
    CHECK(dos_open_file(dos, 2, &h) != 0);      /* the game opens it twice */
    CHECK(dos_create_file(dos, &h) != 0 && file_equals(disk, g_pla_old, size));
    CHECK(dos_open_file(dos, 2, &h) == 0 && dos_close_file(h) == 0);

    /* A planet that was loaded without the signature can be saved and loaded. */
    g_pla_new[0x41] = 'X';
    CHECK(dos_create_file("NOSIGN.PLA", &h) == 0);
    CHECK(save_bytes(h, g_pla_new, size) == size && dos_close_file(h) == 0);
    CHECK(file_equals("NOSIGN.PLA", g_pla_new, size));
    CHECK(dos_open_file("NOSIGN.PLA", 0, &h) == 0 && dos_close_file(h) == 0);
    CHECK(dos_delete_file("NOSIGN.PLA") == 0);
    g_pla_new[0x41] = 'C';

    /* Termination: part-way keeps the old save; complete but not closed (the
     * guest's "Saved correctly" box) keeps the new one. */
    for (int complete = 0; complete < 2; complete++) {
        jmp_buf jb;
        volatile int reached = 0;
        int before = count_names("atom_backups", "ATOM_");
        sim_set_exit_jmp(&jb);
        if (setjmp(jb) == 0) {
            CHECK(dos_open_file(dos, 2, &h) == 0);
            (void)save_bytes(h, g_pla_new, complete ? size : 30000);
            g_cpu.ax = 0x4C00;
            call_int(0x21);
        } else {
            reached = 1;
        }
        sim_set_exit_jmp(NULL);
        g_sim_exit_active = 0;
        g_cpu.halted = 0;
        CHECK(reached);
        CHECK(file_equals(disk, complete ? g_pla_new : g_pla_old, size));
        CHECK(count_names(".", ".lvtmp") == 0);
        CHECK(count_names("atom_backups", "ATOM_") == before + complete);
    }

    /* A delete that does not follow a failed save still deletes. */
    CHECK(dos_delete_file(dos) == 0 && !host_file_exists(disk));

    /* Overwriting a longer file leaves exactly one image. */
    {
        FILE *f = fopen(disk, "wb");
        CHECK(f != NULL);
        if (f) {
            fwrite(g_pla_old, 1, size, f);
            fwrite("TRAILING", 1, 8, f);
            fclose(f);
        }
        CHECK(dos_open_file(dos, 2, &h) == 0);
        CHECK(save_bytes(h, g_pla_new, size) == size);
        CHECK(dos_close_file(h) == 0);
        CHECK(file_equals(disk, g_pla_new, size));
    }

    /* Read-only target: both the open and the create must fail, so the guest
     * reaches its error modal.  (root on POSIX can write to it anyway.) */
#ifdef _WIN32
    CHECK(SetFileAttributesA(disk, FILE_ATTRIBUTE_READONLY));
    int denied = 1;
#else
    CHECK(chmod(disk, 0444) == 0);
    int denied = access(disk, W_OK) != 0;
#endif
    if (denied) {
        CHECK(dos_open_file(dos, 2, &h) != 0);
        CHECK(dos_create_file(dos, &h) != 0);
        CHECK(file_equals(disk, g_pla_new, size));
    }
#ifdef _WIN32
    CHECK(SetFileAttributesA(disk, FILE_ATTRIBUTE_NORMAL));
#else
    /* Permissions carry over, and a symlink stays a symlink. */
    CHECK(chmod(disk, 0640) == 0);
    remove("LINK.PLA");
    CHECK(symlink(disk, "LINK.PLA") == 0);
    CHECK(dos_open_file("LINK.PLA", 2, &h) == 0);
    CHECK(save_bytes(h, g_pla_old, size) == size);
    CHECK(dos_close_file(h) == 0);
    {
        struct stat st;
        CHECK(lstat("LINK.PLA", &st) == 0 && S_ISLNK(st.st_mode));
        CHECK(stat(disk, &st) == 0 && (st.st_mode & 0777) == 0640);
        CHECK(file_equals(disk, g_pla_old, size));
    }
    remove("LINK.PLA");
#endif

    /* Host-dialog alias: same protection at the chosen path. */
    {
        char alias[32];
        uint16_t sp = g_cpu.sp;
        CHECK(host_write_file("chosen_atom.pla", g_pla_old, size));
        file_dialog_reset_for_tests();
        file_dialog_set_provider(fixed_path_provider, "chosen_atom.pla");
        push16(&g_cpu, 1);
        push16(&g_cpu, 0x2000);
        push16(&g_cpu, 0x0600);
        push16(&g_cpu, 0x2E55);
        push16(&g_cpu, 0xFFFF);
        CHECK(file_dialog_guest_enter(&g_cpu, "ovl24_2E937") == 1 &&
              g_cpu.ax == 1);
        g_cpu.sp = sp;
        read_guest_cstr(0x2000, 0x0600, alias, sizeof alias);
        CHECK(dos_open_file(alias, 2, &h) != 0);
        set_env("SIMEARTH_SAVE_FAULT", "full:5000");
        CHECK(dos_create_file(alias, &h) == 0);
        CHECK(save_bytes(h, g_pla_new, size) < size);
        CHECK(dos_close_file(h) == 0 && dos_delete_file(alias) == 0);
        CHECK(file_equals("chosen_atom.pla", g_pla_old, size));
        set_env("SIMEARTH_SAVE_FAULT", NULL);
        CHECK(dos_create_file(alias, &h) == 0);
        CHECK(save_bytes(h, g_pla_new, size) == size);
        CHECK(dos_close_file(h) == 0);
        CHECK(file_equals("chosen_atom.pla", g_pla_new, size));
        CHECK(count_names("atom_backups", "chosen_atom_") == 1);
        file_dialog_set_provider(NULL, NULL);
        file_dialog_reset_for_tests();
    }

    /* Stale temps: dead or reused process IDs go, live owners and lookalike
     * names stay. */
    {
        char own[64], live[64];
#ifdef _WIN32
        snprintf(own, sizeof own, "A.pla.%d-900.lvtmp", _getpid());
        snprintf(live, sizeof live, "B.pla.4-1.lvtmp"); /* System */
#else
        snprintf(own, sizeof own, "A.pla.%d-900.lvtmp", (int)getpid());
        snprintf(live, sizeof live, "B.pla.%d-1.lvtmp", (int)getppid());
#endif
        CHECK(host_write_file(own, "x", 1) && host_write_file(live, "x", 1));
        CHECK(host_write_file("C.pla.2147480000-1.lvtmp", "x", 1));
        CHECK(host_write_file("notes.lvtmp", "x", 1));
        /* Recent ones may be another computer's; old ones go. */
        CHECK(save_txn_sweep_stale(".") == 0);
        make_old(own);
        make_old(live);
        make_old("C.pla.2147480000-1.lvtmp");
        make_old("notes.lvtmp");
        CHECK(save_txn_sweep_stale(".") == 2);
        CHECK(!host_file_exists(own) && host_file_exists(live) &&
              !host_file_exists("C.pla.2147480000-1.lvtmp") &&
              host_file_exists("notes.lvtmp"));
        remove(live);
        remove("notes.lvtmp");
    }

    /* A plain name that a folder link takes into the game folder. */
    {
        const char *game = sim_runtime_game_dir();
        char leaked[600];
        snprintf(leaked, sizeof leaked, "%s/LEAK.PLA", game);
#ifdef _WIN32
        char cmd[700];
        snprintf(cmd, sizeof cmd, "cmd /c mklink /J glink \"%s\" >nul", game);
        CHECK(system(cmd) == 0);
#else
        CHECK(symlink(game, "glink") == 0);
#endif
        CHECK(dos_create_file("glink\\LEAK.PLA", &h) != 0);
        CHECK(!host_file_exists(leaked) && !host_file_exists("LEAK.PLA"));
#ifdef _WIN32
        CHECK(RemoveDirectoryA("glink"));
#else
        CHECK(unlink("glink") == 0);
#endif
    }

#ifdef _WIN32
    /* Two bytes that are both text in the system code page and valid UTF-8, such
     * as one Chinese character, are the former when the guest supplies them. */
    if (GetACP() == 1252 || GetACP() == 936) {
        const char *odd = "\xCD\xA8.PLA";
        CHECK(dos_create_file(odd, &h) == 0);
        CHECK(save_bytes(h, g_pla_old, size) == size && dos_close_file(h) == 0);
        CHECK(GetFileAttributesA(odd) != INVALID_FILE_ATTRIBUTES);
        CHECK(dos_open_file(odd, 0, &h) == 0 && dos_close_file(h) == 0);
        /* The game would clear its planet before it noticed a file cut short.
         * It never sees bytes after the end, as in old padded downloads. */
        CHECK(host_write_file("CUT.PLA", g_pla_old, size - 1));
        CHECK(dos_open_file("CUT.PLA", 0, &h) != 0);
        FILE *more = fopen("CUT.PLA", "wb");
        CHECK(more && fwrite(g_pla_old, 1, size, more) == (size_t)size &&
              fputs("padding", more) >= 0 && fclose(more) == 0);
        CHECK(dos_open_file("CUT.PLA", 0, &h) == 0);
        CHECK(dos_read_file(h, 0x0210, 4) == 4 &&
              memcmp(g_mem + seg_off(0x2000, 0x0210), g_pla_old, 4) == 0);
        CHECK(dos_close_file(h) == 0 && remove("CUT.PLA") == 0);
        CHECK(dos_delete_file(odd) == 0);
        CHECK(GetFileAttributesA(odd) == INVALID_FILE_ATTRIBUTES);
        char dir[HOST_PATH_MAX];
        CHECK(host_path_from_native("\xCD\xA8", dir, sizeof dir) &&
              strlen(dir) == (GetACP() == 936 ? 3u : 4u));
    }
#endif

    /* Other files are still written in place, even with a fault set. */
    set_env("SIMEARTH_SAVE_FAULT", "full:0");
    CHECK(dos_create_file("plain.dat", &h) == 0);
    CHECK(dos_write_file(h, "PLAIN", 5) == 5);
    CHECK(host_file_size("plain.dat") == 5 && count_names(".", ".lvtmp") == 0);
    CHECK(dos_close_file(h) == 0);
    set_env("SIMEARTH_SAVE_FAULT", NULL);
    set_env("SIMEARTH_BACKUP_DIR", NULL);
}

/* ---- mouse / geometry tests -------------------------------------------- */
static uint16_t mouse_call(uint16_t ax, uint16_t bx, uint16_t cx, uint16_t dx)
{
    g_cpu.ax = ax;
    g_cpu.bx = bx;
    g_cpu.cx = cx;
    g_cpu.dx = dx;
    call_int(0x33);
    return g_cpu.ax;
}

static void test_ui_geometry(void)
{
    int cw = 0, ch = 0, gx = 0, gy = 0;

    ui_target_client_size_for(640, 350, 1920, 1080, &cw, &ch);
    CHECK(cw == 1280 && ch == 700);
    ui_target_client_size_for(720, 348, 1920, 1080, &cw, &ch);
    CHECK(cw == 1440 && ch == 696);
    ui_target_client_size_for(720, 348, 1440, 696, &cw, &ch);
    CHECK(cw == 1440 && ch == 696);
    ui_target_client_size_for(720, 348, 1439, 696, &cw, &ch);
    CHECK(cw == 720 && ch == 348);
    ui_target_client_size_for(720, 348, 1440, 695, &cw, &ch);
    CHECK(cw == 720 && ch == 348);
    ui_target_client_size_for(640, 480, 1280, 960, &cw, &ch);
    CHECK(cw == 1280 && ch == 960);
    ui_target_client_size_for(640, 480, 1280, 959, &cw, &ch);
    CHECK(cw == 640 && ch == 480);
    ui_target_client_size_for(320, 200, 640, 400, &cw, &ch);
    CHECK(cw == 640 && ch == 400);
    ui_target_client_size_for(320, 200, 639, 400, &cw, &ch);
    CHECK(cw == 320 && ch == 200);
    ui_target_client_size_for(0, 0, 0, 0, &cw, &ch);
    CHECK(cw == 1280 && ch == 700);
    ui_target_client_size_for(-1, -5, 0, 0, &cw, &ch);
    CHECK(cw == 1280 && ch == 700);
    ui_target_client_size_for(640, 350, 100, 100, &cw, &ch);
    CHECK(cw == 640 && ch == 350);
    ui_target_client_size_for(640, 350, 0, 0, NULL, NULL);

    /* Virtual canvas selection: normal 2x client keeps native 640x350,
       larger windows expand the virtual canvas at the same base 2x scale,
       explicit scale 1 keeps 1x, and oversized clients raise the physical
       scale until the EGA plane/line-table limits fit. */
    int vw = 0, vh = 0, scale = 0;
    CHECK(ui_virtual_res_for_client(1280, 700, 2, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 640 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(1600, 900, 2, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 800 && vh == 450 && scale == 2);
    CHECK(ui_virtual_res_for_client(1300, 700, 2, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 648 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(1920, 1050, 3, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 960 && vh == 525 && scale == 2);
    CHECK(ui_virtual_res_for_client(960, 525, 1, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 960 && vh == 525 && scale == 1);
    CHECK(ui_virtual_res_for_client(1280, 700, 1, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 640 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(3840, 2160, 2, 640, 350,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 960 && vh == 540 && scale == 4);
    CHECK(ui_virtual_res_for_client(640, 350, 2, 640, 350,
                                    &vw, &vh, &scale) == 0);
    CHECK(vw == 640 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(400, 200, 2, 640, 350,
                                    &vw, &vh, &scale) == 0);
    CHECK(vw == 640 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(0, 0, 2, 640, 350,
                                    &vw, &vh, &scale) == 0);
    CHECK(vw == 640 && vh == 350 && scale == 2);
    CHECK(ui_virtual_res_for_client(1600, 1000, 2, 720, 480,
                                    &vw, &vh, &scale) == 1);
    CHECK(vw == 800 && vh == 500 && scale == 2);

    gx = gy = -1;
    CHECK(ui_map_client_point(0, 0, 1280, 700, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 0 && gy == 0);
    CHECK(ui_map_client_point(1279, 699, 1280, 700, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 639 && gy == 349);
    CHECK(ui_map_client_point(640, 350, 1280, 700, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 320 && gy == 175);
    /* resized windows: integer floor mapping stays inside 0..639/0..349 */
    CHECK(ui_map_client_point(240, 131, 480, 263, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 320 && gy == 174);
    CHECK(ui_map_client_point(479, 262, 480, 263, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 638 && gy == 348);
    CHECK(ui_map_client_point(480, 262, 960, 525, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 320 && gy == 174);
    CHECK(ui_map_client_point(959, 524, 960, 525, 640, 350, &gx, &gy) == 1);
    CHECK(gx == 639 && gy == 349);
    gx = 77; gy = 88;
    CHECK(ui_map_client_point(10, 10, 0, 700, 640, 350, &gx, &gy) == 0);
    CHECK(gx == 77 && gy == 88);
    CHECK(ui_map_client_point(10, 10, 1280, 0, 640, 350, &gx, &gy) == 0);
    CHECK(ui_map_client_point(10, 10, 1280, 700, 0, 350, &gx, &gy) == 0);
    CHECK(gx == 77 && gy == 88);
}

static void test_mouse_int33(void)
{
    test_ui_geometry();
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    reset_dispatch();

    /* Reset defaults to 2 buttons and 640x200 device range. Host coordinates
       are 640x350 UI pixels mapped into the active device range. */
    g_host_mx = 320; g_host_my = 175; g_host_mb = 0;
    CHECK(mouse_call(0x0000, 0, 0, 0) == 0xFFFF);
    CHECK(g_cpu.bx == 2);
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.bx == 0 && g_cpu.cx == 320 && g_cpu.dx == 100);

    /* Set ranges 100..500 x 50..250; mapping scales and clamps. */
    mouse_call(0x0007, 0, 100, 500);
    mouse_call(0x0008, 0, 50, 250);
    g_host_mx = 320; g_host_my = 175; g_host_mb = 0;
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.cx == 300 && g_cpu.dx == 150);
    g_host_mx = -100; g_host_my = -100;
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.cx == 100 && g_cpu.dx == 50);
    g_host_mx = 1000; g_host_my = 1000;
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.cx == 500 && g_cpu.dx == 250);

    /* Expanded virtual canvas: the guest raises the INT 33 device range to
       virtual width/height - 4; host virtual-pixel coordinates map 1:1
       against the active video size instead of being divided by 640x350. */
    CHECK(video_init() == 0);
    video_set_mode(0x10);
    video_set_custom_size(960, 525, 120);
    mouse_call(0x0000, 0, 0, 0);
    mouse_call(0x0007, 0, 0, 956);
    mouse_call(0x0008, 0, 0, 521);
    g_host_mx = 50; g_host_my = 29; g_host_mb = 0;
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.cx == 49 && g_cpu.dx == 28);
    g_host_mx = 958; g_host_my = 524; g_host_mb = 0;
    mouse_call(0x0003, 0, 0, 0);
    CHECK(g_cpu.cx == 955 && g_cpu.dx == 521);
    CHECK(video_init() == 0);

    /* Reset ranges again; motion counters (AX=0Bh) report deltas. */
    g_host_mx = 320; g_host_my = 175; g_host_mb = 0;
    mouse_call(0x0000, 0, 0, 0);
    g_host_mx = 100; g_host_my = 100;
    mouse_call(0x000B, 0, 0, 0); /* establishes baseline */
    g_host_mx = 150; g_host_my = 120;
    mouse_call(0x000B, 0, 0, 0);
    CHECK((int16_t)g_cpu.cx == 50 && (int16_t)g_cpu.dx == 11);
    mouse_call(0x000B, 0, 0, 0);
    CHECK((int16_t)g_cpu.cx == 0 && (int16_t)g_cpu.dx == 0);
    g_host_mx = 50; g_host_my = 60;
    mouse_call(0x000B, 0, 0, 0);
    CHECK((int16_t)g_cpu.cx == -100 && (int16_t)g_cpu.dx == -34);

    /* Press/release counters for left and right buttons. */
    g_host_mx = 100; g_host_my = 50; g_host_mb = 0;
    mouse_call(0x0003, 0, 0, 0);
    g_host_mb = 1;
    CHECK(mouse_call(0x0005, 0, 0, 0) == 1);
    CHECK(g_cpu.bx == 1 && g_cpu.cx == 100 && g_cpu.dx == 28);
    CHECK(mouse_call(0x0005, 0, 0, 0) == 1);
    CHECK(g_cpu.bx == 0);
    g_host_mb = 0;
    CHECK(mouse_call(0x0006, 0, 0, 0) == 0);
    CHECK(g_cpu.bx == 1 && g_cpu.cx == 100 && g_cpu.dx == 28);
    CHECK(mouse_call(0x0006, 0, 0, 0) == 0);
    CHECK(g_cpu.bx == 0);
    g_host_mb = 2;
    CHECK(mouse_call(0x0005, 1, 0, 0) == 2);
    CHECK(g_cpu.bx == 1);
    CHECK(mouse_call(0x0005, 1, 0, 0) == 2);
    CHECK(g_cpu.bx == 0);
    g_host_mb = 0;
    CHECK(mouse_call(0x0006, 1, 0, 0) == 0);
    CHECK(g_cpu.bx == 1);
    CHECK(mouse_call(0x0006, 1, 0, 0) == 0);
    CHECK(g_cpu.bx == 0);

    /* AX=0Ch user callback via recomp_enter/mouse_poll_callbacks: event mask
       filtering, button/move events and AX/BX/CX/DX payload. */
    g_host_mx = 100; g_host_my = 50; g_host_mb = 0;
    mouse_call(0x0000, 0, 0, 0);
    mouse_call(0x0003, 0, 0, 0);
    g_cpu.es = 0x1692;
    mouse_call(0x000C, 0, 0x0007, 0x0483);
    reset_dispatch();
    g_cpu.ax = 0xAAAA; g_cpu.bx = 0xBBBB; g_cpu.cx = 0xCCCC; g_cpu.dx = 0xDDDD;
    g_cpu.cs = 0x1000; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    recomp_enter("fn_cb_init"); /* initializes callback baseline, no event */
    CHECK(g_disp_count == 0);
    g_host_mx = 120; g_host_my = 60; g_host_mb = 1;
    recomp_enter("fn_cb1");
    CHECK(g_disp_count == 1);
    CHECK(g_disp_seg == 0x1692 && g_disp_off == 0x0483);
    CHECK(g_disp_ax == 0x0003); /* move|left press */
    CHECK(g_disp_bx == 1);
    CHECK(g_disp_cx == 120 && g_disp_dx == 34);
    CHECK(g_cpu.ax == 0xAAAA && g_cpu.bx == 0xBBBB && g_cpu.cx == 0xCCCC &&
          g_cpu.dx == 0xDDDD && g_cpu.cs == 0x1000 && g_cpu.sp == 0x1000 &&
          g_cpu.flags == 0x0202);
    recomp_enter("fn_cb2"); /* same state: no event */
    CHECK(g_disp_count == 1);
    g_host_mb = 0;
    recomp_enter("fn_cb3");
    CHECK(g_disp_count == 2 && g_disp_ax == 0x0004); /* left release */
    CHECK(g_disp_bx == 0 && g_disp_cx == 120 && g_disp_dx == 34);
    g_host_mx = 130;
    recomp_enter("fn_cb4");
    CHECK(g_disp_count == 3 && g_disp_ax == 0x0001); /* move only */
    CHECK(g_disp_cx == 130 && g_disp_dx == 34);
    /* Press accepted with full mask, then motion filtered out while mask=4. */
    g_host_mb = 1;
    recomp_enter("fn_cb5");
    CHECK(g_disp_count == 4 && g_disp_ax == 0x0002);
    g_cpu.es = 0x1692;
    mouse_call(0x000C, 0, 0x0004, 0x0483);
    g_host_mx = 140;
    recomp_enter("fn_cb6");
    CHECK(g_disp_count == 4); /* move filtered by mask 4 */
    g_host_mb = 0;
    recomp_enter("fn_cb7");
    CHECK(g_disp_count == 5 && g_disp_ax == 0x0004);
    CHECK(g_disp_bx == 0 && g_disp_cx == 140 && g_disp_dx == 34);
    /* Disable callback and confirm no further dispatch. */
    g_cpu.es = 0;
    mouse_call(0x000C, 0, 0, 0);
    g_host_mx = 150; g_host_mb = 1;
    recomp_enter("fn_cb8");
    CHECK(g_disp_count == 5);
}

/* ---- mouse wheel over the guest Help window ---------------------------- */
#define WHEEL_DGROUP    0x5169u
#define WHEEL_WIN_SEG   0x4B2Du
#define WHEEL_OBJ_SEG   0x6000u
#define WHEEL_SLOT_SEG  0x7000u
#define WHEEL_TEXT_SEG  0x7100u
#define WHEEL_HELP_ID   26u
#define WHEEL_OBJ_TEXT  0x200u
#define WHEEL_OBJ_SCROLL 0x280u
#define WHEEL_OBJ_TITLE 0x100u

static void wheel_set_rect(uint16_t wseg, uint16_t id, int l, int t, int r, int b)
{
    uint16_t rec = (uint16_t)(0x800u + id * 0x1Du);
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 0), 0);      /* table base */
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 2), WHEEL_OBJ_SEG);
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 5), (uint16_t)l);
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 7), (uint16_t)t);
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 9), (uint16_t)r);
    mem_write16(&g_cpu, wseg, (uint16_t)(rec + 11), (uint16_t)b);
}

static void wheel_setup_help_memory(int nlines)
{
    static const uint16_t off[6] = {
        0x20, 0x60, WHEEL_OBJ_TITLE, 0x140, WHEEL_OBJ_TEXT, WHEEL_OBJ_SCROLL
    };
    /* DGROUP pointers to the window table and z-order stack. */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xC88A, WHEEL_WIN_SEG);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xC8A0, WHEEL_DGROUP);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x7FD4, 14); /* line height */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x7FAA, 640); /* screen size */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x7FAC, 350);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0xFFFF); /* no open menu */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9978, 0); /* no saved clip state */
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 0);  /* no button held */
    /* Window 26 (Help) rect covers (103,116)-(513,287). */
    wheel_set_rect(WHEEL_WIN_SEG, WHEEL_HELP_ID, 103, 116, 513, 287);
    /* Object table: count 6, offsets to five object structs. */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, 0, 6);
    for (int i = 0; i < 6; i++)
        mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(2 + i * 2), off[i]);
    /* Object 2: title-bar text "Help" (inline at +0x24, type 5). */
    mem_write8(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TITLE + 0x21), 5);
    put_bytes(WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TITLE + 0x24),
              "Help\0", 5);
    /* Object 4: scrollable text pane (type 8), 104,132..496,286. */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 4), 104);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 8), 496);
    mem_write8(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 0x21), 8);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 6), 132);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 10), 286);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 0x24),
                0x0040);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TEXT + 0x26),
                WHEEL_SLOT_SEG);
    /* Far-pointer slot in WHEEL_SLOT_SEG:0x0040 -> WHEEL_TEXT_SEG:0x0100. */
    mem_write16(&g_cpu, WHEEL_SLOT_SEG, 0x0040, 0x0100);
    mem_write16(&g_cpu, WHEEL_SLOT_SEG, 0x0042, WHEEL_TEXT_SEG);
    /* Object 5: vertical scrollbar (type 7) linked to text object 4, at
     * 496,131..513,272. */
    static const uint16_t bar[4] = { 496, 131, 513, 272 };
    for (int i = 0; i < 4; i++)
        mem_write16(&g_cpu, WHEEL_OBJ_SEG,
                    (uint16_t)(WHEEL_OBJ_SCROLL + 4 + i * 2), bar[i]);
    mem_write8(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x21), 7);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 0);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x26),
                0x1A04);
    /* NUL-terminated non-empty text lines followed by an empty terminator. */
    uint16_t p = 0x0100;
    for (int i = 0; i < nlines; i++) {
        char line[4] = { 'L', (char)('A' + (i % 26)), 0 };
        put_bytes(WHEEL_TEXT_SEG, p, line, 3);
        p = (uint16_t)(p + 3);
    }
    mem_write8(&g_cpu, WHEEL_TEXT_SEG, p, 0);
    /* Z-order stack: Help topmost over map window 1. */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, WHEEL_HELP_ID);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9930, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9932, 0x8000);
}

static void wheel_service_int16(void)
{
    uint16_t saved_ax = g_cpu.ax;
    g_cpu.ax = 0x0200; /* INT 16h get shift state: no keyboard ring effect */
    call_int(0x16);
    g_cpu.ax = (uint16_t)((saved_ax & 0xFF00u) | (g_cpu.ax & 0x00FFu));
}

/* ---- host commands and calls at the main loop (host/guest_command.h) ---- */
#define HC_DGROUP 0x5169u
#define HC_FILE_SEG 0x3000u

static int g_hc_calls, g_hc_ok;

static int hc_call(void *user, CPU *cpu)
{
    g_hc_calls++;
    g_hc_ok = cpu == &g_cpu && cpu->ds == HC_DGROUP && !(cpu->flags & FLAG_DF) &&
              cpu->sp == 0x1000 && mem_read16(cpu, HC_DGROUP, 0x10D4) == 1 &&
              !guest_ui_idle(cpu->mem, MEM_SIZE);
    /* The event loop as a dialog would run it: no other item may start. */
    GuestCmdTicket inner = guest_command_submit_call(hc_call, user, 0, 0);
    recomp_enter("fn_04CA4");
    guest_command_cancel(inner);
    cpu->ax = 1; cpu->ds = 0x1234; cpu->sp = 0x0F00; cpu->bp = 7;
    return *(int *)user;
}

/* Enter a guest function as generated code does, which reaches a hook only if the
 * function is in g_hooked_fns.  The first calls after a start all do. */
static void hc_enter_site(const char *fn)
{
    unsigned char site = 0;
    for (int i = 0; i < 140; i++) {
        unsigned char plain = 0;
        recomp_enter_site("fn_00000", &plain);
    }
    recomp_enter_site(fn, &site);
}

/* Enter fn_04CA4 the way segment seg calls it. */
static void hc_enter(uint16_t seg)
{
    mem_write16(&g_cpu, g_cpu.ss, g_cpu.sp, 0xFFFF);
    mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2), seg);
    hc_enter_site("fn_04CA4");
}

static void test_host_commands(void)
{
    static int ok = 0;
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    guest_command_reset();
    g_cpu.es = 0;
    g_cpu.ax = 0x000C;
    call_int(0x33);
    g_cpu.ax = 0xAAAA; g_cpu.bp = 0x3333; g_cpu.ds = HC_DGROUP;
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0602;     /* DF set */
    mem_write16(&g_cpu, HC_DGROUP, 0xC472, HC_FILE_SEG);
    mem_write16(&g_cpu, HC_DGROUP, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_OFFSET, 0xFFFF);
    CHECK(guest_ui_idle(g_cpu.mem, MEM_SIZE));
    CHECK(!guest_ui_idle(NULL, MEM_SIZE) && !guest_ui_idle(g_cpu.mem, 0x1000));

    g_hc_calls = 0;
    guest_command_submit_call(hc_call, &ok, 0, 0);
    /* Each of these holds it back. */
    hc_enter(0x048D);                       /* inside a simulation step */
    g_cpu.ds = 0x2000;
    hc_enter(0x0D85);
    g_cpu.ds = HC_DGROUP;
    static const struct { uint16_t seg, off, busy, idle; } block[] = {
        { HC_DGROUP, 0x10D4, 1, 0 },
        { HC_DGROUP, SIMEARTH_SYM_UI_EVENT_QUEUE_COUNT_OFFSET, 1, 0 },
        { HC_DGROUP, 0xA424, 1, 0 },
        { HC_DGROUP, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_OFFSET, 0, 0xFFFF },
        { HC_FILE_SEG, 0x1396, 2, 0 },
    };
    for (size_t i = 0; i < sizeof block / sizeof block[0]; i++) {
        mem_write16(&g_cpu, block[i].seg, block[i].off, block[i].busy);
        CHECK(!guest_ui_idle(g_cpu.mem, MEM_SIZE));
        hc_enter(0x0D85);
        mem_write16(&g_cpu, block[i].seg, block[i].off, block[i].idle);
    }
    CHECK(g_hc_calls == 0);

    hc_enter(0x0D85);
    CHECK(g_hc_calls == 1 && g_hc_ok && !guest_command_busy());
    CHECK(guest_ui_idle(g_cpu.mem, MEM_SIZE));
    CHECK(g_cpu.ax == 0xAAAA && g_cpu.bp == 0x3333 && g_cpu.ds == HC_DGROUP &&
          g_cpu.sp == 0x1000 && g_cpu.flags == 0x0602);

    /* Work for a planet is dropped once File -> Load or New Planet replaces it,
     * but not when other code calls the same functions. */
    static const struct { const char *fn; uint16_t from, planet; int drops; }
        entry[] = {
        { "fn_037C3", SIMEARTH_SYM_LOAD_PLANET_READER_SEGMENT, 0, 1 },
        { "fn_037C3", SIMEARTH_SYM_LOAD_PLANET_READER_SEGMENT, 1, 0 },
        { "fn_037C3", 0x0357, 0, 0 },
        { "fn_1C0D3", SIMEARTH_SYM_NEW_PLANET_START_FLOW_SEGMENT, 1, 1 },
        { "fn_1C0D3", 0x0862, 1, 0 },
    };
    for (size_t i = 0; i < sizeof entry / sizeof entry[0]; i++) {
        uint16_t seg = SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_SEGMENT;
        uint16_t off = SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET;
        GuestCmdReason why;
        GuestCmdTicket t = guest_command_submit_call(hc_call, &ok,
                                                     GUEST_CMD_NEEDS_PLANET, 0);
        mem_write16(&g_cpu, seg, off, entry[i].planet);
        mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2), entry[i].from);
        hc_enter_site(entry[i].fn);
        mem_write16(&g_cpu, seg, off, 1);
        hc_enter(0x0D85);
        CHECK(guest_command_state(t, &why) ==
              (entry[i].drops ? GUEST_CMD_REJECTED : GUEST_CMD_FINISHED));
        CHECK(!entry[i].drops || why == GUEST_CMD_OTHER_PLANET);
        mem_write16(&g_cpu, seg, off, 0);
        guest_command_reset();
        guest_speed_reset();
    }

    /* A menu command goes through ui_event_post(0xFD00 | n, 0, 0, 0, 0). */
    reset_dispatch();
    GuestCmdTicket menu = guest_command_submit(0x10, 0, 0);
    hc_enter(0x0D85);
    CHECK(g_disp_count == 1 && g_disp_seg == SIMEARTH_SYM_UI_EVENT_POST_SEGMENT &&
          g_disp_off == SIMEARTH_SYM_UI_EVENT_POST_OFFSET);
    CHECK(mem_read16(&g_cpu, 0x8000, (uint16_t)(g_disp_sp + 4)) == 0xFD10u);
    CHECK(!(g_disp_flags & FLAG_DF) && g_cpu.sp == 0x1000 && g_cpu.flags == 0x0602);
    /* Its handler takes a far pointer to the event, with the number at +0Ch. */
    CHECK(guest_command_state(menu, NULL) == GUEST_CMD_POSTED);
    mem_write16(&g_cpu, 0x8000, 0x1004, 0x3000);
    mem_write16(&g_cpu, 0x8000, 0x1006, HC_DGROUP);
    mem_write8(&g_cpu, HC_DGROUP, 0x300C, 0x10);
    hc_enter_site("fn_0BBB5");
    CHECK(guest_command_state(menu, NULL) == GUEST_CMD_DELIVERED);
    guest_command_reset();
}

/* ---- event log hooks (docs/EVENT_LOG.md) --------------------------------- */

/* Enter fn; the guest must not notice.  Returns the entries it added. */
static int ev_enter(const char *fn, int first)
{
    static uint8_t mem[MEM_SIZE];
    uint32_t before = event_log_latest();
    unsigned char site = 0;
    if (!first) hc_enter_site("fn_00000");      /* past the first 140 calls */
    CPU cpu = g_cpu;
    memcpy(mem, g_cpu.mem, MEM_SIZE);
    recomp_enter_site(fn, &site);
    CHECK(memcmp(mem, g_cpu.mem, MEM_SIZE) == 0);
    CHECK(memcmp(&cpu, &g_cpu, sizeof cpu) == 0);
    return (int)(event_log_latest() - before);
}

static void test_event_hooks(void)
{
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    clear_keys();
    reset_dispatch();
    event_log_reset();
    g_cpu.ds = HC_DGROUP; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    mem_write16(&g_cpu, HC_DGROUP, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET, 3);
    mem_write16(&g_cpu, HC_DGROUP, 0xC228, 0x3B2D);
    mem_write16(&g_cpu, 0x3B2D, 0xEBB1 + 3 * 4, 0x0100);
    mem_write16(&g_cpu, 0x3B2D, 0xEBB1 + 3 * 4 + 2, 0x3000);
    put_bytes(0x3000, 0x0100, "Too hot", 8);
    mem_write16(&g_cpu, 0x8000, 0x1004, 3);     /* advisor notice 3 */

    CHECK(ev_enter("fn_022D1", 1) == 0);        /* off */
    CHECK(ev_enter("fn_022D1", 0) == 0);
    event_log_enable(1);
    CHECK(ev_enter("fn_022D1", 1) == 1);
    const EventLogEntry *e = event_log_next(0);
    CHECK(e && !strcmp(e->notice.text, "Too hot") && e->count == 1);
    CHECK(ev_enter("fn_022D1", 0) == 0);
    CHECK(e->count == 2);                       /* once for each call */

    /* sim_step counts the steps and sees the war flags change. */
    CHECK(ev_enter("fn_0D93F", 0) == 0);
    mem_write8(&g_cpu, 0x3B2D, 0xEC6C, 1);
    CHECK(ev_enter("fn_0D93F", 0) == 1);
    CHECK(ev_enter("fn_0D93F", 0) == 0);
    for (int i = 0; i < 32; i++) ev_enter("fn_0D93F", 0);
    CHECK(ev_enter("fn_022D1", 0) == 1);

    /* Another planet: a new section, whose war was already on. */
    uint32_t planet = event_log_find(event_log_latest())->planet;
    mem_write8(&g_cpu, 0x3B2D, 0xEC6C, 0);
    mem_write16(&g_cpu, HC_DGROUP, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET, 0);
    mem_write16(&g_cpu, 0x8000, 0x1002, SIMEARTH_SYM_LOAD_PLANET_READER_SEGMENT);
    hc_enter_site("fn_037C3");
    mem_write16(&g_cpu, HC_DGROUP, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET, 3);
    mem_write8(&g_cpu, 0x3B2D, 0xEC6C, 1);
    CHECK(ev_enter("fn_0D93F", 0) == 0);
    CHECK(ev_enter("fn_022D1", 0) == 1);
    CHECK(event_log_find(event_log_latest())->planet == planet + 1);
    event_log_reset();
}

/* ---- assists (docs/ASSISTS.md) ------------------------------------------- */

/* map_event_start(4, 6, type) called from segment from.  Returns 1 if the body is
 * skipped, which must pop the return address and touch nothing else. */
static int as_event(uint16_t from, uint16_t type)
{
    static uint8_t mem[MEM_SIZE];
    unsigned char site = 0;
    mem_write16(&g_cpu, 0x8000, 0x1000, 0xFFFF);
    mem_write16(&g_cpu, 0x8000, 0x1002, from);
    mem_write16(&g_cpu, 0x8000, 0x1004, 4);
    mem_write16(&g_cpu, 0x8000, 0x1006, 6);
    mem_write16(&g_cpu, 0x8000, 0x1008, type);
    hc_enter_site("fn_00000");
    CPU cpu = g_cpu;
    memcpy(mem, g_cpu.mem, MEM_SIZE);
    int skipped = recomp_enter_site("fn_00F08", &site);
    CHECK(memcmp(mem, g_cpu.mem, MEM_SIZE) == 0);
    CHECK(g_cpu.sp == (skipped ? 0x1004 : 0x1000));
    g_cpu.sp = cpu.sp;
    CHECK(memcmp(&cpu, &g_cpu, sizeof cpu) == 0);
    return skipped;
}

/* Energy used after omega_readout_refresh is entered with used spent. */
static uint32_t as_energy(uint32_t used)
{
    unsigned char site = 0;
    uint16_t off = SIMEARTH_SYM_OMEGA_ENERGY_USED_OFFSET;
    mem_write16(&g_cpu, HC_DGROUP, off, (uint16_t)used);
    mem_write16(&g_cpu, HC_DGROUP, (uint16_t)(off + 2), (uint16_t)(used >> 16));
    mem_write16(&g_cpu, HC_DGROUP, (uint16_t)(off + 4), 5000);
    CHECK(recomp_enter_site("fn_055DD", &site) == 0);
    CHECK(mem_read16(&g_cpu, HC_DGROUP, (uint16_t)(off + 4)) == 5000);
    return mem_read16(&g_cpu, HC_DGROUP, off) |
           (uint32_t)mem_read16(&g_cpu, HC_DGROUP, (uint16_t)(off + 2)) << 16;
}

static void test_assists(void)
{
    /* Segments of callers: random rolls, then MAP.OVL's tools and running events. */
    static const uint16_t rolls[] = { 0x0000, 0x2D9C, 0x2F5D, 0x3015 };
    static const uint16_t others[] = { 0x2E55, 0x00F0 };
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);             /* a timer tick would write the stack */
    clear_keys();
    reset_dispatch();
    g_cpu.ds = HC_DGROUP; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    assist_all_off();

    for (int mode = ASSIST_DISASTERS_NORMAL; mode <= ASSIST_DISASTERS_OFF; mode++) {
        assist_set(ASSIST_DISASTERS, mode);
        for (uint16_t type = 0; type < 16; type++) {
            /* War and exodus are not disasters; 13 to 15 never start this way. */
            int disaster = type < 13 && type != 4 && type != 7 && type != 10 && type != 8;
            for (int i = 0; i < 4; i++) {
                int n = 0;
                for (int k = 0; k < 8; k++) n += as_event(rolls[i], type);
                CHECK(n == (!disaster || !mode ? 0 :
                            mode == ASSIST_DISASTERS_FEWER ? 6 : 8));
            }
            for (int i = 0; i < 2; i++) CHECK(!as_event(others[i], type));
        }
    }
    CHECK(as_energy(1234) == 1234);             /* each assist is on its own */
    assist_all_off();
    CHECK(as_energy(0x12345) == 0x12345);
    assist_set(ASSIST_ENERGY, 1);
    CHECK(as_energy(0x12345) == 0 && as_energy(0) == 0);
    CHECK(!as_event(0x2D9C, 0));

    /* A new or loaded planet ends them; a call that is neither does not. */
    static const struct { const char *fn; uint16_t from; int ends; } entry[] = {
        { "fn_037C3", 0x1234, 0 },
        { "fn_037C3", SIMEARTH_SYM_LOAD_PLANET_READER_SEGMENT, 1 },
        { "fn_1C0D3", SIMEARTH_SYM_NEW_PLANET_START_FLOW_SEGMENT, 1 },
    };
    for (int i = 0; i < 3; i++) {
        assist_set(ASSIST_ENERGY, 1);
        assist_set(ASSIST_DISASTERS, ASSIST_DISASTERS_OFF);
        mem_write16(&g_cpu, HC_DGROUP, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET, 0);
        mem_write16(&g_cpu, 0x8000, 0x1002, entry[i].from);
        hc_enter_site(entry[i].fn);
        CHECK(assist_active() == !entry[i].ends);
    }
    CHECK(as_energy(77) == 77);
    assist_all_off();
    assist_take_ended();
    guest_command_reset();
}

/* ---- added Speed menu rows and step pacing (docs/MENU_SPEED.md) --------- */
#define SP_ROOT_SEG 0x3100u
#define SP_ITEMS_SEG 0x3110u

/* A Speed menu of seven items, and menu_key_table entries around the digits. */
static void speed_menu_setup(void)
{
    static const uint16_t keys[][2] = {
        { 0x0842, 0xFE06 }, { '0', 0xFD53 }, { '1', 0xFD52 }, { '2', 0xFD51 },
        { '3', 0xFD50 }, { 0x000E, 0xFD00 }, { 0x0015, 0xFD41 }, { 0, 0 }
    };
    CHECK(init_image("selftest.rom") == 0);
    reset_dispatch();
    g_cpu.ds = HC_DGROUP; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    mem_write16(&g_cpu, HC_DGROUP, 0xA394, 0);
    mem_write16(&g_cpu, HC_DGROUP, 0xA396, SP_ROOT_SEG);
    mem_write16(&g_cpu, SP_ROOT_SEG, 0x18, 0);
    mem_write16(&g_cpu, SP_ROOT_SEG, 0x1A, SP_ITEMS_SEG);
    for (uint16_t i = 0; i < 7; i++) {
        mem_write16(&g_cpu, SP_ITEMS_SEG, (uint16_t)(i * 4), (uint16_t)(0x40 + i * 4));
        mem_write16(&g_cpu, SP_ITEMS_SEG, (uint16_t)(i * 4 + 2), SP_ITEMS_SEG);
    }
    for (uint16_t i = 0; i < 8; i++)
        for (uint16_t w = 0; w < 2; w++)
            mem_write16(&g_cpu, HC_DGROUP, (uint16_t)(
                SIMEARTH_SYM_MENU_KEY_TABLE_OFFSET + i * 4 + w * 2), keys[i][w]);
}

static uint16_t speed_key_target(int i)
{
    return mem_read16(&g_cpu, HC_DGROUP, (uint16_t)(
        SIMEARTH_SYM_MENU_KEY_TABLE_OFFSET + i * 4 + 2));
}

/* Steps the main loop takes in ticks timer ticks.  delay is what the guest
 * passes for the speed; gaps gets the ticks between steps, first ones first. */
static int speed_steps(uint16_t mode, uint32_t delay, int ticks, int gaps[64])
{
    const uint16_t saved = 0x2000;
    int steps = 0, last = 0;
    uint32_t start = 0xFFF0;                    /* crosses a word boundary */
    mem_write16(&g_cpu, HC_DGROUP, 0x0D32, mode);
    mem_write16(&g_cpu, HC_DGROUP, saved, (uint16_t)start);
    mem_write16(&g_cpu, HC_DGROUP, saved + 2, (uint16_t)(start >> 16));
    for (int t = 1; t <= ticks; t++) {
        uint32_t now = start + (uint32_t)t;
        mem_write16(&g_cpu, 0x1692, 0x0127, (uint16_t)now);
        mem_write16(&g_cpu, 0x1692, 0x0129, (uint16_t)(now >> 16));
        for (int pass = 0; pass < 3; pass++) {  /* the loop spins in a tick */
            g_cpu.sp = 0x1000;
            mem_write16(&g_cpu, 0x8000, 0x1000, 0xFFFF);
            mem_write16(&g_cpu, 0x8000, 0x1002, 0x0D85);
            mem_write16(&g_cpu, 0x8000, 0x1004, saved);
            mem_write16(&g_cpu, 0x8000, 0x1006, HC_DGROUP);
            mem_write16(&g_cpu, 0x8000, 0x1008, (uint16_t)delay);
            int due;
            if (recomp_enter("fn_1AF13")) {
                CHECK(g_cpu.sp == 0x1004);
                due = g_cpu.ax;
            } else {                            /* the game's own body */
                uint32_t was = mem_read16(&g_cpu, HC_DGROUP, saved) |
                    (uint32_t)mem_read16(&g_cpu, HC_DGROUP, saved + 2) << 16;
                due = now >= was + delay;
                if (due) {
                    mem_write16(&g_cpu, HC_DGROUP, saved, (uint16_t)now);
                    mem_write16(&g_cpu, HC_DGROUP, saved + 2, (uint16_t)(now >> 16));
                }
            }
            if (!due) continue;
            if (steps < 64) gaps[steps] = t - last;
            last = t;
            steps++;
        }
    }
    return steps;
}

static void test_speed_menu(void)
{
    static const uint16_t want[] = { 0xFE06, 0xFD55, 0xFD54, 0xFD53, 0xFD52,
                                     0xFD00, 0xFD41 };
    int gaps[64];
    speed_menu_setup();
    recomp_enter("fn_0BA90");
    CHECK(mem_read16(&g_cpu, SP_ROOT_SEG, 0x1A) == 0xE000);
    for (int i = 0; i < 7; i++) CHECK(speed_key_target(i) == want[i]);
    /* The game may load the menu again. */
    mem_write16(&g_cpu, SP_ROOT_SEG, 0x18, 0);
    mem_write16(&g_cpu, SP_ROOT_SEG, 0x1A, SP_ITEMS_SEG);
    recomp_enter("fn_0BA90");
    CHECK(mem_read16(&g_cpu, SP_ROOT_SEG, 0x1A) == 0xE000);
    for (int i = 0; i < 7; i++) CHECK(speed_key_target(i) == want[i]);

    /* Fast is left to the game, which passes 3.  Ultra Fast alternates between
     * 1 and 2 ticks, so it takes twice as many steps. */
    CHECK(speed_steps(GUEST_SPEED_FAST, 3, 60, gaps) == 20);
    for (int i = 0; i < 20; i++) CHECK(gaps[i] == 3);
    /* Selecting it restarts the pattern. */
    mem_write16(&g_cpu, 0x8000, 0x1004, 0x3000);
    mem_write16(&g_cpu, 0x8000, 0x1006, HC_DGROUP);
    mem_write8(&g_cpu, HC_DGROUP, 0x300C, 0x51);
    g_cpu.sp = 0x1000;
    recomp_enter("fn_0BBB5");
    CHECK(mem_read16(&g_cpu, HC_DGROUP, 0x0D32) == GUEST_SPEED_ULTRA_FAST);
    CHECK(speed_steps(GUEST_SPEED_ULTRA_FAST, 3, 60, gaps) == 40);
    for (int i = 0; i < 40; i++) CHECK(gaps[i] == 1 + i % 2);
    CHECK(speed_steps(GUEST_SPEED_UNCAPPED, 3, 10, gaps) == 30);
    guest_command_reset();
    guest_speed_reset();
}

static void test_help_mousewheel(void)
{
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    clear_wheels();
    reset_dispatch();
    /* Ensure no guest mouse callback from earlier tests is active. */
    g_cpu.es = 0;
    g_cpu.ax = 0x000C;
    call_int(0x33);

    wheel_setup_help_memory(27); /* 27 lines, 11 visible -> max line 16 */
    g_cpu.ax = 0xAAAA; g_cpu.bx = 0xBBBB; g_cpu.cx = 0xCCCC;
    g_cpu.dx = 0xDDDD; g_cpu.si = 0x1111; g_cpu.di = 0x2222;
    g_cpu.bp = 0x3333; g_cpu.es = 0x4444; g_cpu.ds = 0x2000;
    g_cpu.cs = 0x1000; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    g_cpu.flags = 0x0202;

    /* Wheel down inside the open Help window scrolls 3 lines via fn_1ED68. */
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 1);
    CHECK(g_disp_seg == 0x1ECC && g_disp_off == 0x00A8);
    CHECK(g_disp_sp == 0x0FF6u);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, g_disp_sp) == 0xFFFFu);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 2)) == 0x1ECCu);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 4)) == 0x1A05u);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 6)) == 3u);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 8)) == 1u);
    CHECK(g_wheelq_head == g_wheelq_tail);
    /* Interrupted CPU state is fully restored, including DS. */
    CHECK((g_cpu.ax & 0xFF00) == 0xAA00 && g_cpu.bx == 0xBBBB &&
          g_cpu.cx == 0xCCCC && g_cpu.dx == 0xDDDD);
    CHECK(g_cpu.si == 0x1111 && g_cpu.di == 0x2222 &&
          g_cpu.bp == 0x3333 && g_cpu.es == 0x4444);
    CHECK(g_cpu.ds == 0x2000 && g_cpu.cs == 0x1000 &&
          g_cpu.ss == 0x8000 && g_cpu.sp == 0x1000 &&
          g_cpu.flags == 0x0202);

    /* Outside Help no scroll call is made. */
    reset_dispatch();
    queue_wheel(50, 50, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    queue_wheel(600, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    /* Wheel up at the top row clamps to 0 (already there) -> no call. */
    queue_wheel(320, 180, 1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);

    /* Down at max line 16 clamps and does not call when already at max. */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 15);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 1);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 6)) == 16u);
    reset_dispatch();
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 16);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);

    /* A lower window covering the Help rect intercepts the wheel. */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 0);
    wheel_set_rect(WHEEL_WIN_SEG, 1, 87, 76, 601, 331);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, WHEEL_HELP_ID);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    /* Partly covered: scrolling would paint over window 1, so the exposed
     * part does not scroll either. */
    wheel_set_rect(WHEEL_WIN_SEG, 1, 400, 200, 600, 300);
    queue_wheel(150, 130, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    /* One pixel of the scrollbar or of the text is enough. */
    wheel_set_rect(WHEEL_WIN_SEG, 1, 512, 116, 600, 132);
    queue_wheel(150, 130, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    wheel_set_rect(WHEEL_WIN_SEG, 1, 104, 285, 105, 330);
    queue_wheel(150, 130, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);
    /* Covering only the title, the border or the corner does not matter. */
    static const int clear[3][4] = {
        { 300, 20, 600, 131 }, { 20, 100, 104, 330 }, { 496, 272, 600, 330 }
    };
    for (int i = 0; i < 3; i++) {
        wheel_set_rect(WHEEL_WIN_SEG, 1, clear[i][0], clear[i][1],
                       clear[i][2], clear[i][3]);
        reset_dispatch();
        queue_wheel(150, 130, -1);
        wheel_service_int16();
        CHECK(g_disp_count == 1);
    }
    /* Neither does an overlap that is entirely off the screen. */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x7FAC, 280);
    wheel_set_rect(WHEEL_WIN_SEG, 1, 200, 280, 400, 330);
    reset_dispatch();
    queue_wheel(150, 130, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x7FAC, 350);

    /* Window title fallback: a non-26 window titled "Help" scrolls too,
     * using its own id in the handle, but a non-Help title is ignored. */
    reset_dispatch();
    wheel_set_rect(WHEEL_WIN_SEG, 0, 103, 116, 513, 287);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 0);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x26),
                0x0004);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 0x8000);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 1);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 4)) == 0x0005u);
    CHECK(mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 6)) == 3u);
    reset_dispatch();
    put_bytes(WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TITLE + 0x24),
              "Other\0", 6);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x24), 0);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);

    /* Fewer text lines than visible rows: fn_1EA87 would return FFFF, so
     * the host skips the scrollbar call entirely. */
    put_bytes(WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TITLE + 0x24),
              "Help\0", 5);
    wheel_setup_help_memory(5);
    g_cpu.ds = 0x2000;
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 0);

    /* Multiple queued events drain in order in one poll. */
    reset_dispatch();
    wheel_setup_help_memory(27);
    g_cpu.ds = 0x2000;
    queue_wheel(320, 180, -1);
    queue_wheel(320, 180, -1);
    wheel_service_int16();
    CHECK(g_disp_count == 2);
    CHECK(g_wheelq_head == g_wheelq_tail);
    clear_wheels();
}

/* Turn the fake Help window into window `win` with the same text pane. */
static void wheel_setup_window(uint16_t win, uint16_t scroll_flags)
{
    wheel_setup_help_memory(27);
    wheel_set_rect(WHEEL_WIN_SEG, win, 103, 116, 513, 287);
    put_bytes(WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_TITLE + 0x24), "Other\0", 6);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, 0x20 + 2, 0);        /* frame flags */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 2),
                scroll_flags);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x26),
                (uint16_t)((win << 8) | 4));
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, win);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 0x8000);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0xFFFF);      /* no open menu */
    reset_dispatch();
}

static int wheel_calls(int x, int y, int delta)
{
    reset_dispatch();
    queue_wheel(x, y, delta);
    wheel_service_int16();
    return g_disp_count;
}

static uint16_t wheel_arg(int i)
{
    return mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_disp_sp + 4 + i * 2));
}

static void test_guest_wheel_lists(void)
{
    static const uint16_t lists[] = { 20, 23, 24 };  /* Tutorial, Load, Save */
    clear_wheels();
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    for (int i = 0; i < 3; i++) {
        wheel_setup_window(lists[i], 0x00E3);
        CHECK(wheel_calls(320, 180, -1) == 1);
        CHECK(g_disp_seg == 0x1ECC && g_disp_off == 0x00A8);
        CHECK(wheel_arg(0) == (uint16_t)((lists[i] << 8) | 5));
        CHECK(wheel_arg(1) == 3 && wheel_arg(2) == 1);
        CHECK(wheel_calls(320, 180, 1) == 0);               /* at the top */
        CHECK(wheel_calls(50, 50, -1) == 0);                /* outside */
        CHECK(wheel_calls(320, 180, -20) == 1 && wheel_arg(1) == 16);
    }

    /* Window 11: its scrollbar is not clickable and has no linked pane. */
    wheel_setup_window(11, 0x00E0);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, (uint16_t)(WHEEL_OBJ_SCROLL + 0x26),
                0xFFFF);
    CHECK(wheel_calls(320, 180, -1) == 0);
    /* Neither an unlisted window nor a disabled scrollbar responds. */
    wheel_setup_window(21, 0x00E3);
    CHECK(wheel_calls(320, 180, -1) == 0);
    wheel_setup_window(20, 0x00E0);
    CHECK(wheel_calls(320, 180, -1) == 0);

    /* A window hanging off the left and top edges. */
    wheel_setup_window(20, 0x00E3);
    wheel_set_rect(WHEEL_WIN_SEG, 20, -90, -20, 300, 200);
    CHECK(wheel_calls(5, 5, -1) == 1);

    /* An open menu, or another window that is modal, blocks it. */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0);
    CHECK(wheel_calls(5, 5, -1) == 0);
    wheel_setup_window(20, 0x00E3);
    wheel_set_rect(WHEEL_WIN_SEG, 25, 520, 0, 600, 40);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 25);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 20);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9930, 0x8000);
    CHECK(wheel_calls(320, 180, -1) == 1);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, 0x20 + 2, 0x0102);
    CHECK(wheel_calls(320, 180, -1) == 0);
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, 0x20 + 2, 0);
    /* The question window has no modal flag but still blocks. */
    wheel_set_rect(WHEEL_WIN_SEG, 30, 520, 0, 600, 40);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 30);
    CHECK(wheel_calls(320, 180, -1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 25);
    /* A window overlapping it from the front would be painted over. */
    wheel_set_rect(WHEEL_WIN_SEG, 25, 500, 0, 600, 140);
    CHECK(wheel_calls(320, 180, -1) == 0);

    /* Not while a button is held, nor in a move or resize without one. */
    static const uint16_t movable[] = { 20, 26 };
    for (int i = 0; i < 2; i++) {
        wheel_setup_window(movable[i], 0x00E3);
        CHECK(wheel_calls(320, 180, -1) == 1);
        mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 1);
        CHECK(wheel_calls(320, 180, -1) == 0);
        mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 0);
        mem_write16(&g_cpu, WHEEL_DGROUP, 0x9978, 1);
        CHECK(wheel_calls(320, 180, -1) == 0);
        CHECK(g_wheelq_head == g_wheelq_tail);
    }

    /* Switched off, even Help ignores the wheel and nothing stays queued. */
    wheel_setup_help_memory(27);
    CHECK(wheel_calls(320, 180, -1) == 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 1);   /* Help under a menu */
    CHECK(wheel_calls(320, 180, -1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0xFFFF);
    guest_wheel_set_enabled(0);
    CHECK(!guest_wheel_enabled());
    CHECK(wheel_calls(320, 180, -1) == 0);
    CHECK(g_wheelq_head == g_wheelq_tail);
    guest_wheel_set_enabled(1);
    CHECK(wheel_calls(320, 180, -1) == 1);
    clear_wheels();
}

#define EDIT_OBJ_SEG 0x6400u
static void test_guest_wheel_edit_zoom(void)
{
    clear_wheels();
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    /* Edit (window 0), map area object 0x17 at 64,42..415,317. */
    wheel_set_rect(WHEEL_WIN_SEG, 0, 15, 26, 417, 331);
    mem_write16(&g_cpu, WHEEL_WIN_SEG, 0x800 + 2, EDIT_OBJ_SEG);
    mem_write16(&g_cpu, EDIT_OBJ_SEG, 0, 30);
    for (int i = 0; i < 30; i++) {
        uint16_t at = (uint16_t)(0x80 + i * 0x40);
        mem_write16(&g_cpu, EDIT_OBJ_SEG, (uint16_t)(2 + i * 2), at);
        for (int b = 0; b < 0x40; b += 2)
            mem_write16(&g_cpu, EDIT_OBJ_SEG, (uint16_t)(at + b), 0);
    }
    static const uint16_t rect[4] = { 64, 42, 415, 317 };
    for (int i = 0; i < 4; i++)
        mem_write16(&g_cpu, EDIT_OBJ_SEG,
                    (uint16_t)(0x80 + 0x17 * 0x40 + 4 + i * 2), rect[i]);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 0x8000);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0xFFFF);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA320, 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xA424, 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9978, 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x0D1E, 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x0D21, 0);

    /* Wheel down posts Compress Edit Screen; the flag itself is not touched. */
    CHECK(wheel_calls(200, 150, -1) == 1);
    CHECK(g_disp_seg == 0x1692 && g_disp_off == 0x03A7);
    CHECK(wheel_arg(0) == 0xFD42 && wheel_arg(1) == 0 && wheel_arg(2) == 0 &&
          wheel_arg(3) == 0 && wheel_arg(4) == 0);
    CHECK(mem_read8(&g_cpu, WHEEL_DGROUP, 0x0D21) == 0);
    CHECK(g_cpu.ss == 0x8000 && g_cpu.sp == 0x1000);
    /* Already at that scale, or not over the map area. */
    CHECK(wheel_calls(200, 150, 1) == 0);
    CHECK(wheel_calls(40, 150, -1) == 0);
    /* While the command waits, in the queue (here wrapping around) or as the
     * current event, another notch down adds nothing and one up takes it back.
     * With any other event waiting, nothing is posted. */
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA31E, 4);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA324, 3);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA32C, 0xE000);
    for (int i = 0; i < 4; i++)
        mem_write16(&g_cpu, WHEEL_DGROUP, (uint16_t)(0xE00C + i * 16), 0x0117);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xE03C, 0xFD42);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA320, 1);
    CHECK(wheel_calls(200, 150, -1) == 0);
    CHECK(wheel_calls(200, 150, 1) == 1 && wheel_arg(0) == 0xFD42);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA320, 2);
    CHECK(wheel_calls(200, 150, -1) == 0 && wheel_calls(200, 150, 1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xE00C, 0xFD42);
    CHECK(wheel_calls(200, 150, -1) == 1 && wheel_calls(200, 150, 1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA320, 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xA424, 1);
    mem_write16(&g_cpu, WHEEL_WIN_SEG, 0x0C53, 0xFD42);
    CHECK(wheel_calls(200, 150, -1) == 0 && wheel_calls(200, 150, 1) == 1);
    mem_write16(&g_cpu, WHEEL_WIN_SEG, 0x0C53, 0x0117);
    CHECK(wheel_calls(200, 150, -1) == 0 && wheel_calls(200, 150, 1) == 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xA424, 0);
    /* Not during a click or drag, and not under an open menu. */
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 1);
    CHECK(wheel_calls(200, 150, -1) == 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0xCF60, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 4);
    CHECK(wheel_calls(200, 150, -1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xA3DA, 0xFFFF);
    /* Once compressed, only wheel up acts. */
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x0D21, 1);
    CHECK(wheel_calls(200, 150, -1) == 0);
    CHECK(wheel_calls(200, 150, 1) == 1 && wheel_arg(0) == 0xFD42);

    /* Behind another window it needs Update Background to redraw. */
    mem_write16(&g_cpu, WHEEL_OBJ_SEG, 0x20 + 2, 0);
    wheel_set_rect(WHEEL_WIN_SEG, 1, 400, 76, 601, 331);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9930, 0x8000);
    CHECK(wheel_calls(200, 150, 1) == 0);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x0D1E, 1);
    CHECK(wheel_calls(200, 150, 1) == 1);
    CHECK(wheel_calls(410, 150, 1) == 0);           /* covered by the Map */
    /* A command would end the text entry of the question window. */
    wheel_set_rect(WHEEL_WIN_SEG, 30, 420, 76, 601, 331);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 30);
    CHECK(wheel_calls(200, 150, 1) == 0);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 1);
    CHECK(wheel_calls(200, 150, 1) == 1);
    guest_wheel_set_enabled(0);
    CHECK(wheel_calls(200, 150, 1) == 0);
    guest_wheel_set_enabled(1);
    clear_wheels();
}

/* ---- timer / tick tests ------------------------------------------------ */
static unsigned long expected_ticks(unsigned long elapsed_ms, int scale)
{
    return (unsigned long)(((unsigned long long)elapsed_ms * 1193ULL *
                            (unsigned)scale) / 65536ULL);
}

static void test_timer_ticks_and_int1a(void)
{
    static const struct {
        const char *env;
        int scale;
        unsigned long expected_1000ms;
    } scales[] = {
        { "0", 1, 18 },
        { "-5", 1, 18 },
        { "abc", 1, 18 },
        { "1", 1, 18 },
        { "4", 4, 72 },
        { "32", 32, 582 },
        { "999", 32, 582 },
    };

    for (size_t i = 0; i < sizeof scales / sizeof scales[0]; i++) {
        runtime_test_reset_timing();
        set_env("SIMEARTH_TIME_SCALE", scales[i].env);
        runtime_test_set_ms(500000UL);
        CHECK(vga_ticks() == 0); /* establishes t0 */
        runtime_test_set_ms(501000UL);
        unsigned long t = vga_ticks();
        CHECK(t == expected_ticks(1000, scales[i].scale));
        CHECK(t == scales[i].expected_1000ms);
    }
    set_env("SIMEARTH_TIME_SCALE", NULL);

    /* Boundary around one 18.2 Hz tick (54 ms -> 0, 55 ms -> 1 at scale 1). */
    runtime_test_reset_timing();
    set_env("SIMEARTH_TIME_SCALE", "1");
    runtime_test_set_ms(500000UL);
    CHECK(vga_ticks() == 0);
    runtime_test_set_ms(500054UL);
    CHECK(vga_ticks() == expected_ticks(54, 1));
    CHECK(vga_ticks() == 0);
    runtime_test_set_ms(500055UL);
    CHECK(vga_ticks() == expected_ticks(55, 1));
    CHECK(vga_ticks() == 1);
    runtime_test_set_ms(500000UL);
    CHECK(vga_ticks() == 0);

    /* INT 1Ah returns 18.2 Hz ticks split CX:DX, AL=0; exercise high word. */
    runtime_test_reset_timing();
    set_env("SIMEARTH_TIME_SCALE", "1");
    runtime_test_set_ms(500000UL);
    clear_cpu_regs();
    g_cpu.ax = 0x1A00;
    call_int(0x1A);
    CHECK(g_cpu.al == 0 && g_cpu.cx == 0 && g_cpu.dx == 0);
    runtime_test_set_ms(4500000UL); /* +4,000,000 ms */
    {
        unsigned long t = expected_ticks(4000000UL, 1);
        CHECK((t >> 16) != 0);
        g_cpu.ax = 0x1A00;
        call_int(0x1A);
        CHECK(g_cpu.al == 0);
        CHECK(g_cpu.cx == (uint16_t)(t >> 16));
        CHECK(g_cpu.dx == (uint16_t)(t & 0xFFFF));
    }
    set_env("SIMEARTH_TIME_SCALE", NULL);
}

static void test_timer_irq_catchup(void)
{
    /* Guest INT 08h vector 2000:0300; scale 4 caps catch-up at 4*4=16 ticks. */
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    set_env("SIMEARTH_TIME_SCALE", "4");
    runtime_test_set_ms(500000UL);
    CHECK(vga_ticks() == 0); /* establishes g_vga_t0 */
    ivt_write_direct(0x08, 0x2000, 0x0300);
    reset_dispatch();
    g_disp_timer_mode = 1;
    g_mem[0x18000] = 0;
    clear_cpu_regs();
    g_cpu.ax = 0x1357; g_cpu.bx = 0x2468; g_cpu.cs = 0x1000;
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    runtime_test_set_ms(501000UL); /* +1000 ms -> 72 ticks */
    CHECK(expected_ticks(1000, 4) == 72);
    recomp_enter("fn_t0"); /* first poll only initializes g_timer_irq_last */
    CHECK(g_disp_count == 0 && g_timer_disp_count == 0 && g_mem[0x18000] == 0);

    runtime_test_set_ms(502000UL); /* +1000 ms -> 73 more ticks, capped to 16 */
    CHECK(expected_ticks(2000, 4) == 145);
    recomp_enter("fn_t1");
    CHECK(g_disp_count == 16 && g_timer_disp_count == 16);
    CHECK(g_disp_seg == 0x2000 && g_disp_off == 0x0300);
    CHECK(g_disp_if_violations == 0);
    CHECK(g_disp_flags == 0x0002);
    CHECK(g_disp_frame_ip == 0xFFFF);
    CHECK(g_disp_frame_cs == 0x1000);
    CHECK(g_disp_frame_flags == 0x0202);
    CHECK(g_mem[0x18000] == 16);
    CHECK(g_cpu.ax == 0x1357 && g_cpu.bx == 0x2468 && g_cpu.cs == 0x1000 &&
          g_cpu.ss == 0x8000 && g_cpu.sp == 0x1000 && g_cpu.flags == 0x0202);

    recomp_enter("fn_t2"); /* same wall time -> no catch-up remainder */
    CHECK(g_disp_count == 16 && g_timer_disp_count == 16);

    runtime_test_set_ms(502055UL); /* +55 ms -> 4 more ticks at scale 4 */
    recomp_enter("fn_t3");
    CHECK(g_disp_count == 20 && g_timer_disp_count == 20);
    CHECK(g_mem[0x18000] == 20);

    /* scale 1 caps at 4*1=4 ticks per poll. */
    runtime_test_reset_timing();
    set_env("SIMEARTH_TIME_SCALE", "1");
    runtime_test_set_ms(600000UL);
    CHECK(vga_ticks() == 0);
    reset_dispatch();
    g_disp_timer_mode = 1;
    g_mem[0x18000] = 0;
    clear_cpu_regs();
    g_cpu.cs = 0x1000; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    runtime_test_set_ms(601000UL); /* +1000 ms -> 18 ticks */
    CHECK(expected_ticks(1000, 1) == 18);
    recomp_enter("fn_s0"); /* initializes g_timer_irq_last at 18 */
    CHECK(g_disp_count == 0);
    runtime_test_set_ms(602000UL); /* +1000 ms -> 18 more ticks, capped to 4 */
    recomp_enter("fn_s1");
    CHECK(g_disp_count == 4 && g_timer_disp_count == 4 && g_mem[0x18000] == 4);

    /* Built-in vector 08 (F000:E008) is accepted as a no-op and does not call
       recomp_dispatch. */
    set_env("SIMEARTH_TIME_SCALE", "1");
    runtime_test_reset_timing();
    runtime_test_set_ms(700000UL);
    CHECK(vga_ticks() == 0);
    ivt_write_direct(0x08, 0xF000, 0xE008);
    reset_dispatch();
    runtime_test_set_ms(702000UL);
    recomp_enter("fn_b0"); /* initializes last at 36, built-in no-op */
    runtime_test_set_ms(706000UL); /* >4 ticks -> built-in no-op dispatch */
    recomp_enter("fn_b1");
    CHECK(g_disp_count == 0);
    set_env("SIMEARTH_TIME_SCALE", NULL);
    runtime_test_reset_timing();
}

/* ---- PIT / port tests -------------------------------------------------- */
static void test_pit_and_ports(void)
{
    uint8_t lo, hi;
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    CHECK(port_in8(&g_cpu, 0x61) == 0x20);
    g_spk_calls = 0; g_spk_on = -1; g_spk_freq = 0;

    port_out8(&g_cpu, 0x43, 0xB6); /* PIT ch2, lobyte/hibyte, mode 3 */
    port_out8(&g_cpu, 0x42, 0x00);
    port_out8(&g_cpu, 0x42, 0x10); /* divisor 4096 */
    CHECK(g_spk_calls == 1 && g_spk_on == 0 && g_spk_freq == 291);
    port_out8(&g_cpu, 0x61, 0x23); /* gate + speaker enable */
    CHECK(port_in8(&g_cpu, 0x61) == 0x23);
    CHECK(g_spk_calls == 2 && g_spk_on == 1 && g_spk_freq == 291);
    port_out8(&g_cpu, 0x42, 0x00);
    port_out8(&g_cpu, 0x42, 0x08); /* divisor 2048 -> 582 Hz */
    CHECK(g_spk_calls == 3 && g_spk_on == 1 && g_spk_freq == 582);
    port_out8(&g_cpu, 0x42, 0x00);
    port_out8(&g_cpu, 0x42, 0x00); /* divisor 0 -> 65536 -> 18 Hz */
    CHECK(g_spk_calls == 4 && g_spk_on == 1 && g_spk_freq == 18);
    port_out8(&g_cpu, 0x61, 0x02); /* gate on but speaker path off */
    CHECK(g_spk_on == 0 && g_spk_freq == 18);
    port_out8(&g_cpu, 0x61, 0x01); /* speaker path on but gate off */
    CHECK(g_spk_on == 0);
    port_out8(&g_cpu, 0x61, 0x03);
    CHECK(g_spk_on == 1 && g_spk_freq == 18);
    port_out8(&g_cpu, 0x61, 0x20);
    CHECK(g_spk_on == 0);

    /* Deterministic PIT channel 0 readback under the test clock. */
    {
        unsigned long long t = (unsigned long long)1000000UL * 1193182ULL / 1000ULL;
        uint16_t expected = (uint16_t)(0xFFFFu - (uint16_t)(t & 0xFFFFu));
        port_out8(&g_cpu, 0x43, 0x30); /* latch channel 0 */
        lo = port_in8(&g_cpu, 0x40);
        hi = port_in8(&g_cpu, 0x40);
        CHECK(lo == (uint8_t)(expected & 0xFF));
        CHECK(hi == (uint8_t)(expected >> 8));
    }
    CHECK(port_in8(&g_cpu, 0x64) == 0x14);
    CHECK(port_in8(&g_cpu, 0x20) == 0 && port_in8(&g_cpu, 0x21) == 0);
    CHECK(port_in8(&g_cpu, 0xA0) == 0 && port_in8(&g_cpu, 0xA1) == 0);
    CHECK(port_in8(&g_cpu, 0x388) == 0 && port_in8(&g_cpu, 0x220) == 0);
    CHECK(port_in8(&g_cpu, 0xC0) == 0);
    port_out8(&g_cpu, 0x20, 0x20);
    port_out8(&g_cpu, 0x21, 0xFF);
    port_out8(&g_cpu, 0x64, 0xAA);
    port_out8(&g_cpu, 0x388, 0x01);
    port_out8(&g_cpu, 0x220, 0x02);
    port_out8(&g_cpu, 0xC0, 0x03);
    port_out8(&g_cpu, 0x42, 0x34); /* complete a half-written divisor safely */
    port_out8(&g_cpu, 0x42, 0x12);
    port_out8(&g_cpu, 0x999, 0x55); /* unhandled port is harmless */
    (void)port_in8(&g_cpu, 0x999);
}

/* ---- INT 10h / video integration tests --------------------------------- */
static void int10_set_mode(uint8_t mode)
{
    clear_cpu_regs();
    g_cpu.ax = (uint16_t)mode; /* AH=00, AL=mode */
    call_int(0x10);
}

/* ---- Live window dragging ---------------------------------------------- */
#define DRAG_SW 640
#define DRAG_SH 350
static uint8_t g_drag_px[DRAG_SW * DRAG_SH];

/* Push a guest far-call frame (args in C order) and enter `fn`. */
static int drag_enter(const char *fn, int nargs, const uint16_t *args)
{
    g_cpu.ss = 0x8000;
    g_cpu.sp = (uint16_t)(0x1000 - 4 - nargs * 2);
    mem_write16(&g_cpu, g_cpu.ss, g_cpu.sp, 0x1234);
    mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2), 0x1000);
    for (int i = 0; i < nargs; i++)
        mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 4 + i * 2), args[i]);
    return recomp_enter(fn);
}

static uint8_t drag_pattern(int wx, int wy)
{
    return (uint8_t)(8 + ((wx * 3 + wy * 5) & 7));
}

/* Pixels that differ from "window at x,y; colour 3 where it used to be;
 * colour 1 elsewhere". */
static int drag_bad_pixels(int x, int y)
{
    int bad = 0;
    video_read_indices(&g_cpu, g_drag_px);
    for (int py = 0; py < DRAG_SH; py++)
        for (int px = 0; px < DRAG_SW; px++) {
            int in_new = px >= x && px < x + 64 && py >= y && py < y + 40;
            int in_old = px >= 200 && px < 264 && py >= 100 && py < 140;
            uint8_t want = in_new ? drag_pattern(px - x, py - y) : in_old ? 3 : 1;
            bad += g_drag_px[py * DRAG_SW + px] != want;
        }
    return bad;
}

static void drag_setup(uint16_t *loop_args, int resize)
{
    static const uint16_t rect[4] = { 200, 100, 264, 140 };
    video_set_mode(0x10);
    for (int y = 0; y < DRAG_SH; y++)
        for (int x = 0; x < DRAG_SW; x++)
            video_write_index(&g_cpu, x, y,
                x >= 200 && x < 264 && y >= 100 && y < 140
                    ? drag_pattern(x - 200, y - 100) : 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xC88A, WHEEL_WIN_SEG);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0xC8A0, WHEEL_DGROUP);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x7FD4, 14);
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x8571, 1);     /* cursor visible */
    wheel_set_rect(WHEEL_WIN_SEG, 9, 200, 100, 264, 140);
    wheel_set_rect(WHEEL_WIN_SEG, 1, 87, 76, 601, 331);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992C, 9);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x992E, 1);
    mem_write16(&g_cpu, WHEEL_DGROUP, 0x9930, 0x8000);
    for (int i = 0; i < 4; i++)
        mem_write16(&g_cpu, 0x7000, (uint16_t)(0x40 + i * 2), rect[i]);
    loop_args[0] = 0x40; loop_args[1] = 0x7000;      /* rect far* */
    loop_args[2] = 0x60; loop_args[3] = 0x7000;      /* delta far* */
    loop_args[4] = (uint16_t)resize;
    loop_args[5] = loop_args[6] = loop_args[7] = 0;
}

static void test_window_drag(void)
{
    uint16_t loop[8], pos[4] = { 240, 120, 304, 160 };
    CHECK(init_image("selftest.rom") == 0);
    CHECK(video_init() == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    g_cpu.es = 0;
    g_cpu.ax = 0x000C;
    call_int(0x33);
    g_disp_drag_paint = 1;
    g_disp_drag_cursor_calls = 0;

    /* The guest loop still runs; the window is unchanged on screen. */
    drag_setup(loop, 0);
    CHECK(drag_enter("fn_1D564", 8, loop) == 0);
    CHECK(g_cpu.sp == 0x1000 - 4 - 16 && g_cpu.ss == 0x8000);
    CHECK(drag_bad_pixels(200, 100) == 0);
    CHECK(g_disp_drag_cursor_calls > 0);
    CHECK(!runtime_present_held());
    CHECK(mem_read16(&g_cpu, WHEEL_DGROUP, 0x992C) == 9);
    CHECK(mem_read16(&g_cpu, WHEEL_DGROUP, 0x992E) == 1);
    CHECK(mem_read16(&g_cpu, WHEEL_DGROUP, 0x9930) == 0x8000);

    /* Outline draws are replaced: whole window moves, backdrop is restored. */
    CHECK(drag_enter("fn_1C858", 4, pos) == 1);
    CHECK(g_cpu.sp == 0x1000 - 8);                   /* far return popped */
    CHECK(drag_bad_pixels(240, 120) == 0);
    pos[0] = 600; pos[1] = 330;                      /* past the corner */
    CHECK(drag_enter("fn_1C858", 4, pos) == 1);
    CHECK(drag_bad_pixels(600, 330) == 0);
    pos[0] = (uint16_t)-24; pos[1] = 90;             /* past the left edge */
    CHECK(drag_enter("fn_1C858", 4, pos) == 1);
    CHECK(drag_bad_pixels(-24, 90) == 0);

    /* Button up: presentation is held until the guest commits the move. */
    CHECK(drag_enter("fn_0D80E", 0, NULL) == 0);
    CHECK(runtime_present_held());
    CHECK(drag_enter("fn_1D950", 0, NULL) == 0);
    CHECK(!runtime_present_held());
    CHECK(drag_enter("fn_1C858", 4, pos) == 0);      /* drag is over */

    /* Dropping where it started has no commit, so nothing is held. */
    drag_setup(loop, 0);
    CHECK(drag_enter("fn_1D564", 8, loop) == 0);
    CHECK(drag_enter("fn_0D80E", 0, NULL) == 0);
    CHECK(!runtime_present_held());

    /* A commit that never arrives cannot freeze the display. */
    drag_setup(loop, 0);
    CHECK(drag_enter("fn_1D564", 8, loop) == 0);
    pos[0] = 240; pos[1] = 120;
    CHECK(drag_enter("fn_1C858", 4, pos) == 1);
    CHECK(drag_enter("fn_0D80E", 0, NULL) == 0);
    CHECK(runtime_present_held());
    runtime_test_set_ms(1000501UL);
    CHECK(!runtime_present_held());
    CHECK(drag_enter("fn_1D950", 0, NULL) == 0);

    /* Resizing keeps the guest's outline. */
    drag_setup(loop, 1);
    CHECK(drag_enter("fn_1D564", 8, loop) == 0);
    CHECK(drag_enter("fn_1C858", 4, pos) == 0);

    g_disp_drag_paint = 0;
    mem_write8(&g_cpu, WHEEL_DGROUP, 0x8571, 0);
    reset_dispatch();
}

static void test_int10_video_and_ports(void)
{
    uint8_t v = 0;

    CHECK(init_image("selftest.rom") == 0);
    CHECK(video_init() == 0);
    int10_set_mode(0x10);
    CHECK(video_get_mode() == 0x10);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 640 && h == 350);
    }
    CHECK(lowmem_read8(&g_cpu, 0x449, &v) == 1 && v == 0x10);
    CHECK(lowmem_read8(&g_cpu, 0x44A, &v) == 1 && v == 80);
    CHECK(lowmem_read8(&g_cpu, 0x44B, &v) == 1 && v == 0);

    /* Virtual UI canvas override writes DGROUP width/height/stride and the
       line-offset table at VGA mode set; over-limit requests fall back to
       native geometry. */
    runtime_set_virtual_resolution(960, 525);
    int10_set_mode(0x10);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 960 && h == 525);
        runtime_get_virtual_resolution(&w, &h);
        CHECK(w == 960 && h == 525);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x7FAA) == 960);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x7FAC) == 525);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x7FAE) == 120);
        uint16_t tabseg = mem_read16(&g_cpu, 0x5169, 0x7FA6);
        CHECK(mem_read16(&g_cpu, tabseg, (uint16_t)(0x7FF4 + 2 * 0)) == 0);
        CHECK(mem_read16(&g_cpu, tabseg, (uint16_t)(0x7FF4 + 2 * 479)) ==
              479 * 120);
        CHECK(g_recomp_track_fn == 1);
        /* The guest's table ends at row 480 and fill patterns follow it, so
           taller canvases compute the remaining rows instead. */
        for (int i = 0; i < 64; i++)
            mem_write16(&g_cpu, tabseg, (uint16_t)(0x7FF4 + 2 * (480 + i)),
                        0xA55A);
        runtime_set_virtual_resolution(960, 528);
        runtime_apply_virtual_resolution(&g_cpu);
        int intact = 1;
        for (int i = 0; i < 64; i++)
            if (mem_read16(&g_cpu, tabseg,
                           (uint16_t)(0x7FF4 + 2 * (480 + i))) != 0xA55A)
                intact = 0;
        CHECK(intact);
        g_cpu.ss = 0x5169;
        CHECK(recomp_row_start(&g_cpu, tabseg, 2 * 479) == 479 * 120);
        CHECK(recomp_row_start(&g_cpu, tabseg, 2 * 480) == 480 * 120);
        CHECK(recomp_row_start(&g_cpu, tabseg, 2 * 527) == 527 * 120);
        /* 80-byte-row constants scale to the live stride. */
        CHECK(recomp_row_bytes(0x50) == 120);
        CHECK(recomp_row_bytes(0x190) == 5 * 120);
        CHECK(recomp_row_bytes(80 * 200 + 7) == 200 * 120 + 7);
        /* The guest's screen clip follows the live canvas. */
        CHECK(mem_read16(&g_cpu, 0x5169, 0x9C6E) == 959);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x9C70) == 527);
    }
    /* A live resize moves the INT 33h limits the guest programmed once. */
    {
        mouse_call(0x0000, 0, 0, 0);
        mouse_call(0x0007, 0, 0, 636);
        mouse_call(0x0008, 0, 0, 346);
        runtime_set_virtual_resolution(800, 450);
        runtime_apply_virtual_resolution(&g_cpu);
        g_host_mx = 799; g_host_my = 449; g_host_mb = 0;
        mouse_call(0x0003, 0, 0, 0);
        CHECK(g_cpu.cx == 796 && g_cpu.dx == 446);
        g_host_mx = 0; g_host_my = 0;
        mouse_call(0x0000, 0, 0, 0);
    }
    /* The desktop repaint waits for the guest's idle event loop, runs once,
       and recreates the globe's cached point list if there is one. */
    {
        clear_cpu_regs();
        g_cpu.ds = g_cpu.ss = 0x5169; g_cpu.sp = 0xE000; g_cpu.ax = 0x1234;
        mem_write16(&g_cpu, 0x5169, 0x1E92, 5);
        mem_write16(&g_cpu, 0x5169, 0x1F08, 1);
        reset_dispatch();
        mem_write16(&g_cpu, 0x5169, 0x10D4, 1);
        recomp_enter("fn_04CA4");
        CHECK(g_disp_count == 0);
        mem_write16(&g_cpu, 0x5169, 0x10D4, 0);
        recomp_enter("fn_00000");
        CHECK(g_disp_count == 0);
        recomp_enter("fn_04CA4");
        CHECK(g_disp_count == 6);
        CHECK(g_disp_seg == 0x1692 && g_disp_off == 0x01E8);
        CHECK(g_cpu.sp == 0xE000 && g_cpu.ax == 0x1234);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x1E92) == 0);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x1F08) == 0);
        recomp_enter("fn_04CA4");
        CHECK(g_disp_count == 6);
        /* Re-applying the same size is not a resize. */
        runtime_apply_virtual_resolution(&g_cpu);
        recomp_enter("fn_04CA4");
        CHECK(g_disp_count == 6);
    }
    /* The guest's catch-all click region covers the live canvas; the other
       regions keep their rectangles. */
    {
        mem_write16(&g_cpu, 0x5169, 0x9686, 0x03C4);
        mem_write16(&g_cpu, 0x5169, 0x9688, 0x321C);
        mem_write16(&g_cpu, 0x321C, 0x03C4, 2);
        for (int i = 0; i < 2; i++) {
            uint16_t e = (uint16_t)(0x03C6 + 18 * i);
            mem_write16(&g_cpu, 0x321C, (uint16_t)(e + 4), 639);
            mem_write16(&g_cpu, 0x321C, (uint16_t)(e + 6), 349);
            mem_write16(&g_cpu, 0x321C, (uint16_t)(e + 12), i ? 0xFF00 : 0x0103);
        }
        runtime_set_virtual_resolution(960, 528);
        runtime_apply_virtual_resolution(&g_cpu);
        CHECK(mem_read16(&g_cpu, 0x321C, 0x03C6 + 4) == 639);
        CHECK(mem_read16(&g_cpu, 0x321C, 0x03C6 + 6) == 349);
        CHECK(mem_read16(&g_cpu, 0x321C, 0x03D8 + 4) == 959);
        CHECK(mem_read16(&g_cpu, 0x321C, 0x03D8 + 6) == 527);
        mem_write16(&g_cpu, 0x321C, 0x03C4, 0);
    }
    /* Dialogs open centered on a larger canvas, get their template position
       back on close, and hold off resizes meanwhile.  Window 0 is movable. */
    {
        const uint16_t T = 0x3000, frame = 0x0010;
        int w = 0, h = 0;
        mem_write16(&g_cpu, 0x5169, 0xA400, 1);
        mem_write16(&g_cpu, 0x4B2D, 0x6182, 2);
        for (int i = 0; i < 2; i++) {
            uint16_t win = (uint16_t)(0x0800 + 0x1D * i);
            uint16_t off = (uint16_t)(0x0100 * i), e = (uint16_t)(off + frame);
            mem_write16(&g_cpu, 0x4B2D, win, off);
            mem_write16(&g_cpu, 0x4B2D, (uint16_t)(win + 2), T);
            mem_write8(&g_cpu, 0x4B2D, (uint16_t)(win + 4), 0);
            mem_write16(&g_cpu, T, (uint16_t)(off + 2), frame);
            mem_write16(&g_cpu, T, (uint16_t)(e + 2), i ? 0x0102 : 0x0092);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x14), 105);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x16), 59);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x18), 463);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x1A), 274);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x1C), 0x6464);
            mem_write16(&g_cpu, T, (uint16_t)(e + 0x1E), 0x0100);
        }
        clear_cpu_regs();
        g_cpu.ds = g_cpu.ss = 0x5169; g_cpu.sp = 0xE000;
        mem_write16(&g_cpu, 0x5169, 0xE004, 0x0000);
        recomp_enter("fn_1B82E");
        CHECK(mem_read16(&g_cpu, T, 0x0024) == 105);
        mem_write16(&g_cpu, 0x5169, 0xE004, 0x0102);
        reset_dispatch();
        recomp_enter("fn_1C09B");                    /* lookup before opening */
        CHECK(g_disp_count == 1 && g_disp_seg == 0x1B26 && g_disp_off == 0xD1);
        CHECK(g_cpu.sp == 0xE000);
        CHECK(mem_read16(&g_cpu, T, 0x0124) == 105);
        mem_write16(&g_cpu, 0x5169, 0xE004, 0x0100);
        recomp_enter("fn_1B82E");
        CHECK(mem_read16(&g_cpu, T, 0x0124) == 249);
        CHECK(mem_read16(&g_cpu, T, 0x0126) == 127);
        mem_write8(&g_cpu, 0x4B2D, 0x0821, 1);       /* window 1 is open */
        runtime_set_virtual_resolution(800, 450);
        runtime_apply_virtual_resolution(&g_cpu);
        video_get_size(&w, &h);
        CHECK(w == 960 && h == 528);
        recomp_enter("fn_1B9B4");
        CHECK(mem_read16(&g_cpu, T, 0x0124) == 105);
        CHECK(mem_read16(&g_cpu, T, 0x0126) == 59);
        mem_write8(&g_cpu, 0x4B2D, 0x0821, 0);
        recomp_enter("fn_04CA4");                    /* idle: resize now */
        video_get_size(&w, &h);
        CHECK(w == 800 && h == 450);
        /* A dialog the player dragged stays where it was left. */
        recomp_enter("fn_1B82E");
        mem_write16(&g_cpu, T, 0x0124, 40);
        recomp_enter("fn_1B9B4");
        CHECK(mem_read16(&g_cpu, T, 0x0124) == 40);
        mem_write16(&g_cpu, 0x5169, 0xA400, 0);
    }
    runtime_set_virtual_resolution(641, 350);
    int10_set_mode(0x10);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 640 && h == 350);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x7FAA) == 640);
        CHECK(mem_read16(&g_cpu, 0x5169, 0x7FAE) == 80);
        CHECK(recomp_row_bytes(0x50) == 80 && recomp_row_bytes(0x190) == 400);
        CHECK(g_recomp_track_fn == 0);
    }
    runtime_set_virtual_resolution(0, 0);
    int10_set_mode(0x10);

    /* INT 10h AH=0Fh mode query, AH=12h EGA info, AH=1Ah display combo. */
    clear_cpu_regs();
    g_cpu.ax = 0x0F00;
    call_int(0x10);
    CHECK(g_cpu.al == 0x10 && g_cpu.ah == 80 && g_cpu.bh == 0);
    clear_cpu_regs();
    g_cpu.ax = 0x1200; g_cpu.bx = 0x0010; g_cpu.cx = 0x1234;
    call_int(0x10);
    CHECK(g_cpu.bh == 0 && g_cpu.bl == 3 && g_cpu.cx == 0);
    clear_cpu_regs();
    g_cpu.ax = 0x1A00;
    call_int(0x10);
    CHECK(g_cpu.al == 0x1A && g_cpu.bl == 0x08 && g_cpu.bh == 0);

    /* Font info AH=11h AL=30h in mode 10h. */
    {
        struct { uint8_t bh; uint16_t es; uint16_t bp; uint16_t cx; uint8_t dl; } f[] = {
            { 3, 0xC200, 0x0000, 8, 42 },
            { 2, 0xC100, 0x0000, 14, 24 },
            { 6, 0xC000, 0x0000, 16, 20 },
            { 4, 0xC200, 0x0400, 8, 42 },
            { 1, 0xC100, 0x0000, 14, 24 },
        };
        for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) {
            clear_cpu_regs();
            g_cpu.ax = 0x1130;
            g_cpu.bh = f[i].bh;
            call_int(0x10);
            CHECK(g_cpu.es == f[i].es && g_cpu.bp == f[i].bp &&
                  g_cpu.cx == f[i].cx && g_cpu.dl == f[i].dl);
        }
    }

    /* Other modes: BDA columns, sizes, and font row counts. */
    int10_set_mode(0x12);
    CHECK(video_get_mode() == 0x12);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 640 && h == 480);
    }
    CHECK(lowmem_read8(&g_cpu, 0x449, &v) == 1 && v == 0x12);
    clear_cpu_regs();
    g_cpu.ax = 0x1130; g_cpu.bh = 2;
    call_int(0x10);
    CHECK(g_cpu.es == 0xC100 && g_cpu.cx == 14 && g_cpu.dl == 33);
    clear_cpu_regs();
    g_cpu.ax = 0x0F00;
    call_int(0x10);
    CHECK(g_cpu.al == 0x12 && g_cpu.ah == 80);

    int10_set_mode(0x0D);
    CHECK(video_get_mode() == 0x0D);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 320 && h == 200);
    }
    CHECK(lowmem_read8(&g_cpu, 0x449, &v) == 1 && v == 0x0D);
    CHECK(lowmem_read8(&g_cpu, 0x44A, &v) == 1 && v == 40);
    clear_cpu_regs();
    g_cpu.ax = 0x1130; g_cpu.bh = 3;
    call_int(0x10);
    CHECK(g_cpu.es == 0xC200 && g_cpu.cx == 8 && g_cpu.dl == 24);
    clear_cpu_regs();
    g_cpu.ax = 0x0F00;
    call_int(0x10);
    CHECK(g_cpu.al == 0x0D && g_cpu.ah == 40);

    int10_set_mode(0x03);
    CHECK(video_get_mode() == 0x03);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 720 && h == 400);
    }
    CHECK(lowmem_read8(&g_cpu, 0x449, &v) == 1 && v == 0x03);
    clear_cpu_regs();
    g_cpu.ax = 0x1130; g_cpu.bh = 1;
    call_int(0x10);
    CHECK(g_cpu.es == 0xC000 && g_cpu.cx == 16 && g_cpu.dl == 24);
    /* no-op primitives / palette / write-string calls just log safely */
    clear_cpu_regs();
    g_cpu.ax = 0x0607; call_int(0x10);
    g_cpu.ax = 0x1000; call_int(0x10);
    g_cpu.ax = 0x1300; call_int(0x10);
    g_cpu.ax = 0x1B00; call_int(0x10);
    g_cpu.ax = 0x0C00; call_int(0x10);

    /* Runtime port routing -> planar video engine via map mask/GC/mem hook. */
    int10_set_mode(0x10);
    port_out8(&g_cpu, 0x3C4, 0x02); port_out8(&g_cpu, 0x3C5, 0x0F);
    port_out8(&g_cpu, 0x3CE, 0x05); port_out8(&g_cpu, 0x3CF, 0x00);
    port_out8(&g_cpu, 0x3CE, 0x04); port_out8(&g_cpu, 0x3CF, 0x00);
    mem_write8(&g_cpu, 0xA000, 0x0000, 0xFF); /* offset 0, all planes */
    CHECK(mem_read8(&g_cpu, 0xA000, 0x0000) == 0xFF);
    port_out8(&g_cpu, 0x3CE, 0x08); port_out8(&g_cpu, 0x3CF, 0xAA);
    CHECK(port_in8(&g_cpu, 0x3CF) == 0xAA);
    port_out8(&g_cpu, 0x3CE, 0x08); port_out8(&g_cpu, 0x3CF, 0xFF);
    port_out8(&g_cpu, 0x3C4, 0x02); port_out8(&g_cpu, 0x3C5, 0x01);
    mem_write8(&g_cpu, 0xA000, 0x0001, 0x80); /* plane 0, x=8 */
    {
        static uint8_t rgb[640 * 350 * 3];
        video_render_rgb(&g_cpu, rgb);
        CHECK(rgb[0] == 255 && rgb[1] == 255 && rgb[2] == 255);
        CHECK(rgb[(7 * 3) + 0] == 255);
        CHECK(rgb[(8 * 3) + 0] == 0 && rgb[(8 * 3) + 2] == 170);
        CHECK(rgb[(9 * 3) + 0] == 0 && rgb[(9 * 3) + 2] == 0);
        /* BMP snapshot path writes a valid bottom-up 24-bit 640x350 file. */
        video_snapshot(&g_cpu, "selftest_snapshot.bmp");
        CHECK(host_file_size("selftest_snapshot.bmp") ==
              54 + 640 * 350 * 3);
        uint8_t hdr[54];
        size_t hn = 0;
        CHECK(host_read_file("selftest_snapshot.bmp", hdr, sizeof hdr, &hn) &&
              hn == 54);
        CHECK(hdr[0] == 'B' && hdr[1] == 'M');
        CHECK(rd32le(&hdr[2]) == (uint32_t)(54 + 640 * 350 * 3));
        CHECK(rd32le(&hdr[10]) == 54 && rd32le(&hdr[14]) == 40);
        CHECK((int32_t)rd32le(&hdr[18]) == 640);
        CHECK((int32_t)rd32le(&hdr[22]) == 350);
        CHECK(rd16le(&hdr[26]) == 1 && rd16le(&hdr[28]) == 24);
        {
            FILE *f = fopen("selftest_snapshot.bmp", "rb");
            uint8_t px[27];
            CHECK(f != NULL);
            if (f) {
                long off = 54L + (350L - 1) * 640L * 3L;
                CHECK(fseek(f, off, SEEK_SET) == 0);
                CHECK(fread(px, 1, sizeof px, f) == sizeof px);
                /* top row y=0: x0..7 white, x8 blue */
                CHECK(px[0] == 255 && px[1] == 255 && px[2] == 255);
                CHECK(px[7 * 3 + 0] == 255 && px[7 * 3 + 1] == 255);
                CHECK(px[8 * 3 + 0] == 170 && px[8 * 3 + 1] == 0 &&
                      px[8 * 3 + 2] == 0);
                fclose(f);
            }
            remove("selftest_snapshot.bmp");
        }
    }
    {
        uint8_t a = port_in8(&g_cpu, 0x3DA);
        uint8_t b = port_in8(&g_cpu, 0x3DA);
        CHECK(a != b);
        CHECK(port_in8(&g_cpu, 0x3C5) == 0x0F);
    }

    /* Runtime routing of Hercules 3Bx ports (no INT 10h mode set). */
    CHECK(video_init() == 0);
    port_out8(&g_cpu, 0x3BF, 0x01);
    CHECK(port_in8(&g_cpu, 0x3BF) == 0x01);
    port_out8(&g_cpu, 0x3B8, 0x0A);
    CHECK(port_in8(&g_cpu, 0x3B8) == 0x0A);
    port_out8(&g_cpu, 0x3B4, 0x05); port_out8(&g_cpu, 0x3B5, 0x02);
    port_out8(&g_cpu, 0x3B4, 0x05);
    CHECK(port_in8(&g_cpu, 0x3B5) == 0x02);
    {
        int w = 0, h = 0;
        video_get_size(&w, &h);
        CHECK(w == 720 && h == 348);
    }
    int10_set_mode(0x10);
}

static void test_symbol_metadata_and_copyprotect(void)
{
    const RecompSymbol *s;
    const RecompSymbolModule *mod;
    const uint16_t ss = 0x7000, sp = 0x1000, bp = 0x1200;
    const uint16_t buf_seg = 0x7100, buf_off = 0x0300;

    /* Generated constants keep the runtime's curated hard-coded values. */
    CHECK(SIMEARTH_SYM_MZ_ENTRY_LINEAR == 0x2A0EFu);
    CHECK(SIMEARTH_SYM_MZ_ENTRY_SEGMENT == 0x29D9u);
    CHECK(SIMEARTH_SYM_MZ_ENTRY_OFFSET == 0x035Fu);
    CHECK(SIMEARTH_SYM_MZ_ENTRY_SIZE == 0x187u);
    CHECK(SIMEARTH_SYM_COPYPROTECT_QUESTION_BUILDER_SEGMENT == 0x1676u);
    CHECK(strcmp(SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME, "fn_261CC") == 0);
    CHECK(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_COUNT_SEGMENT == 0x29D9u);
    CHECK(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_COUNT_OFFSET == 0x089Eu);
    CHECK(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_SEGMENT == 0x29D9u);
    CHECK(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_OFFSET == 0x08A2u);
    CHECK(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_LINEAR == 0x2A632u);

    /* Generated metadata lookup API (linear, seg:off, overlay, id, module). */
    s = recomp_symbol_lookup_linear(SIMEARTH_SYM_MZ_ENTRY_LINEAR);
    CHECK(s != NULL && strcmp(s->id, "mz_entry") == 0);
    CHECK(s != NULL && s->has_size && s->size == SIMEARTH_SYM_MZ_ENTRY_SIZE);
    CHECK(s != NULL && s->section == RECOMP_SYMBOL_FUNCTION && s->overlay == -1);
    CHECK(s != NULL && recomp_symbol_module_name(s->module) != NULL &&
          strcmp(recomp_symbol_module_name(s->module), "startup") == 0);
    s = recomp_symbol_lookup_seg_off(SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_SEGMENT,
                                     SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_OFFSET);
    CHECK(s != NULL && strcmp(s->id, "overlay_descriptor_table") == 0 &&
          s->linear == SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_LINEAR);
    s = recomp_symbol_lookup_overlay(11, 0x2D490u);
    CHECK(s != NULL && strcmp(s->id, "video_map_default_2d490") == 0 &&
          s->overlay_name != NULL && strcmp(s->overlay_name, "MAP.OVL") == 0);
    s = recomp_symbol_lookup_id("copyprotect_answer_compare");
    CHECK(s != NULL && s->lifted_name != NULL &&
          strcmp(s->lifted_name,
                 SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME) == 0);
    mod = recomp_symbol_module_lookup("newplanet_ui");
    CHECK(mod != NULL && strcmp(mod->id, "newplanet_ui") == 0 &&
          mod->title != NULL && mod->title[0] != '\0');
    CHECK(recomp_symbol_lookup_linear(0x123456u) == NULL);
    CHECK(recomp_symbol_module_at(9999u) == NULL);

    /* Copy-protection autofill still triggers only for caller segment
       fn_1676C and lifted name fn_261CC (now referenced via generated
       constants instead of literals). */
    CHECK(init_image("selftest.rom") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    for (int i = 0; i < 16; i++) mem_write8(&g_cpu, buf_seg, (uint16_t)(buf_off + i), 0);
    mem_write16(&g_cpu, ss, (uint16_t)(sp + 0), 0xFFFF);
    mem_write16(&g_cpu, ss, (uint16_t)(sp + 2),
                SIMEARTH_SYM_COPYPROTECT_QUESTION_BUILDER_SEGMENT);
    mem_write16(&g_cpu, ss, (uint16_t)(sp + 4), buf_off);
    mem_write16(&g_cpu, ss, (uint16_t)(sp + 6), buf_seg);
    mem_write16(&g_cpu, ss, (uint16_t)(bp - 6), 0); /* Venus row */
    mem_write16(&g_cpu, ss, (uint16_t)(bp - 4), 2); /* Mars column -> "687" */
    g_cpu.ss = ss; g_cpu.sp = sp; g_cpu.bp = bp;
    g_cpu.cs = 0x2444; g_cpu.ip = 0x1D8C;
    g_cpu.ds = 0x2000; g_cpu.es = 0x2000;
    g_cpu.flags = 0x0002; g_cpu.halted = 0;
    recomp_enter(SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME);
    CHECK(get_u8(buf_seg, buf_off) == '6');
    CHECK(get_u8(buf_seg, (uint16_t)(buf_off + 1)) == '8');
    CHECK(get_u8(buf_seg, (uint16_t)(buf_off + 2)) == '7');
    CHECK(get_u8(buf_seg, (uint16_t)(buf_off + 3)) == 0);

    for (int i = 0; i < 16; i++) mem_write8(&g_cpu, buf_seg, (uint16_t)(buf_off + i), 0);
    mem_write16(&g_cpu, ss, (uint16_t)(sp + 2),
                (uint16_t)(SIMEARTH_SYM_COPYPROTECT_QUESTION_BUILDER_SEGMENT + 1));
    recomp_enter(SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME);
    CHECK(get_u8(buf_seg, buf_off) == 0); /* wrong caller segment: no fill */

    mem_write16(&g_cpu, ss, (uint16_t)(sp + 2),
                SIMEARTH_SYM_COPYPROTECT_QUESTION_BUILDER_SEGMENT);
    recomp_enter("fn_other");
    CHECK(get_u8(buf_seg, buf_off) == 0); /* wrong lifted function name: no fill */
}

/* ---- Phase 6.1 opt-in enhancement / hook layer ------------------------- */

static int g_enh_calls[ENH_EVENT_COUNT];
static int g_enh_file_ops[ENH_DOS_FILE_FIND_NEXT + 1];
static EnhEvent g_enh_last[ENH_EVENT_COUNT];
static char g_enh_last_path[256];
static int g_enh_override_calls;
static int g_enh_guest_body_ran;

static int g_pcm_test_calls, g_pcm_test_cpu_nonnull;
static unsigned g_pcm_test_samples;
static int g_pcm_test_muted, g_pcm_test_saw_pcm;
static float g_pcm_test_gain;

static int enh_pcm_modify_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user;
    if (cpu) g_pcm_test_cpu_nonnull++;
    if (ev->kind == ENH_EVENT_AUDIO_PCM) {
        g_pcm_test_calls++;
        g_pcm_test_samples = ev->u.audio.samples;
        g_pcm_test_muted = ev->u.audio.muted;
        g_pcm_test_gain = ev->u.audio.gain;
        if (ev->u.audio.pcm) {
            g_pcm_test_saw_pcm = 1;
            for (unsigned i = 0; i < ev->u.audio.samples; i++)
                ev->u.audio.pcm[i] = (int16_t)(ev->u.audio.pcm[i] + 1);
        }
    }
    return ENH_HOOK_CONTINUE;
}

static int enh_record_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user;
    (void)cpu;
    if (ev->kind >= 0 && ev->kind < ENH_EVENT_COUNT) {
        g_enh_calls[ev->kind]++;
        g_enh_last[ev->kind] = *ev;
        if (ev->kind == ENH_EVENT_DOS_FILE) {
            if (ev->u.dos.file_op <= ENH_DOS_FILE_FIND_NEXT)
                g_enh_file_ops[ev->u.dos.file_op]++;
            snprintf(g_enh_last_path, sizeof g_enh_last_path, "%s",
                     ev->u.dos.path ? ev->u.dos.path : "");
            g_enh_last[ev->kind].u.dos.path = g_enh_last_path;
        }
    }
    return ENH_HOOK_CONTINUE;
}

static int enh_override_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user;
    (void)ev;
    g_enh_override_calls++;
    if (cpu) cpu->ax = 0x4242;
    return ENH_HOOK_SKIP_DEFAULT;
}

static void selftest_guest_body(CPU *cpu)
{
    RECOMP_ENTER(SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME);
    g_enh_guest_body_ran++;
}

static void test_enhancements_hook_layer(void)
{
    uint16_t h = 0;
    int rc;

    /* Default off: every dispatch helper is inert and silent. */
    enhancements_reset();
    memset(g_enh_calls, 0, sizeof g_enh_calls);
    memset(g_enh_last, 0, sizeof g_enh_last);
    memset(g_enh_file_ops, 0, sizeof g_enh_file_ops);
    g_enh_last_path[0] = '\0';
    g_mute_source_state = 0;
    g_master_mute_calls = 0;
    CHECK(!enhancements_enabled());
    CHECK(enhancements_hook_count() == 0);
    enhancements_dispatch_dos_int21(&g_cpu, ENH_PHASE_ENTER, 0x3C);
    enhancements_dispatch_dos_file(&g_cpu, ENH_DOS_FILE_CREATE, "off.tmp",
                                   0, 0, -1, 0, 0);
    enhancements_dispatch_bios_int10(&g_cpu, ENH_PHASE_ENTER);
    enhancements_dispatch_video_mode(&g_cpu, 3, 0x10);
    enhancements_dispatch_video_present(&g_cpu, 640, 350);
    enhancements_dispatch_bios_int16(&g_cpu, ENH_PHASE_ENTER);
    enhancements_dispatch_keyboard(&g_cpu, 0x1C, 0x0D, 1, "test", 0, 0);
    enhancements_dispatch_mouse(&g_cpu, 1, 0, 10, 20, 0, 0);
    enhancements_dispatch_mouse_int33(&g_cpu, ENH_PHASE_ENTER);
    enhancements_dispatch_focus(&g_cpu, 0);
    enhancements_dispatch_audio_init(&g_cpu);
    enhancements_dispatch_audio_port(&g_cpu, 1, 0x388, 0x55, 1);
    enhancements_dispatch_audio_speaker(&g_cpu, 1, 440);
    enhancements_dispatch_audio_pcm(&g_cpu, 512, 0, 1.0f);
    enhancements_dispatch_timer_tick(&g_cpu, 1);
    enhancements_checkpoint(&g_cpu, "off");
    enhancements_dispatch_overlay_load(&g_cpu, 0, "GR.OVL", 0x2AD2, 0x2AD20, 0x1980);
    CHECK(enhancements_guest_enter(&g_cpu,
                                   SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME) == 0);
    CHECK(enhancements_total_dispatches() == 0);
    CHECK(enhancements_total_hook_fires() == 0);
    CHECK(g_master_mute_calls == 0 && audio_mute_sources() == 0);

    /* Spec validation and feature-name normalization. */
    CHECK(enhancements_check_spec("") == 0);
    CHECK(enhancements_check_spec("none") == 0);
    CHECK(enhancements_check_spec("off") == 0);
    CHECK(enhancements_check_spec("guest-trace,mute_focus") == 0);
    CHECK(enhancements_check_spec("guest_trace; mute-focus") == 0);
    CHECK(enhancements_check_spec("bogus") != 0);
    CHECK(strstr(enhancements_last_error(), "bogus") != NULL);
    CHECK(enhancements_check_spec("none,guest-trace") != 0);

    /* Register one typed hook for every event category; bad registrations fail. */
    enhancements_reset();
    memset(g_enh_calls, 0, sizeof g_enh_calls);
    memset(g_enh_file_ops, 0, sizeof g_enh_file_ops);
    for (int k = 0; k < ENH_EVENT_COUNT; k++) {
        char name[64];
        snprintf(name, sizeof name, "test:%s",
                 enhancements_event_name((EnhEventKind)k));
        EnhanceHookDesc d;
        memset(&d, 0, sizeof d);
        d.name = name;
        d.kind = (EnhEventKind)k;
        d.symbol = (k == ENH_EVENT_GUEST_FUNCTION)
                       ? SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME : NULL;
        d.fn = enh_record_hook;
        d.priority = 0;
        CHECK(enhancements_register(&d) == 0);
    }
    CHECK(enhancements_hook_count() == (unsigned)ENH_EVENT_COUNT);
    CHECK(enhancements_enabled());
    {
        EnhanceHookDesc dup, bad;
        memset(&dup, 0, sizeof dup);
        dup.name = "test:guest.function";
        dup.kind = ENH_EVENT_GUEST_FUNCTION;
        dup.symbol = "mz_entry";
        dup.fn = enh_record_hook;
        CHECK(enhancements_register(&dup) != 0);
        memset(&bad, 0, sizeof bad);
        bad.name = "test:bad-symbol";
        bad.kind = ENH_EVENT_GUEST_FUNCTION;
        bad.symbol = "no_such_symbol";
        bad.fn = enh_record_hook;
        CHECK(enhancements_register(&bad) != 0);
        CHECK(strstr(enhancements_last_error(), "no_such_symbol") != NULL);
        memset(&bad, 0, sizeof bad);
        bad.name = "test:data-symbol";
        bad.kind = ENH_EVENT_GUEST_FUNCTION;
        bad.symbol = "bda_tick_count";
        bad.fn = enh_record_hook;
        CHECK(enhancements_register(&bad) != 0);
    }
    CHECK(enhancements_hook_count() == (unsigned)ENH_EVENT_COUNT);

    /* Trigger real runtime boundaries and verify typed payloads. */
    CHECK(init_image("selftest.rom") == 0);
    CHECK(video_init() == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();

    enhancements_checkpoint(&g_cpu, "selftest");
    CHECK(g_enh_calls[ENH_EVENT_STATE_CHECKPOINT] == 1);
    CHECK(strcmp(g_enh_last[ENH_EVENT_STATE_CHECKPOINT].u.timer.checkpoint,
                 "selftest") == 0);

    enhancements_dispatch_video_present(&g_cpu, 640, 350);
    CHECK(g_enh_calls[ENH_EVENT_VIDEO_PRESENT] == 1);
    CHECK(g_enh_last[ENH_EVENT_VIDEO_PRESENT].u.video.width == 640 &&
          g_enh_last[ENH_EVENT_VIDEO_PRESENT].u.video.height == 350);

    enhancements_dispatch_overlay_load(&g_cpu, 11, "MAP.OVL", 0x2D49,
                                       0x2D490, 0x270);
    CHECK(g_enh_calls[ENH_EVENT_OVERLAY_LOAD] == 1);
    CHECK(g_enh_last[ENH_EVENT_OVERLAY_LOAD].u.overlay.index == 11 &&
          g_enh_last[ENH_EVENT_OVERLAY_LOAD].u.overlay.name != NULL &&
          strcmp(g_enh_last[ENH_EVENT_OVERLAY_LOAD].u.overlay.name,
                 "MAP.OVL") == 0);

    enhancements_dispatch_audio_init(&g_cpu);
    CHECK(g_enh_calls[ENH_EVENT_AUDIO_INIT] == 1);

    /* DOS INT 21h file create/close/delete through the real dispatcher. */
    CHECK(dos_create_file("enh_test.tmp", &h) == 0);
    g_cpu.ax = 0x3E00; g_cpu.bx = h; call_int(0x21);
    set_str_2000("enh_test.tmp");
    g_cpu.ax = 0x4100; call_int(0x21);
    CHECK(g_enh_calls[ENH_EVENT_DOS_INT21] == 6);
    CHECK(g_enh_file_ops[ENH_DOS_FILE_CREATE] == 1);
    CHECK(g_enh_file_ops[ENH_DOS_FILE_CLOSE] == 1);
    CHECK(g_enh_file_ops[ENH_DOS_FILE_DELETE] == 1);
    CHECK(g_enh_last[ENH_EVENT_DOS_FILE].u.dos.file_op == ENH_DOS_FILE_DELETE);
    CHECK(strcmp(g_enh_last[ENH_EVENT_DOS_FILE].u.dos.path,
                 "enh_test.tmp") == 0);
    CHECK(g_enh_last[ENH_EVENT_DOS_FILE].u.dos.ok == 1);

    /* BIOS INT 10h mode set and INT 16h service. */
    g_cpu.ah = 0x00; g_cpu.al = 0x12; call_int(0x10);
    CHECK(g_enh_calls[ENH_EVENT_BIOS_INT10] == 2);
    CHECK(g_enh_calls[ENH_EVENT_VIDEO_MODE] == 1);
    CHECK(g_enh_last[ENH_EVENT_VIDEO_MODE].u.video.new_mode == 0x12);
    int10_set_mode(0x10);
    CHECK(g_enh_calls[ENH_EVENT_VIDEO_MODE] == 2);
    g_cpu.ah = 0x02; call_int(0x16);
    CHECK(g_enh_calls[ENH_EVENT_BIOS_INT16] == 2);

    /* Audio port/speaker boundaries. */
    port_out8(&g_cpu, 0x388, 0x55);
    CHECK(g_enh_calls[ENH_EVENT_AUDIO_PORT] == 1);
    CHECK(g_enh_last[ENH_EVENT_AUDIO_PORT].u.audio.port == 0x388 &&
          g_enh_last[ENH_EVENT_AUDIO_PORT].u.audio.value == 0x55 &&
          g_enh_last[ENH_EVENT_AUDIO_PORT].u.audio.is_output == 1);
    g_spk_calls = 0;
    port_out8(&g_cpu, 0x61, 0x23);
    CHECK(g_enh_calls[ENH_EVENT_AUDIO_PORT] == 2);
    CHECK(g_enh_last[ENH_EVENT_AUDIO_PORT].u.audio.port == 0x61 &&
          g_enh_last[ENH_EVENT_AUDIO_PORT].u.audio.speaker_on == 1);
    port_out8(&g_cpu, 0x61, 0x20);

    /* Keyboard event delivery boundary: queue one make key and trigger poll. */
    clear_keys();
    queue_key(0x1c0d);
    ivt_write_direct(0x09, 0x1692, 0x071A);
    g_disp_chain_kbd_builtin = 1;
    g_cpu.cs = 0x1000; g_cpu.ss = 0x8000; g_cpu.sp = 0x1000;
    g_cpu.flags = 0x0202;
    recomp_enter("fn_enh_kbd");
    CHECK(g_enh_calls[ENH_EVENT_INPUT_KEYBOARD] >= 1);
    CHECK(g_enh_last[ENH_EVENT_INPUT_KEYBOARD].u.input.scan == 0x1C &&
          g_enh_last[ENH_EVENT_INPUT_KEYBOARD].u.input.ascii == 0x0D &&
          g_enh_last[ENH_EVENT_INPUT_KEYBOARD].u.input.make == 1);
    g_disp_chain_kbd_builtin = 0;
    clear_keys();

    /* INT 33h + mouse callback event boundary. */
    g_host_mx = 100; g_host_my = 50; g_host_mb = 0;
    g_cpu.ax = 0x0003; call_int(0x33);
    CHECK(g_enh_calls[ENH_EVENT_INPUT_INT33] == 2);
    g_cpu.ax = 0x000C; g_cpu.cx = 0x0007; g_cpu.es = 0x1692;
    g_cpu.dx = 0x0483; call_int(0x33);
    CHECK(g_enh_calls[ENH_EVENT_INPUT_INT33] == 4);
    reset_dispatch();
    g_cpu.ax = 0xAAAA; g_cpu.bx = 0xBBBB; g_cpu.cx = 0xCCCC;
    g_cpu.dx = 0xDDDD; g_cpu.cs = 0x1000; g_cpu.ss = 0x8000;
    g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    recomp_enter("fn_enh_cb0");
    {
        int before_mouse = g_enh_calls[ENH_EVENT_INPUT_MOUSE];
        g_host_mx = 120; g_host_my = 60; g_host_mb = 1;
        recomp_enter("fn_enh_cb1");
        CHECK(g_enh_calls[ENH_EVENT_INPUT_MOUSE] == before_mouse + 1);
    }
    CHECK(g_enh_last[ENH_EVENT_INPUT_MOUSE].u.input.buttons == 1 &&
          g_enh_last[ENH_EVENT_INPUT_MOUSE].u.input.event_mask == 3);
    CHECK(g_enh_last[ENH_EVENT_INPUT_MOUSE].u.input.handler_seg == 0x1692 &&
          g_enh_last[ENH_EVENT_INPUT_MOUSE].u.input.handler_off == 0x0483);
    g_host_mb = 0;
    g_cpu.es = 0; g_cpu.ax = 0x000C; g_cpu.cx = 0; g_cpu.dx = 0;
    call_int(0x33);
    g_host_mx = 320; g_host_my = 175;

    /* Timer tick boundary through timer_irq_poll/recomp_enter. */
    clear_keys();
    runtime_test_reset_timing();
    set_env("SIMEARTH_TIME_SCALE", "4");
    runtime_test_set_ms(500000UL);
    CHECK(vga_ticks() == 0);
    ivt_write_direct(0x08, 0x2000, 0x0300);
    reset_dispatch();
    g_disp_timer_mode = 1;
    clear_cpu_regs();
    g_cpu.ss = 0x8000; g_cpu.sp = 0x1000; g_cpu.flags = 0x0202;
    runtime_test_set_ms(501000UL);
    recomp_enter("fn_enh_t0");
    runtime_test_set_ms(502000UL);
    {
        int before = g_enh_calls[ENH_EVENT_TIMER_TICK];
        recomp_enter("fn_enh_t1");
        CHECK(g_enh_calls[ENH_EVENT_TIMER_TICK] - before == 16);
        CHECK(g_enh_last[ENH_EVENT_TIMER_TICK].u.timer.tick > 0);
    }
    set_env("SIMEARTH_TIME_SCALE", NULL);
    runtime_test_reset_timing();

    /* Guest function observation uses generated metadata fields. */
    g_cpu.ax = 0; g_cpu.cs = 0x1234; g_cpu.sp = 0x1000;
    recomp_enter(SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME);
    CHECK(g_enh_calls[ENH_EVENT_GUEST_FUNCTION] == 1);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.symbol != NULL);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.symbol_id != NULL &&
          strcmp(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.symbol_id,
                 "mz_entry") == 0);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.lifted_name != NULL &&
          strcmp(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.lifted_name,
                 SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME) == 0);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.module != NULL &&
          strcmp(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.module,
                 "startup") == 0);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.linear ==
          SIMEARTH_SYM_MZ_ENTRY_LINEAR);
    CHECK(g_enh_last[ENH_EVENT_GUEST_FUNCTION].u.guest.cs == 0x1234);

    /* Guest-function override (ENH_HOOK_SKIP_DEFAULT) via RECOMP_ENTER. */
    enhancements_reset();
    {
        EnhanceHookDesc d;
        memset(&d, 0, sizeof d);
        d.name = "test:override-mz";
        d.kind = ENH_EVENT_GUEST_FUNCTION;
        d.symbol = "mz_entry";
        d.fn = enh_override_hook;
        CHECK(enhancements_register(&d) == 0);
    }
    g_enh_override_calls = 0;
    g_enh_guest_body_ran = 0;
    g_cpu.ax = 0;
    selftest_guest_body(&g_cpu);
    CHECK(g_enh_override_calls == 1);
    CHECK(g_enh_guest_body_ran == 0);
    CHECK(g_cpu.ax == 0x4242);
    CHECK(enhancements_unregister("test:override-mz") == 0);
    selftest_guest_body(&g_cpu);
    CHECK(g_enh_guest_body_ran == 1);

    /* Pilot feature mute-focus: mute while unfocused, restore user state. */
    enhancements_reset();
    audio_set_master_mute(0);
    g_master_mute_calls = 0;
    CHECK(enhancements_configure("mute-focus") == 0);
    CHECK(enhancements_enabled());
    CHECK(enhancements_feature_enabled("mute_focus"));
    CHECK(!enhancements_feature_enabled("guest-trace"));
    enhancements_dispatch_focus(&g_cpu, 0);
    CHECK(audio_mute_sources() != 0);
    {
        int calls = g_master_mute_calls;
        enhancements_dispatch_focus(&g_cpu, 0);
        CHECK(g_master_mute_calls == calls); /* duplicate loss is inert */
    }
    enhancements_dispatch_focus(&g_cpu, 1);
    CHECK(audio_mute_sources() == 0);
    CHECK(enhancements_hook_fires("mute-focus") == 3);
    audio_set_master_mute(1); /* user-muted baseline stays muted on refocus */
    enhancements_dispatch_focus(&g_cpu, 0);
    CHECK(audio_mute_sources() != 0);
    enhancements_dispatch_focus(&g_cpu, 1);
    CHECK(audio_mute_sources() != 0);
    audio_set_master_mute(0);
    CHECK(enhancements_event_fires(ENH_EVENT_INPUT_FOCUS) == 5);
    /* A mute changed while unfocused is kept, and unmuting stays silent (#69). */
    enhancements_dispatch_focus(&g_cpu, 0);
    audio_set_master_mute(1);
    enhancements_dispatch_focus(&g_cpu, 1);
    CHECK(audio_get_master_mute() == 1);
    enhancements_dispatch_focus(&g_cpu, 0);
    audio_set_master_mute(0);
    CHECK(audio_mute_sources() != 0);
    enhancements_dispatch_focus(&g_cpu, 1);
    CHECK(audio_get_master_mute() == 0);
    CHECK(audio_mute_sources() == 0);
    /* A minimized window stays silent through every focus change. */
    enhancements_dispatch_focus(&g_cpu, 0);
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 1);
    enhancements_dispatch_focus(&g_cpu, 1);
    CHECK(audio_mute_sources() == AUDIO_MUTE_MINIMIZED);
    enhancements_dispatch_focus(&g_cpu, 0);
    audio_set_mute_source(AUDIO_MUTE_MINIMIZED, 0);
    CHECK(audio_mute_sources() == AUDIO_MUTE_FOCUS);
    /* Turning the feature off while unfocused clears only its own source. */
    audio_set_master_mute(1);
    enhancements_reset();
    CHECK(audio_mute_sources() == AUDIO_MUTE_USER);
    audio_set_master_mute(0);

    /* reference-audio selects the synth variant and clears it on reset. */
    CHECK(g_reference_synth == 0);
    CHECK(enhancements_configure("reference_audio") == 0);
    CHECK(enhancements_feature_enabled("reference-audio"));
    CHECK(g_reference_synth == 1);
    CHECK(enhancements_hook_count() == 0);
    enhancements_reset();
    CHECK(g_reference_synth == 0);

    /* Pilot feature guest-trace: named entries + SIMEARTH_ENHANCE_GUEST. */
    CHECK(enhancements_configure("guest-trace") == 0);
    CHECK(enhancements_feature_enabled("guest-trace"));
    CHECK(enhancements_hook_count() >= 8);
    CHECK(enhancements_hook_fires("guest-trace:mz_entry") == 0);
    runtime_test_reset_timing();
    runtime_test_set_ms(1000000UL);
    clear_keys();
    reset_dispatch();
    rc = recomp_enter(SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME);
    CHECK(rc == 0);
    CHECK(enhancements_hook_fires("guest-trace:mz_entry") == 1);
    CHECK(enhancements_event_fires(ENH_EVENT_GUEST_FUNCTION) == 1);
    {
        int before = (int)enhancements_event_fires(ENH_EVENT_GUEST_FUNCTION);
        rc = recomp_enter("fn_not_curated");
        CHECK(rc == 0);
        CHECK((int)enhancements_event_fires(ENH_EVENT_GUEST_FUNCTION) == before);
    }
    enhancements_reset();
    set_env("SIMEARTH_ENHANCE_GUEST", "copyprotect_answer_compare,fn_24ED8");
    CHECK(enhancements_configure("guest-trace") == 0);
    CHECK(enhancements_hook_count() == 2);
    CHECK(enhancements_hook_fires("guest-trace:ui_quit_command") == 0);
    set_env("SIMEARTH_ENHANCE_GUEST", "definitely_not_a_symbol");
    CHECK(enhancements_configure("guest-trace") != 0);
    CHECK(strstr(enhancements_last_error(), "definitely_not_a_symbol") != NULL);
    set_env("SIMEARTH_ENHANCE_GUEST", NULL);

    /* audio.pcm live bridge sync and writable mixed-PCM payload. */
    enhancements_reset();
    CHECK(g_audio_pcm_hook_fn == NULL);
    {
        EnhanceHookDesc pd;
        memset(&pd, 0, sizeof pd);
        pd.name = "test:pcm-processor";
        pd.kind = ENH_EVENT_AUDIO_PCM;
        pd.fn = enh_pcm_modify_hook;
        pd.priority = 0;
        CHECK(enhancements_register(&pd) == 0);
        CHECK(g_audio_pcm_hook_fn != NULL);
        g_pcm_test_calls = 0;
        g_pcm_test_cpu_nonnull = 0;
        g_pcm_test_saw_pcm = 0;
        g_pcm_test_samples = 0;
        int16_t pb[4] = { 100, 200, 300, 400 };
        g_audio_pcm_hook_fn(g_audio_pcm_hook_user, pb, 4, 0, 0.5f);
        CHECK(g_pcm_test_calls == 1 && g_pcm_test_cpu_nonnull == 0);
        CHECK(g_pcm_test_samples == 4 && g_pcm_test_muted == 0 &&
              g_pcm_test_gain == 0.5f && g_pcm_test_saw_pcm == 1);
        CHECK(pb[0] == 101 && pb[1] == 201 && pb[2] == 301 && pb[3] == 401);
        /* Legacy metadata-only helper carries pcm == NULL. */
        g_pcm_test_calls = 0;
        g_pcm_test_saw_pcm = 0;
        enhancements_dispatch_audio_pcm(&g_cpu, 512, 1, 1.0f);
        CHECK(g_pcm_test_calls == 1 && g_pcm_test_samples == 512 &&
              g_pcm_test_muted == 1 && g_pcm_test_saw_pcm == 0);
        CHECK(enhancements_event_fires(ENH_EVENT_AUDIO_PCM) == 2);
        CHECK(enhancements_unregister("test:pcm-processor") == 0);
        CHECK(g_audio_pcm_hook_fn == NULL);
    }

    /* Final reset: layer fully off again, no hooks/side effects. */
    enhancements_reset();
    g_master_mute_calls = 0;
    enhancements_dispatch_focus(&g_cpu, 0);
    CHECK(!enhancements_enabled());
    CHECK(g_master_mute_calls == 0 && audio_mute_sources() == 0);
    CHECK(enhancements_hook_count() == 0);
    CHECK(enhancements_guest_enter(&g_cpu,
                                   SIMEARTH_SYM_MZ_ENTRY_LIFTED_NAME) == 0);
    CHECK(enhancements_total_dispatches() == 0);
}

/* ---- menu-es prototype on a fake menu (docs/GUEST_TEXT.md) ------------- */
#define ES_DG    0x5169u
#define ES_SEG   0x6000u   /* fake menu resource */
#define ES_STR   0x0400u
#define ES_ITEMS 9u

static const char *const g_es_lists[3][ES_ITEMS + 1] = {
    { "File", "Windows", "Models", "Graphs", "Options", "Speed", "DataSound",
      NULL },
    { " New Planet", " Load Planet", " Save Planet", " Save As...", "--",
      " Snapshot", "--", " Quit", NULL },
    { " Goto Events", "\020Update Background", " Compress Edit Screen",
      "\020Music", "\020Sound Effects", " Messages", "\020Autoscroll", "--",
      " Save Options & Windows", NULL },
};

/* Root entries 0, 1 and 5 hold the lists above; 2 is an untranslated list. */
static void es_setup_menu(void)
{
    static const unsigned root_index[3] = { 0, 1, 5 };
    uint16_t str = ES_STR;
    memset(g_cpu.mem + ES_SEG * 16u, 0, 0x1000);
    memset(g_cpu.mem + 0xE0000u, 0, 0x1000);
    for (unsigned l = 0; l < 3; l++) {
        uint16_t table = (uint16_t)(0x0040u + l * 0x40u);
        mem_write16(&g_cpu, ES_SEG, (uint16_t)(root_index[l] * 4u), table);
        mem_write16(&g_cpu, ES_SEG, (uint16_t)(root_index[l] * 4u + 2u),
                    ES_SEG);
        for (unsigned i = 0; g_es_lists[l][i]; i++) {
            int n = (int)strlen(g_es_lists[l][i]) + 1;
            put_bytes(ES_SEG, str, g_es_lists[l][i], n);
            mem_write16(&g_cpu, ES_SEG, (uint16_t)(table + i * 4u), str);
            mem_write16(&g_cpu, ES_SEG, (uint16_t)(table + i * 4u + 2u),
                        ES_SEG);
            str = (uint16_t)(str + n);
        }
    }
    mem_write16(&g_cpu, ES_DG, 0xA394, 0);
    mem_write16(&g_cpu, ES_DG, 0xA396, ES_SEG);
    mem_write16(&g_cpu, ES_DG, 0x7FCE, 0);
    mem_write16(&g_cpu, ES_DG, 0x7FD0, 0xC100);
    mem_write16(&g_cpu, ES_DG, 0x7FD2, 14);
    mem_write8(&g_cpu, ES_DG, 0x7FD4, 14);
    mem_write8(&g_cpu, ES_DG, 0x7FD6, 8);
    mem_write16(&g_cpu, ES_DG, 0x7FAA, 640);
}

static const char *es_label(unsigned list, unsigned item)
{
    uint16_t table = (uint16_t)(0x0040u + list * 0x40u + item * 4u);
    uint16_t off = mem_read16(&g_cpu, ES_SEG, table);
    uint16_t seg = mem_read16(&g_cpu, ES_SEG, (uint16_t)(table + 2u));
    return (const char *)g_cpu.mem + seg * 16u + off;
}

static void test_menu_es(void)
{
    static uint8_t before[0x1000];
    const char *fn = SIMEARTH_SYM_UI_MENU_BAR_DRAW_LIFTED_NAME;
    CPU saved;
    CHECK(init_image("selftest.rom") == 0);
    enhancements_reset();

    /* Off: the hook point leaves the menu alone. */
    es_setup_menu();
    memcpy(before, g_cpu.mem + ES_SEG * 16u, sizeof before);
    CHECK(enhancements_guest_enter(&g_cpu, fn) == 0);
    CHECK(!memcmp(before, g_cpu.mem + ES_SEG * 16u, sizeof before));
    CHECK(mem_read16(&g_cpu, 0xE000, 0x0100) == 0);

    CHECK(enhancements_configure("menu_es") == 0);
    CHECK(enhancements_hook_count() == 1);

    /* No menu loaded yet. */
    mem_write16(&g_cpu, ES_DG, 0xA396, 0);
    CHECK(enhancements_guest_enter(&g_cpu, fn) == 0);
    CHECK(!strcmp(es_label(0, 0), "File"));

    /* A small-cell font, a non-ROM font, a narrow screen or an unexpected
     * label each keep the whole menu English. */
    for (int k = 0; k < 4; k++) {
        es_setup_menu();
        if (k == 0) mem_write8(&g_cpu, ES_DG, 0x7FD6, 4);
        if (k == 1) mem_write16(&g_cpu, ES_DG, 0x7FD0, 0x7000);
        if (k == 2) mem_write16(&g_cpu, ES_DG, 0x7FAA, 320);
        if (k == 3) g_cpu.mem[ES_SEG * 16u + ES_STR] = 'P';
        memcpy(before, g_cpu.mem + ES_SEG * 16u, sizeof before);
        CHECK(enhancements_guest_enter(&g_cpu, fn) == 0);
        CHECK(!memcmp(before, g_cpu.mem + ES_SEG * 16u, sizeof before));
    }

    /* Translated: registers untouched, body still runs, marks kept. */
    es_setup_menu();
    memcpy(before, g_cpu.mem + ES_SEG * 16u, sizeof before);
    saved = g_cpu;
    CHECK(enhancements_guest_enter(&g_cpu, fn) == 0);
    CHECK(!memcmp(&saved, &g_cpu, sizeof saved));
    CHECK(!strcmp(es_label(0, 0), "Archivo"));
    CHECK(!strcmp(es_label(0, 3), "Gr\240ficos"));
    CHECK(!strcmp(es_label(1, 0), " Nuevo planeta"));
    CHECK(!strcmp(es_label(1, 4), "--"));
    CHECK(!strcmp(es_label(1, 7), " Salir"));
    CHECK(!strcmp(es_label(2, 3), "\020M\243sica"));
    CHECK(!strcmp(es_label(2, 5), " Mensajes"));
    /* The English strings themselves are not modified. */
    CHECK(!memcmp(before + ES_STR, g_cpu.mem + ES_SEG * 16u + ES_STR,
                  sizeof before - ES_STR));

    /* Limits of the guest code that consumes these labels. */
    for (unsigned l = 0; l < 3; l++) {
        size_t widest = 0;
        unsigned rows = 0;
        for (unsigned i = 0; g_es_lists[l][i]; i++, rows++) {
            const char *s = es_label(l, i);
            size_t n = strlen(s);
            if (n > widest) widest = n;
            CHECK(strchr(s, '%') == NULL);          /* used as a format */
            /* First-letter selection needs a typeable letter. */
            if (l && s[1] != '-')
                CHECK(s[1] >= 'A' && s[1] <= 'Z');
        }
        /* fn_0D0F3 builds all rows in a 500-byte stack buffer. */
        if (l) CHECK(rows * (widest + 1u) <= 500u && widest <= 78u);
    }

    /* The desktop repaint calls the same function again: a guest mark write
     * must survive and nothing may be translated twice. */
    g_cpu.mem[(size_t)((const uint8_t *)es_label(2, 3) - g_cpu.mem)] = 0x20;
    memcpy(before, g_cpu.mem + 0xE0000u, sizeof before);
    CHECK(enhancements_guest_enter(&g_cpu, fn) == 0);
    CHECK(!memcmp(before, g_cpu.mem + 0xE0000u, sizeof before));
    CHECK(!strcmp(es_label(2, 3), " M\243sica"));
    /* The host Speed menu table at E000:0000..00FF is not touched. */
    for (unsigned i = 0; i < 0x100u; i++)
        if (g_cpu.mem[0xE0000u + i]) { CHECK(!"scratch overlap"); break; }
    enhancements_reset();
    CHECK(!enhancements_enabled());
}

/* Flags as the 8086 manual defines them, one at a time. */
static uint16_t reference_flags(unsigned a, unsigned b, int sub, int bits)
{
    unsigned mask = (1u << bits) - 1u, sign = 1u << (bits - 1);
    unsigned r = (sub ? a - b : a + b) & mask;
    int sa = (a & sign) != 0, sb = (b & sign) != 0, sr = (r & sign) != 0;
    int ones = 0;
    uint16_t f = 0;
    for (int i = 0; i < 8; i++) ones += (r >> i) & 1;
    if (sub ? a < b : a + b > mask) f |= FLAG_CF;
    if (sub ? (sa != sb && sr != sa) : (sa == sb && sr != sa)) f |= FLAG_OF;
    if (sub ? (a & 15) < (b & 15) : (a & 15) + (b & 15) > 15) f |= FLAG_AF;
    if (!r) f |= FLAG_ZF;
    if (sr) f |= FLAG_SF;
    if (!(ones & 1)) f |= FLAG_PF;
    return f;
}

static void test_arithmetic_flags(void)
{
    const uint16_t keep = FLAG_IF | FLAG_DF;    /* must survive */
    unsigned bad = 0;
    CPU c = g_cpu;
    for (unsigned a = 0; a < 256; a++)
        for (unsigned b = 0; b < 256; b++) {
            c.flags = 0xFFFF;
            bad += flags_add8(&c, (uint8_t)a, (uint8_t)b) != (uint8_t)(a + b);
            bad += (c.flags & 0x0FFF & ~(FLAG_TF | 0x2A)) !=
                   (reference_flags(a, b, 0, 8) | keep);
            c.flags = keep;
            bad += flags_sub8(&c, (uint8_t)a, (uint8_t)b) != (uint8_t)(a - b);
            bad += c.flags != (reference_flags(a, b, 1, 8) | keep);
        }
    CHECK(bad == 0);
    bad = 0;
    for (unsigned a = 0; a < 65536; a += 251)
        for (unsigned b = 0; b < 65536; b += 127)
            for (int edge = 0; edge < 2; edge++) {
                unsigned x = edge ? (a & 1 ? 0x7FFF : 0x8000) : a;
                c.flags = keep;
                bad += flags_add16(&c, (uint16_t)x, (uint16_t)b) != (uint16_t)(x + b);
                bad += c.flags != (reference_flags(x, b, 0, 16) | keep);
                c.flags = keep;
                bad += flags_sub16(&c, (uint16_t)x, (uint16_t)b) != (uint16_t)(x - b);
                bad += c.flags != (reference_flags(x, b, 1, 16) | keep);
            }
    CHECK(bad == 0);
}

/* The inline RAM path has to hand over to the hooks at exactly their bounds. */
static void test_memory_hook_bounds(void)
{
    uint8_t v = 0;
    CPU *c = &g_cpu;
    uint8_t save_low = mem_read8(c, 0, 0x4FF), save_ram = g_mem[0x500];
    mem_write16(c, 0, 0x4FF, 0xB1A7);
    CHECK(lowmem_read8(c, 0x4FF, &v) && v == 0xA7);
    CHECK(g_mem[0x500] == 0xB1);
    CHECK(mem_read16(c, 0, 0x4FF) == 0xB1A7);
    mem_write8(c, 0, 0x4FF, save_low);
    g_mem[0x500] = save_ram;

    /* A word at offset FFFF wraps to offset 0 of the same segment. */
    uint8_t a = g_mem[0x8FFFF], b = g_mem[0x80000], d = g_mem[0x90000];
    g_mem[0x90000] = 0x33;
    mem_write16(c, 0x8000, 0xFFFF, 0x2211);
    CHECK(g_mem[0x8FFFF] == 0x11 && g_mem[0x80000] == 0x22);
    CHECK(g_mem[0x90000] == 0x33);
    CHECK(mem_read16(c, 0x8000, 0xFFFF) == 0x2211);
    g_mem[0x8FFFF] = a; g_mem[0x80000] = b; g_mem[0x90000] = d;

    /* A word across 9FFFF/A0000 is half RAM, half EGA planes. */
    uint8_t mode = video_get_mode(), flat = g_mem[0xA0000], last = g_mem[0x9FFFF];
    video_set_mode(0x10);
    g_mem[0xA0000] = 0x77;
    mem_write16(c, 0x9000, 0xFFFF, 0);          /* wraps: must not touch EGA */
    mem_write16(c, 0x9FFF, 0x000F, 0x5AC3);
    CHECK(g_mem[0x9FFFF] == 0xC3);
    CHECK(g_mem[0xA0000] == 0x77);
    CHECK(mem_read8(c, 0xA000, 0) == 0x5A);
    CHECK(mem_read16(c, 0x9FFF, 0x000F) == 0x5AC3);
    g_mem[0xA0000] = flat;
    g_mem[0x9FFFF] = last;
    video_set_mode(mode);
}

static void test_smc_exec8(void)
{
    /* Synthetic code bytes at 9000:0100; recomp_smc_exec8 reads the current
     * two bytes each time, like a CPU re-fetching self-modified code. */
    uint16_t seg = 0x9000, off = 0x0100;
    uint32_t lin = (uint32_t)seg * 16u + off;
    uint8_t *code = g_mem + lin;

    /* 22 C0 = and al, al: identity + logic flags. */
    code[0] = 0x22; code[1] = 0xC0;
    g_cpu.al = 0x5A; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0x5A);
    CHECK(!zf(&g_cpu) && !sf(&g_cpu) && !cf(&g_cpu) && !of(&g_cpu));
    g_cpu.al = 0x00; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0x00 && zf(&g_cpu));

    /* F6 D0 = not al: inverted value, flags untouched. */
    code[0] = 0xF6; code[1] = 0xD0;
    g_cpu.al = 0x5A;
    g_cpu.flags = (uint16_t)(FLAG_CF | FLAG_ZF | FLAG_SF | FLAG_OF);
    {
        uint16_t before = g_cpu.flags;
        recomp_smc_exec8(&g_cpu, seg, off);
        CHECK(g_cpu.al == 0xA5);
        CHECK(g_cpu.flags == before);
    }

    /* 22 FF / F6 D7 = and bh,bh / not bh (used by GR.OVL's 2AFC6 fills). */
    code[0] = 0x22; code[1] = 0xFF;
    g_cpu.bh = 0x81; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.bh == 0x81 && sf(&g_cpu) && !zf(&g_cpu));
    code[0] = 0xF6; code[1] = 0xD7;
    g_cpu.bh = 0x81; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.bh == 0x7E && g_cpu.flags == 0);

    /* 32 C4 xor al,ah; 0A C4 or al,ah; 22 C4 and al,ah. */
    code[0] = 0x32; code[1] = 0xC4;
    g_cpu.al = 0xF0; g_cpu.ah = 0x0F; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0xFF && sf(&g_cpu) && !zf(&g_cpu) && !cf(&g_cpu));
    code[0] = 0x0A; code[1] = 0xC4;
    g_cpu.al = 0xF0; g_cpu.ah = 0x0F; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0xFF);
    code[0] = 0x22; code[1] = 0xC4;
    g_cpu.al = 0xFF; g_cpu.ah = 0x0F; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0x0F);

    /* 32 E2 xor ah,dl (destination reg=4 AH, source r/m=2 DL). */
    code[0] = 0x32; code[1] = 0xE2;
    g_cpu.ah = 0x12; g_cpu.dl = 0x34; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.ah == 0x26 && g_cpu.al == 0x0F);

    /* F6 D8 = neg al. */
    code[0] = 0xF6; code[1] = 0xD8;
    g_cpu.al = 0x01; g_cpu.flags = 0;
    recomp_smc_exec8(&g_cpu, seg, off);
    CHECK(g_cpu.al == 0xFF && cf(&g_cpu));

    code[0] = 0; code[1] = 0;
}

/* ---- crash report formatting / injected action backend tests ------------- */

static char g_crash_copy_text[4096];
static int g_crash_copy_calls;
static char g_crash_open_url[4096];
static int g_crash_open_calls;
static int g_crash_show_calls;
static int g_crash_nested_rc;
static int g_crash_show_action;

static int crash_test_copy(void *user, const char *text)
{
    (void)user;
    g_crash_copy_calls++;
    snprintf(g_crash_copy_text, sizeof g_crash_copy_text, "%s", text ? text : "");
    return 0;
}

static int crash_test_open_url(void *user, const char *url)
{
    (void)user;
    g_crash_open_calls++;
    snprintf(g_crash_open_url, sizeof g_crash_open_url, "%s", url ? url : "");
    return 0;
}

static int crash_test_show(void *user, const char *report_text,
                           const char *report_path, const char *github_url,
                           int *action)
{
    (void)user;
    g_crash_show_calls++;
    CHECK(report_text != NULL && strstr(report_text, "Lovelock crash report") != NULL);
    CHECK(report_path != NULL && strstr(report_path, "crash_report.txt") != NULL);
    CHECK(github_url != NULL && strstr(github_url, "issues/new?title=") != NULL);
    if (g_crash_show_calls == 1) {
        /* Re-entrant crash handling must be ignored by the recursion guard. */
        g_crash_nested_rc = crash_report_handle_fatal("nested-test",
                                                      "recursive crash test", 77);
        *action = g_crash_show_action;
    }
    return 0;
}

static void test_crash_report(void)
{
    crash_report_configure("9.9.9-test", "scale=fit\nsound=auto");
    char report[8192];
    const char *console = "boot line\nrun-time error R6000 - stack overflow\r\nctrl\x01\x7f\n";
    CrashReportInfo info;
    info.kind = "guest-runtime";
    info.summary = "Guest runtime error R6000 - stack overflow";
    info.detail = "signal=0 code=0";
    info.exit_code = 255;
    int n = crash_report_format_text(report, sizeof report, &info,
                                     console, strlen(console), 1, 12345ULL);
    CHECK(n > 0);
    CHECK(strstr(report, "Version: 9.9.9-test") != NULL);
    CHECK(strstr(report, "Platform: ") != NULL);
    CHECK(strstr(report, "Kind: guest-runtime") != NULL);
    CHECK(strstr(report, "Summary: Guest runtime error R6000 - stack overflow") != NULL);
    CHECK(strstr(report, "Exit code: 255") != NULL);
    CHECK(strstr(report, "Detail: signal=0 code=0") != NULL);
    CHECK(strstr(report, "report_file=work/crash_report.txt") != NULL);
    CHECK(strstr(report, "console_capture_bytes=12345") != NULL);
    CHECK(strstr(report, "console_truncated=yes") != NULL);
    CHECK(strstr(report, "privacy=host metadata and console output only") != NULL);
    CHECK(strstr(report, "scale=fit") != NULL);
    CHECK(strstr(report, "sound=auto") != NULL);
    CHECK(strstr(report, "----- BEGIN CONSOLE OUTPUT -----") != NULL);
    CHECK(strstr(report, "----- END CONSOLE OUTPUT -----") != NULL);
    CHECK(strstr(report, "run-time error R6000 - stack overflow") != NULL);
    CHECK(strstr(report, "ctrl.") != NULL);
    CHECK(strchr(report, '\x01') == NULL && strchr(report, '\x7f') == NULL);
    CHECK(strstr(report, "R6000") != NULL);

    /* Small output buffer must still be NUL-terminated and bounded. */
    char tiny[96];
    int tn = crash_report_format_text(tiny, sizeof tiny, &info, console,
                                      strlen(console), 0, 10);
    CHECK(tn > 0 && tn < (int)sizeof tiny && tiny[tn] == '\0');

    /* GitHub URL contains encoded summary/body and stays bounded. */
    char url[2048];
    CHECK(crash_report_build_github_url(url, sizeof url, report) == 0);
    CHECK(strncmp(url, CRASH_REPORT_GITHUB_NEW_ISSUE_URL "?title=",
                  strlen(CRASH_REPORT_GITHUB_NEW_ISSUE_URL "?title=")) == 0);
    CHECK(strstr(url, "Crash%20report%3A%20Guest%20runtime%20error%20R6000") != NULL);
    CHECK(strstr(url, "&body=") != NULL);
    CHECK(strstr(url, "run-time%20error%20R6000") != NULL);
    CHECK(strlen(url) <= 1900);
    CHECK(strchr(url, '\n') == NULL && strchr(url, ' ') == NULL);
    char bigreport[6000];
    memset(bigreport, 'A', sizeof bigreport - 1);
    bigreport[sizeof bigreport - 1] = '\0';
    char smallurl[512];
    CHECK(crash_report_build_github_url(smallurl, sizeof smallurl, bigreport) == 0);
    CHECK(strlen(smallurl) < sizeof smallurl);
    CHECK(strstr(smallurl, "truncated") != NULL);
    CHECK(crash_report_build_github_url(smallurl, 32, bigreport) != 0);

    /* Injected Copy / Open GitHub actions: no auto-submit, only callbacks. */
    CrashReportHooks hooks;
    memset(&hooks, 0, sizeof hooks);
    hooks.copy = crash_test_copy;
    hooks.open_url = crash_test_open_url;
    crash_report_set_hooks(&hooks);
    g_crash_copy_calls = g_crash_open_calls = 0;
    g_crash_copy_text[0] = g_crash_open_url[0] = '\0';
    CHECK(crash_report_perform_action(CRASH_ACTION_COPY, "FULL REPORT", NULL) == 0);
    CHECK(g_crash_copy_calls == 1 && strcmp(g_crash_copy_text, "FULL REPORT") == 0);
    CHECK(g_crash_open_calls == 0);
    CHECK(crash_report_perform_action(CRASH_ACTION_OPEN_GITHUB, "FULL REPORT", "https://example.invalid/issues/new") == 0);
    CHECK(g_crash_copy_calls == 2 && strcmp(g_crash_copy_text, "FULL REPORT") == 0);
    CHECK(g_crash_open_calls == 1 &&
          strcmp(g_crash_open_url, "https://example.invalid/issues/new") == 0);

    /* handle_fatal: report file written, UI/action hooks invoked once, nested
     * re-entrant handling ignored by the recursion guard. */
    hooks.show = crash_test_show;
    crash_report_set_hooks(&hooks);
    g_crash_show_calls = 0;
    g_crash_copy_calls = g_crash_open_calls = 0;
    g_crash_nested_rc = 0;
    g_crash_show_action = CRASH_ACTION_OPEN_GITHUB;
    int rc = crash_report_handle_fatal("guest-runtime",
                                       "run-time error R6000 - stack overflow",
                                       255);
    CHECK(rc == 255);
    CHECK(g_crash_show_calls == 1);
    CHECK(g_crash_nested_rc == 77);
    CHECK(g_crash_copy_calls == 1 && strcmp(g_crash_copy_text, crash_report_last_report_text()) == 0);
    CHECK(g_crash_open_calls == 1 && strstr(g_crash_open_url, "issues/new?title=") != NULL);
    CHECK(strstr(crash_report_last_report_text(), "Kind: guest-runtime") != NULL);
    CHECK(strstr(crash_report_last_report_text(), "run-time error R6000") != NULL);
    {
        FILE *f = fopen("work/crash_report.txt", "rb");
        char buf[4096];
        size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[got] = '\0';
        CHECK(got > 0 && strstr(buf, "Lovelock crash report") != NULL);
        CHECK(strstr(buf, "Summary: run-time error R6000 - stack overflow") != NULL);
    }
    crash_report_set_hooks(NULL);

    /* Test-only fault injection selector parsing. */
    set_env("SIMEARTH_CRASH_TEST", "guest_exit:9");
    CHECK(crash_report_test_requested("guest_exit") == 1);
    CHECK(crash_report_test_requested("segv") == 0);
    set_env("SIMEARTH_CRASH_TEST", "fatal_validation");
    CHECK(crash_report_test_requested("fatal_validation") == 1);
    CHECK(crash_report_test_requested("fatal") == 0);
    set_env("SIMEARTH_CRASH_TEST", NULL);
    CHECK(crash_report_test_requested("segv") == 0);
}

static int g_tail_a, g_tail_b;
static void tail_test_b(CPU *cpu);
static void tail_test_a(CPU *cpu)
{
    g_tail_a++;
    if (g_tail_a < 5) recomp_tail_set(cpu, tail_test_b);
}
static void tail_test_b(CPU *cpu)
{
    g_tail_b++;
    if (g_tail_b < 5) recomp_tail_set(cpu, tail_test_a);
}

static void test_tail_trampoline(void)
{
    /* Mutual tail jumps must alternate in recomp_run_tail without nesting. */
    g_tail_a = g_tail_b = 0;
    g_cpu.tail_fn = NULL;
    g_cpu.tail_dispatch = 0;
    tail_test_a(&g_cpu);
    CHECK(g_cpu.tail_fn == tail_test_b);
    recomp_tail_drain(&g_cpu);
    CHECK(g_tail_a == 5 && g_tail_b == 4);
    CHECK(g_cpu.tail_fn == NULL && g_cpu.tail_dispatch == 0);

    /* Dynamic tail target queued as seg:off drains through recomp_dispatch. */
    reset_dispatch();
    recomp_tail_set_dispatch(&g_cpu, 0x1234, 0x5678);
    CHECK(g_cpu.tail_fn == NULL && g_cpu.tail_dispatch == 1);
    recomp_tail_drain(&g_cpu);
    CHECK(g_disp_count == 1 && g_disp_seg == 0x1234 && g_disp_off == 0x5678);
    CHECK(g_cpu.tail_fn == NULL && g_cpu.tail_dispatch == 0);
}

static int g_loop_calls[RUNTIME_MAIN_LOOP_HOOKS + 1];
#define LOOP_HOOK(n) static void loop_hook_##n(CPU *cpu) { (void)cpu; g_loop_calls[n]++; }
LOOP_HOOK(0) LOOP_HOOK(1) LOOP_HOOK(2) LOOP_HOOK(3) LOOP_HOOK(4)
LOOP_HOOK(5) LOOP_HOOK(6) LOOP_HOOK(7) LOOP_HOOK(8)

/* Enter the step timer as main_loop does, or as code inside a step does. */
static void enter_step_timer(int from_main_loop)
{
    mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2),
                from_main_loop ? 0x0D85 : 0x1000);
    recomp_enter("fn_1AF13");
}

/* Several views can watch the guest between steps, each on its own. */
static void test_main_loop_hooks(void)
{
    static const RuntimeMainLoopHook hook[] = {
        loop_hook_0, loop_hook_1, loop_hook_2, loop_hook_3, loop_hook_4,
        loop_hook_5, loop_hook_6, loop_hook_7, loop_hook_8 };
    const int n = RUNTIME_MAIN_LOOP_HOOKS;
    CHECK((int)(sizeof hook / sizeof hook[0]) == n + 1);
    uint16_t saved = mem_read16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2));
    memset(g_loop_calls, 0, sizeof g_loop_calls);
    CHECK(runtime_set_main_loop_hook(hook[0], 0) == 0);     /* not there: fine */
    enter_step_timer(1);
    CHECK(g_loop_calls[0] == 0);
    CHECK(runtime_set_main_loop_hook(hook[0], 1) == 0);
    CHECK(runtime_set_main_loop_hook(hook[0], 1) == 0);     /* still only once */
    CHECK(runtime_set_main_loop_hook(hook[1], 1) == 0);
    enter_step_timer(1);
    enter_step_timer(0);
    CHECK(g_loop_calls[0] == 1 && g_loop_calls[1] == 1);
    CHECK(runtime_set_main_loop_hook(hook[0], 0) == 0);     /* the other stays */
    enter_step_timer(1);
    CHECK(g_loop_calls[0] == 1 && g_loop_calls[1] == 2);
    for (int i = 0; i < n; i++) CHECK(runtime_set_main_loop_hook(hook[i], 1) == 0);
    CHECK(runtime_set_main_loop_hook(hook[n], 1) == -1);
    CHECK(runtime_set_main_loop_hook(hook[1], 1) == 0);     /* full, but known */
    enter_step_timer(1);
    CHECK(g_loop_calls[n - 1] == 1 && g_loop_calls[n] == 0 && g_loop_calls[1] == 3);
    for (int i = 0; i <= n; i++) CHECK(runtime_set_main_loop_hook(hook[i], 0) == 0);
    enter_step_timer(1);
    CHECK(g_loop_calls[n - 1] == 1 && g_loop_calls[1] == 3);
    mem_write16(&g_cpu, g_cpu.ss, (uint16_t)(g_cpu.sp + 2), saved);
}

/* INT 21h/4Ch with this exit code: did it print the lifted call trace? */
static int exit_prints_trace(uint8_t code)
{
    static char text[65536];
    size_t n = 0;
    fflush(stderr);
#ifdef _WIN32
    int old = _dup(_fileno(stderr));
#else
    int old = dup(fileno(stderr));
#endif
    if (old < 0 || !freopen("exit_trace.txt", "wb", stderr)) return -1;
    g_cpu.ax = (uint16_t)(0x4C00 | code);
    call_int(0x21);
    g_cpu.halted = 0;
    fflush(stderr);
#ifdef _WIN32
    _dup2(old, _fileno(stderr));
    _close(old);
#else
    dup2(old, fileno(stderr));
    close(old);
#endif
    if (!host_read_file("exit_trace.txt", (uint8_t *)text, sizeof text - 1, &n))
        return -1;
    text[n] = '\0';
    CHECK(strstr(text, "[DOS] terminate (4C) code=") != NULL);
    return strstr(text, "[trace] dos terminate: last ") != NULL;
}

/* A normal quit stays short; after an error the trace is there. */
static void test_exit_trace(void)
{
    CHECK(exit_prints_trace(0) == 0);
    CHECK(exit_prints_trace(5) == 1);
}

int main(void)
{
    const char *mz_path = "selftest.rom";

    if (!write_fixture_mz(mz_path)) {
        printf("FAIL cannot write %s\n", mz_path);
        return 1;
    }
    if (init_image(mz_path) != 0) {
        printf("FAIL sim_load_image(%s)\n", mz_path);
        return 1;
    }
    {
        const char *gd = getenv("RUNTIME_SELFTEST_GAME_DIR");
        sim_runtime_set_game_dir((gd && *gd) ? gd : "game");
    }
    video_init();

    test_lowmem_and_bda();
    test_dos_misc_and_vectors();
    test_interrupt_vectors_and_builtins();
    test_keymap_helpers();
    test_keyboard_irq_and_int16();
    test_dos_files();
    test_atomic_saves();
    test_save_folder();
    test_mouse_int33();
    test_help_mousewheel();
    test_host_commands();
    test_event_hooks();
    test_assists();
    test_speed_menu();
    test_guest_wheel_lists();
    test_guest_wheel_edit_zoom();
    test_window_drag();
    test_timer_ticks_and_int1a();
    test_timer_irq_catchup();
    test_pit_and_ports();
    test_int10_video_and_ports();
    test_symbol_metadata_and_copyprotect();
    test_enhancements_hook_layer();
    test_menu_es();
    test_crash_report();
    test_arithmetic_flags();
    test_memory_hook_bounds();
    test_smc_exec8();
    test_tail_trampoline();
    test_main_loop_hooks();
    test_exit_trace();

    {
        const char *game_dir = getenv("RUNTIME_SELFTEST_GAME_DIR");
        char p[512];
        uint8_t buf[64];
        size_t n = 0;
        int unchanged = 1;
        if (!game_dir) game_dir = "game";
        snprintf(p, sizeof p, "%s/GAMEDATA.DAT", game_dir);
        if (!host_read_file(p, buf, sizeof buf, &n) || n != 16 ||
            memcmp(buf, "FROMGAME-CONTENT", 16) != 0) unchanged = 0;
        snprintf(p, sizeof p, "%s/GAMEONLY.TXT", game_dir);
        if (!host_read_file(p, buf, sizeof buf, &n) || n != 18 ||
            memcmp(buf, "GAME-ONLY-SENTINEL", 18) != 0) unchanged = 0;
        snprintf(p, sizeof p, "%s/DELME.TXT", game_dir);
        if (!host_read_file(p, buf, sizeof buf, &n) || n != 20 ||
            memcmp(buf, "GAME-DELETE-SENTINEL", 20) != 0) unchanged = 0;
        snprintf(p, sizeof p, "%s/snap1.pcx", game_dir);
        if (!host_read_file(p, buf, sizeof buf, &n) || n != 19 ||
            memcmp(buf, "SNAP1-GAME-SENTINEL", 19) != 0) unchanged = 0;
        CHECK(unchanged == 1);
    }

    if (g_failures) {
        printf("runtime_selftest: %d failures / %d checks\n", g_failures, g_checks);
        return 1;
    }
    printf("runtime_selftest: ok, %d checks\n", g_checks);
    return 0;
}
