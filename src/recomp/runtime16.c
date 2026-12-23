/*
 * runtime16.c - DOS/BIOS/mouse/timer/overlay runtime for SimEarth recomp.
 *
 * First-boot implementation modelled on pcrecomp's recomp16/DinoPark hosts:
 * the lifted code calls int_handler (INTS), port_in8/out8 (hardware), and
 * overlay_load (generated far-call thunks).  Unhandled services are logged
 * through SIMEARTH_TRACE and stubbed so the boot can be driven forward.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "runtime16.h"
#include "recomp_symbols.h"
#include "enhancements.h"
#include "file_dialog.h"
#include "host/assist.h"
#include "host/export_file.h"
#include "host/event_log.h"
#include "host/map_undo.h"
#include "host/guest_assist.h"
#include "host/guest_command.h"
#include "host/guest_speed.h"
#include "host/guest_state.h"
#include "host/guest_wheel.h"
#include "host/host_path.h"
#include "host/save_backup.h"
#include "host/save_paths.h"
#include "host/pla_file.h"
#include "host/save_service.h"
#include "host/save_sync.h"
#include "host/save_txn.h"
#include "host/host_error.h"
#include "pit_timer.h"
#include "log_line.h"
#include "bda_kbd.h"
#include "bios_font.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <setjmp.h>
#include <ctype.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef __WIIU__
#include <coreinit/time.h>
#endif

#define PSP_SEG   0xFFF0   /* DOS load segment = PSP+0x10 wraps to 0 */
#define ENV_SEG   0xF000   /* environment block above video memory */
#define TOP_SEG   0xA000
#define HDR_SIZE  0x5200
#define OVL_DESC_SEG SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_SEGMENT
#define OVL_DESC_LIN ((unsigned)(OVL_DESC_SEG) * 16u)
#define OVL_TABLE_OFF SIMEARTH_SYM_OVERLAY_DESCRIPTOR_TABLE_OFFSET
#define OVL_COUNT_OFF SIMEARTH_SYM_OVERLAY_DESCRIPTOR_COUNT_OFFSET

static CPU *g_cpu;
static int g_virtual_w, g_virtual_h;
static void fh_close_all(void);
int g_sim_exit_active;
int g_sim_exit_code;
static jmp_buf *g_exit_jmp;
void sim_set_exit_jmp(jmp_buf *jb) { g_exit_jmp = jb; }
void sim_terminate(int code) {
    guest_command_close();
    g_sim_exit_code = code;
    fh_close_all();
    if (g_exit_jmp && !g_sim_exit_active) { g_sim_exit_active = 1; longjmp(*g_exit_jmp, 1); }
}

static void mouse_poll_callbacks(CPU *cpu);
static void timer_irq_poll(CPU *cpu);
static void keyboard_irq_poll(CPU *cpu, const char *source);
static void keyboard_deliver_event(CPU *cpu, uint16_t ax, const char *source);
static void bios_builtin_vector(CPU *cpu, int vec);
static void bios_builtin_service(CPU *cpu, int vec);
static int  kbd_get_blocking(CPU *cpu);
static void irq_invoke(CPU *cpu, int vec);
static void runtime_service_polls(CPU *cpu, const char *source);
static int  g_host_wheel_pending;
static void mouse_wheel_poll(CPU *cpu);
static void host_command_point(CPU *cpu);
static void host_command_menu(CPU *cpu);
static void host_command_planet(CPU *cpu, const char *fn);
static void canvas_repaint_poll(CPU *cpu, const char *fn);
#define EVENT_LOOP_FN        "fn_04CA4"
static void dialog_center_poll(CPU *cpu, const char *fn);
void int_handler(CPU *cpu, int vec);

/* ---- copy-protection answer key ----------------------------------------
 *
 * SimEarth's New/Load Planet path shows a random question from Appendix C of
 * the manual (planetary facts for Venus, Earth or Mars) and compares the
 * typed answer at 2444:1D8C (fn_261CC).  These are public astronomical
 * values; when the copy-protection routine reaches that comparison, fill its
 * input buffer with the correct answer so Continue works without manual
 * lookups (including on unmodified SIMEARTH.EXE copies).  The original
 * routine's own table leaves Earth gravity and volume blank because those
 * reference values (1) are never asked; we preserve the blank slots so the
 * question index/planet mapping stays identical. */
static const char *const g_copyprot_answers[10][3] = {
    /* Venus, Earth, Mars */
    { "224.7", "365.26", "687" },   /* one year (Earth days) */
    { "12100", "12754", "6796" },   /* diameter (km) */
    { "477", "13", "-53" },         /* average temperature (Celsius) */
    { "5.24", "5.52", "3.94" },     /* density (water=1) */
    { ".9", "", ".38" },            /* gravity */
    { "4.89", "6.04", ".642" },     /* mass (x10-21 metric tons) */
    { "177.3", "23.45", "25.19" },  /* axial tilt */
    { ".88", "", ".15" },           /* volume (Earth=1) */
    { "108.2", "149.6", "227.9" },  /* distance from Sun (Mkm) */
    { "35", "29.8", "24.1" },       /* orbital velocity (km/sec) */
};

static void copyprotect_autofill(CPU *cpu)
{
    if (!cpu || !cpu->mem) return;
    /* Only the fn_1676C -> fn_261CC call is the copy-protection comparison. */
    if (mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2)) !=
        SIMEARTH_SYM_COPYPROTECT_QUESTION_BUILDER_SEGMENT) return;
    if (mem_read16(cpu, cpu->ss, cpu->sp) != 0xFFFF) return;
    uint16_t bp = cpu->bp;
    unsigned q = mem_read16(cpu, cpu->ss, (uint16_t)(bp - 6));
    unsigned p = mem_read16(cpu, cpu->ss, (uint16_t)(bp - 4));
    if (q >= 10 || p >= 3) return;
    const char *ans = g_copyprot_answers[q][p];
    if (!ans || !*ans) return;
    uint16_t buf_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    uint16_t buf_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6));
    size_t len = strlen(ans);
    for (size_t i = 0; i < len; i++)
        mem_write8(cpu, buf_seg, (uint16_t)(buf_off + i), (uint8_t)ans[i]);
    mem_write8(cpu, buf_seg, (uint16_t)(buf_off + len), 0);
    trace_log("[COPYPROT] q=%u p=%u -> auto-answer '%s'\n", q, p, ans);
}

/* Loop back-edge interrupt poll.  lift16 emits RECOMP_TICK(cpu) on every
 * backward branch; when the build defines RECOMP_IRQ it calls recomp_tick()
 * after this many loop iterations.  Re-arming here (rather than in the header)
 * keeps the generated-code cost a single decrement/test while letting a guest
 * spin-wait inside one lifted function still receive timer/keyboard IRQs and
 * pump the interactive window message queue. */
#define RECOMP_TICK_BUDGET 8192
int g_recomp_tick_budget = RECOMP_TICK_BUDGET;
static unsigned long g_tick_polls;
static int g_poll_in_progress;
static unsigned long long g_vclock_ns;
static unsigned g_vclock_step, g_vclock_loop_step;
static int g_in_irq_dispatch;
static uint16_t g_guest_sp_min = 0xFFFFu;
#define GUEST_MAIN_STACK_SEG 0x5169u
/* Main-stack SP lives between the _chkstk floor DGROUP:B652 (~0xD340) and
 * the relocated top (~0xE63E).  Guest interrupt/callback handlers switch to
 * private DGROUP alternate stacks at 0xB272 (sound), 0x95B2 (timer) and
 * 0x92B2 (mouse), all below 0xC000; only samples at/above this threshold
 * count toward the main-stack high-water mark. */
#define GUEST_MAIN_STACK_SAMPLE_MIN 0xC000u

/* Track the lowest main guest SP observed on the relocated DGROUP stack
 * segment.  This makes stack headroom visible in the runtime report and
 * lets tests assert bounded stack use. */
static void note_guest_sp(const CPU *cpu)
{
    if (g_in_irq_dispatch > 0) return;
    if (!cpu || cpu->ss != GUEST_MAIN_STACK_SEG) return;
    if (cpu->sp < GUEST_MAIN_STACK_SAMPLE_MIN) return;
    if (cpu->sp < g_guest_sp_min) g_guest_sp_min = cpu->sp;
}

static int tick_budget(void)
{
    static int cached;
    if (!cached) {
        const char *s = getenv("SIMEARTH_TICK_BUDGET");
        int v = s ? atoi(s) : RECOMP_TICK_BUDGET;
        if (v < 1) v = 1;
        if (v > 100000000) v = 100000000;
        cached = v;
    }
    return cached;
}

#ifndef SIMEARTH_SELFTEST
unsigned long long host_us(void);

/* Rate limiter for the non-blocking INT16 AH=01/11 key check: guest wait
 * loops (splash/title key wait fn_1AF6E -> fn_1A28C, main-loop event poll
 * fn_04CA4) spin on it at MHz, saturating a host core. Sleeping the
 * remainder of a 1ms interval after computing the result caps such loops at
 * ~1kHz; the result stays as-of call time and the next poll >=1ms later is
 * fresh, so latency cost is <=1 chunk. Gated by an empty-result streak
 * (IDLE_KBD_STREAK consecutive ZF=1 checks, reset on key-found or on any
 * fn_1AF13 due = simulation-step boundary) so polls inside a sim step
 * (~dozens per step) never sleep and step pacing is untouched, while pure
 * wait loops streak out in microseconds and then sleep per poll. */
#define IDLE_KBD_STREAK 128
static unsigned long long g_idle_last_check_us;
static int g_idle_kbd_streak;

static void idle_rate_sleep(CPU *cpu);

/* Idle-sleep chunk for the fn_1AF13 wait hook (idle_wait_throttle below):
 * DOS-era guest loops (the main sim loop fn_0D850 waiting via fn_1AF13,
 * splash/menu modal loops) spin-wait on the guest timer, so an unthrottled
 * lifted loop saturates a host core (measured ~98% of one core at idle).
 * Sleeping at the wait itself (only when the timer says "not due yet")
 * throttles idle waits without slowing compute-heavy guest paths, which
 * never sit in fn_1AF13. SIMEARTH_IDLE_SLEEP_MS sets the chunk in ms
 * (default 1; 0 disables). Compiled out of selftests, whose fake clock must
 * not gate on real sleeps. NOTE: do not move this sleep into recomp_tick —
 * capping back-edge polls slows legitimate compute (planet generation,
 * simulation steps, sound-driver init under SIMEARTH_TICK_BUDGET=1). */
static int idle_sleep_ms(void)
{
    static int cached = -1;
    if (cached < 0) {
        const char *s = getenv("SIMEARTH_IDLE_SLEEP_MS");
        int v = s ? atoi(s) : 1;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        cached = v;
    }
    return cached;
}

static void idle_rate_sleep(CPU *cpu)
{
    int ms = idle_sleep_ms();
    if (ms <= 0) return;
    unsigned long long now = host_us();
    unsigned long long interval = (unsigned long long)ms * 1000ULL;
    if (g_idle_last_check_us && now > g_idle_last_check_us &&
        now - g_idle_last_check_us < interval) {
        unsigned long long rem = interval - (now - g_idle_last_check_us);
        platform_sleep_ms((unsigned)((rem + 999ULL) / 1000ULL));
        /* Service queued IRQs via the tick poll (the back-edge poll the
         * spin iterations we replaced would have run), so keys arriving
         * during the sleep are delivered from the tick path and the guest
         * timer advances while we slept. Safe here: the INT16 impl already
         * polls keyboard IRQs inline just above, and recomp_tick no-ops
         * while a service poll/IRQ dispatch is in progress. */
        if (cpu && !cpu->halted) recomp_tick(cpu);
        now = host_us();
    }
    g_idle_last_check_us = now;
}
#endif

void recomp_tick(CPU *cpu)
{
    g_recomp_tick_budget = tick_budget();
    g_vclock_ns += g_vclock_loop_step;
    if (!cpu) cpu = g_cpu;
    if (!cpu || cpu->halted) return;
    note_guest_sp(cpu);
    if (g_poll_in_progress || g_in_irq_dispatch) return;
    g_tick_polls++;
    runtime_service_polls(cpu, "tick");
}

static void runtime_service_polls(CPU *cpu, const char *source)
{
    if (!cpu || cpu->halted || g_poll_in_progress || g_in_irq_dispatch) return;
    g_poll_in_progress = 1;
    platform_ui_poll(cpu);
    if (!cpu->halted) timer_irq_poll(cpu);
    if (!cpu->halted) mouse_poll_callbacks(cpu);
    if (!cpu->halted) keyboard_irq_poll(cpu, source);
    g_poll_in_progress = 0;
}

#ifdef RECOMP_TRACE
#define TRACE_RING 4096
static const char *g_fn_ring[TRACE_RING];
static unsigned g_fn_pos;

/* ---- Ultra Fast / Uncapped speed options ------------------------------
 *
 * The original Speed menu has four modes (Fast=0, Moderate=1, Slow=2,
 * Pause=3) in DGROUP:0D32 and a delay table at DGROUP:1C72.  Add "Uncapped"
 * and "Ultra Fast" items at the top of the Speed menu so speed options are
 * always displayed fastest first (Uncapped, Ultra Fast, Fast, Moderate,
 * Slow, Pause, followed by the original separator/Relative/Absolute rows)
 * by pointing the loaded Speed submenu at a relocated pointer table in
 * unused high conventional memory.  The menu command dispatcher derives
 * command ids from the menu/item index, so the new top items are commands
 * 0x50 (Uncapped) and 0x51 (Ultra Fast) and the original Speed/date commands
 * shift down by two; those commands are translated back at dispatch entry
 * (Uncapped/Ultra Fast perform their host action and then become the
 * original separator no-op command 0x54).  Existing updates still refresh
 * Fast..Pause through fn_0CDC8; we mirror the check marks for the new items
 * and translate the original item-index commands to their shifted rows when
 * fn_0CDC8 writes a mark.
 *
 * Speed code 4 (Ultra Fast) runs the main-loop delay at 1.5 raw timer ticks
 * per simulation step (twice Fast's 3 ticks) by alternating 1/2-tick gaps
 * in fn_1AF13 when called from the main loop (fn_0D850).  Speed code 5
 * (Uncapped) makes fn_1AF13 always due for main-loop calls, so the game
 * loop runs as fast as the host allows (single-threaded; the idle-throttle
 * sleeps are bypassed in this mode — see idle_wait_throttle and the INT16
 * streak cap in bios_int16_impl). */
#define ULTRA_DGROUP_SEG        0x5169u
#define ULTRA_MENU_ROOT_PTR_OFF 0xA394u
#define ULTRA_SPEED_CODE_OFF    0x0D32u
#define ULTRA_PAUSED_FLAG_OFF   0x0D23u
#define ULTRA_SCRATCH_SEG       0xE000u
#define ULTRA_TABLE_OFF         0x0000u
#define ULTRA_STRING_OFF        0x0040u
#define UNCAPPED_STRING_OFF     0x0050u
#define ULTRA_SPEED_CODE        4u
#define UNCAPPED_SPEED_CODE     5u
#define ULTRA_MENU_ITEM_INDEX   1u   /* Ultra Fast is item index 1 (below Uncapped) */
#define UNCAPPED_COMMAND_ID     0x50u /* new item index 0 */
#define ULTRA_COMMAND_ID        0x51u /* new item index 1 */
#define ULTRA_NOOP_COMMAND_ID   0x54u /* original separator command is no-op */
#define ULTRA_SHIFTED_CMD_FIRST 0x52u /* new Fast (orig 0x50) .. Absolute */
#define ULTRA_SHIFTED_CMD_LAST  0x58u
#define ULTRA_MAIN_LOOP_SEG     0x0D85u
#define ULTRA_GAME_TIMER_SEG    0x1692u

static int g_ultra_menu_patched;
static int g_ultra_parity;

static uint32_t ultra_menu_root_linear(CPU *cpu)
{
    uint16_t off = mem_read16(cpu, ULTRA_DGROUP_SEG, ULTRA_MENU_ROOT_PTR_OFF);
    uint16_t seg = mem_read16(cpu, ULTRA_DGROUP_SEG,
                              (uint16_t)(ULTRA_MENU_ROOT_PTR_OFF + 2));
    if (!seg && !off) return 0;
    uint32_t lin = ((uint32_t)seg << 4) + off;
    if (lin + 0x20u > MEM_SIZE) return 0;
    return lin;
}

static void ultra_menu_refresh_checkmarks(CPU *cpu)
{
    if (!cpu || !g_ultra_menu_patched) return;
    /* Items are ordered fastest first: item 0 is Uncapped (speed code 5),
     * item 1 is Ultra Fast (speed code 4), items 2..5 are the original
     * Fast(0)/Moderate(1)/Slow(2)/Pause(3). */
    static const unsigned item_speed[6] = {
        UNCAPPED_SPEED_CODE, ULTRA_SPEED_CODE, 0u, 1u, 2u, 3u
    };
    unsigned speed = mem_read16(cpu, ULTRA_DGROUP_SEG, ULTRA_SPEED_CODE_OFF);
    for (unsigned i = 0; i < 6; i++) {
        uint16_t off = mem_read16(cpu, ULTRA_SCRATCH_SEG,
                                  (uint16_t)(ULTRA_TABLE_OFF + i * 4u));
        uint16_t seg = mem_read16(cpu, ULTRA_SCRATCH_SEG,
                                  (uint16_t)(ULTRA_TABLE_OFF + i * 4u + 2));
        if (!seg && !off) continue;
        uint8_t ch = (speed == item_speed[i]) ? 0x10 : 0x20;
        mem_write8(cpu, seg, off, ch);
    }
}

/* menu_key_table holds raw Speed commands for the digits: 0 Pause, 1 Slow,
 * 2 Moderate, 3 Fast.  They move down two rows with the menu.  Entries are
 * recognized by key and original target, so doing this again is harmless. */
static void ultra_patch_digit_keys(CPU *cpu)
{
    uint16_t at = SIMEARTH_SYM_MENU_KEY_TABLE_OFFSET;
    for (unsigned i = 0; i < SIMEARTH_SYM_MENU_KEY_TABLE_SIZE / 4u; i++, at += 4) {
        uint16_t key = mem_read16(cpu, ULTRA_DGROUP_SEG, at);
        uint16_t target = mem_read16(cpu, ULTRA_DGROUP_SEG, (uint16_t)(at + 2u));
        if (!key) break;
        if (key >= '0' && key <= '3' && target == 0xFD53u - (key - '0'))
            mem_write16(cpu, ULTRA_DGROUP_SEG, (uint16_t)(at + 2u),
                        (uint16_t)(target + 2u));
    }
}

static void ultra_patch_menu(CPU *cpu)
{
    if (!cpu || !cpu->mem) return;
    uint32_t root = ultra_menu_root_linear(cpu);
    if (!root) return;
    if (g_ultra_menu_patched) {
        uint16_t toff = (uint16_t)(cpu->mem[root + 0x18u] |
                                   (cpu->mem[root + 0x19u] << 8));
        uint16_t tseg = (uint16_t)(cpu->mem[root + 0x1Au] |
                                   (cpu->mem[root + 0x1Bu] << 8));
        if (toff == ULTRA_TABLE_OFF && tseg == ULTRA_SCRATCH_SEG) return;
    }
    /* root[6] is the Speed submenu far pointer (root[0] is titles). */
    uint16_t old_off = (uint16_t)(cpu->mem[root + 0x18u] |
                                  (cpu->mem[root + 0x19u] << 8));
    uint16_t old_seg = (uint16_t)(cpu->mem[root + 0x1Au] |
                                  (cpu->mem[root + 0x1Bu] << 8));
    uint32_t old_lin = ((uint32_t)old_seg << 4) + old_off;
    if ((!old_seg && !old_off) || old_lin + 0x20u > MEM_SIZE) return;

    /* New Speed item strings (leading space matches the other unchecked
     * item strings; check marks overwrite byte 0 with 0x10/0x20). */
    static const char ultra_label[] = " Ultra Fast";
    for (unsigned i = 0; i < sizeof ultra_label; i++)
        mem_write8(cpu, ULTRA_SCRATCH_SEG,
                   (uint16_t)(ULTRA_STRING_OFF + i), (uint8_t)ultra_label[i]);
    static const char uncapped_label[] = " Uncapped";
    for (unsigned i = 0; i < sizeof uncapped_label; i++)
        mem_write8(cpu, ULTRA_SCRATCH_SEG,
                   (uint16_t)(UNCAPPED_STRING_OFF + i),
                   (uint8_t)uncapped_label[i]);

    /* Build the relocated submenu pointer table with the fastest option
     * first: new Uncapped, new Ultra Fast, original Fast..Pause, original
     * separator/Relative/Absolute, terminator. */
    for (unsigned dst_index = 0; dst_index < 9; dst_index++) {
        uint16_t poff = 0, pseg = 0;
        if (dst_index == 0) {
            poff = UNCAPPED_STRING_OFF;
            pseg = ULTRA_SCRATCH_SEG;
        } else if (dst_index == 1) {
            poff = ULTRA_STRING_OFF;
            pseg = ULTRA_SCRATCH_SEG;
        } else {
            unsigned src = dst_index - 2; /* 0 Fast .. 6 Absolute */
            poff = mem_read16(cpu, old_seg, (uint16_t)(old_off + src * 4u));
            pseg = mem_read16(cpu, old_seg,
                              (uint16_t)(old_off + src * 4u + 2u));
        }
        mem_write16(cpu, ULTRA_SCRATCH_SEG,
                    (uint16_t)(ULTRA_TABLE_OFF + dst_index * 4u), poff);
        mem_write16(cpu, ULTRA_SCRATCH_SEG,
                    (uint16_t)(ULTRA_TABLE_OFF + dst_index * 4u + 2u), pseg);
    }
    mem_write16(cpu, ULTRA_SCRATCH_SEG,
                (uint16_t)(ULTRA_TABLE_OFF + 9u * 4u), 0);
    mem_write16(cpu, ULTRA_SCRATCH_SEG,
                (uint16_t)(ULTRA_TABLE_OFF + 9u * 4u + 2u), 0);
    /* root[6] now points at the rebuilt Speed submenu table. */
    cpu->mem[root + 0x18u] = (uint8_t)(ULTRA_TABLE_OFF & 0xFFu);
    cpu->mem[root + 0x19u] = (uint8_t)(ULTRA_TABLE_OFF >> 8);
    cpu->mem[root + 0x1Au] = (uint8_t)(ULTRA_SCRATCH_SEG & 0xFFu);
    cpu->mem[root + 0x1Bu] = (uint8_t)(ULTRA_SCRATCH_SEG >> 8);
    g_ultra_menu_patched = 1;
    ultra_patch_digit_keys(cpu);
    ultra_menu_refresh_checkmarks(cpu);
    if (trace_enabled()) trace_log("[HOST] speed menu: Uncapped+Ultra Fast added\n");
}

static int ultra_guest_enter(CPU *cpu, const char *fn)
{
    if (!cpu || !fn) return 0;
    if (!strcmp(fn, "fn_0BA90") || !strcmp(fn, "fn_0BBB5") ||
        !strcmp(fn, "fn_0CDC8") || !strcmp(fn, "fn_0C867"))
        ultra_patch_menu(cpu);
    if (!strcmp(fn, "fn_0BBB5")) {
        if (!g_ultra_menu_patched) return 0;
        uint16_t ev_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
        uint16_t ev_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6));
        uint8_t cmd = mem_read8(cpu, ev_seg, (uint16_t)(ev_off + 0x0C));
        if (cmd == UNCAPPED_COMMAND_ID) {
            mem_write16(cpu, ULTRA_DGROUP_SEG, ULTRA_PAUSED_FLAG_OFF, 0);
            mem_write16(cpu, ULTRA_DGROUP_SEG, ULTRA_SPEED_CODE_OFF,
                        UNCAPPED_SPEED_CODE);
            g_ultra_parity = 0;
            ultra_menu_refresh_checkmarks(cpu);
            /* Separator no-op arm, as for Ultra Fast below. */
            mem_write8(cpu, ev_seg, (uint16_t)(ev_off + 0x0C),
                       (uint8_t)ULTRA_NOOP_COMMAND_ID);
            if (trace_enabled()) trace_log("[HOST] speed=uncapped\n");
        } else if (cmd == ULTRA_COMMAND_ID) {
            mem_write16(cpu, ULTRA_DGROUP_SEG, ULTRA_PAUSED_FLAG_OFF, 0);
            mem_write16(cpu, ULTRA_DGROUP_SEG, ULTRA_SPEED_CODE_OFF,
                        ULTRA_SPEED_CODE);
            g_ultra_parity = 0;
            ultra_menu_refresh_checkmarks(cpu);
            /* Let the dispatcher run the original separator no-op arm
             * instead of the original Fast handler now occupying 0x50. */
            mem_write8(cpu, ev_seg, (uint16_t)(ev_off + 0x0C),
                       (uint8_t)ULTRA_NOOP_COMMAND_ID);
            if (trace_enabled()) trace_log("[HOST] speed=ultra-fast\n");
        } else if (cmd >= ULTRA_SHIFTED_CMD_FIRST &&
                   cmd <= ULTRA_SHIFTED_CMD_LAST) {
            /* New Fast..Absolute (0x52..0x58) map back to the original
             * handler commands Fast..Absolute (0x50..0x56). */
            mem_write8(cpu, ev_seg, (uint16_t)(ev_off + 0x0C),
                       (uint8_t)(cmd - 2u));
        }
        return 0;
    }
    if (!strcmp(fn, "fn_0CDC8")) {
        if (!g_ultra_menu_patched) return 0;
        uint16_t cmd = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
        if (cmd >= 0x50u && cmd <= 0x53u) {
            ultra_menu_refresh_checkmarks(cpu);
            /* Original Speed mark loop targets item indices 0..3
             * (Fast..Pause); with Uncapped/Ultra Fast at indices 0/1 those
             * are our shifted items 2..5. */
            mem_write16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4),
                        (uint16_t)(cmd + 2u));
        }
        return 0;
    }
    if (!strcmp(fn, "fn_0C867")) {
        if (!g_ultra_menu_patched) return 0;
        uint16_t cmd = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
        /* Original Relative/Absolute mark calls use 0x55/0x56; in the
         * patched table those items are index 7/8 (commands 0x57/0x58). */
        if (cmd == 0x55u || cmd == 0x56u)
            mem_write16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4),
                        (uint16_t)(cmd + 2u));
        return 0;
    }
    if (!strcmp(fn, "fn_1AF13")) {
        if (!g_ultra_menu_patched) return 0;
        unsigned speed = mem_read16(cpu, ULTRA_DGROUP_SEG,
                                     ULTRA_SPEED_CODE_OFF);
        if (speed != ULTRA_SPEED_CODE && speed != UNCAPPED_SPEED_CODE)
            return 0;
        uint16_t ret_ip = mem_read16(cpu, cpu->ss, cpu->sp);
        uint16_t ret_cs = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2));
        if (ret_ip != 0xFFFF || ret_cs != ULTRA_MAIN_LOOP_SEG) return 0;
        uint16_t ptr_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
        uint16_t ptr_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6));
        uint32_t cur = mem_read16(cpu, ULTRA_GAME_TIMER_SEG, 0x0127u) |
                       ((uint32_t)mem_read16(cpu, ULTRA_GAME_TIMER_SEG,
                                             0x0129u) << 16);
        uint32_t saved = mem_read16(cpu, ptr_seg, ptr_off) |
                         ((uint32_t)mem_read16(cpu, ptr_seg,
                                               (uint16_t)(ptr_off + 2u)) << 16);
        if (speed == UNCAPPED_SPEED_CODE) {
            /* Uncapped: always due (store cur like the body's due path), so
             * the main loop steps every iteration at host speed. */
            mem_write16(cpu, ptr_seg, ptr_off, (uint16_t)(cur & 0xFFFFu));
            mem_write16(cpu, ptr_seg, (uint16_t)(ptr_off + 2u),
                        (uint16_t)(cur >> 16));
            cpu->ax = 1u;
            cpu->sp = (uint16_t)(cpu->sp + 4u);   /* pop far return address */
            return 1;                              /* skip lifted body */
        }
        /* Alternate 2/1 raw ticks after the first immediate step: average
         * 1.5 ticks/step = twice as many steps as Fast's 3-tick delay. */
        uint32_t need = g_ultra_parity ? 2u : 1u;
        int hit = (uint32_t)(cur - saved) >= need;
        if (hit) {
            mem_write16(cpu, ptr_seg, ptr_off, (uint16_t)(cur & 0xFFFFu));
            mem_write16(cpu, ptr_seg, (uint16_t)(ptr_off + 2u),
                        (uint16_t)(cur >> 16));
            g_ultra_parity ^= 1;
        }
        cpu->ax = hit ? 1u : 0u;
        cpu->sp = (uint16_t)(cpu->sp + 4u);   /* pop far return address */
        return 1;                              /* skip lifted body */
    }
    return 0;
}

/* The number fn_0BBB5 expects for a guest_command.h command: the Speed rows
 * are shifted once the host's own rows are in the menu. */
static uint8_t speed_menu_number(CPU *cpu, unsigned command)
{
    ultra_patch_menu(cpu);
    if (command == GUEST_CMD_SPEED_UNCAPPED) return UNCAPPED_COMMAND_ID;
    if (command == GUEST_CMD_SPEED_ULTRA_FAST) return ULTRA_COMMAND_ID;
    if (g_ultra_menu_patched && command >= GUEST_CMD_SPEED_FAST &&
        command <= GUEST_CMD_ABSOLUTE_DATE)
        return (uint8_t)(command + 2u);
    return (uint8_t)command;
}

/* The speed a menu number selects, or -1. */
static int speed_menu_mode(CPU *cpu, uint8_t number)
{
    ultra_patch_menu(cpu);
    if (g_ultra_menu_patched) {
        if (number == UNCAPPED_COMMAND_ID) return UNCAPPED_SPEED_CODE;
        if (number == ULTRA_COMMAND_ID) return ULTRA_SPEED_CODE;
        number = (uint8_t)(number - 2u);
    }
    return number >= GUEST_CMD_SPEED_FAST && number <= GUEST_CMD_SPEED_PAUSE
               ? number - GUEST_CMD_SPEED_FAST : -1;
}

static void menu_click_sticky_begin(CPU *cpu);

/* ---- Live window dragging ----------------------------------------------
 *
 * The guest window manager moves windows with a modal loop, fn_1D564
 * (1D56:0004), that only XORs an outline (fn_1C858) while the button is held;
 * its caller fn_1DBB2 then commits the move once through fn_1BE62.  Keep that
 * loop, its snapping/limits and the commit, but show the real window:
 *
 *   fn_1D564 entry  capture the window's pixels, then have the guest repaint
 *                   what is behind it (the clip/redraw sequence its own
 *                   close-window path fn_1B9B4 uses) and capture that too
 *   fn_1C858        instead of XORing an outline, composite the window image
 *                   over the backdrop at the requested position
 *   fn_0D80E        first call after the loop: end the drag and hold host
 *                   presentation until fn_1BE62 has repainted
 *
 * The window records, z-order and drag delta seen by the guest are the same as
 * with the outline.  Resizing (loop argument 4 nonzero) still uses the outline
 * because its contents have no pixels to show until the guest lays them out.
 * SIMEARTH_WINDOW_DRAG=outline restores the original outline. */
#define DRAG_DGROUP_SEG      0x5169u
#define DRAG_WINDOW_SEG_PTR  0xC88Au
#define DRAG_STACK_SEG_PTR   0xC8A0u
#define DRAG_STACK_OFF       0x992Cu
#define DRAG_STACK_END       0x8000u
#define DRAG_MAX_WINDOWS     31
#define DRAG_CURSOR_SHOWN    0x8571u
#define DRAG_LINE_HEIGHT     0x7FD4u
#define DRAG_HOLD_MAX_MS     500u

static struct {
    int active;
    int sw, sh;              /* screen size */
    int w, h;                /* window size */
    int x, y;                /* where the image is currently composited */
    int cursor;              /* guest cursor was visible at drag start */
    uint8_t *window;         /* w * h colour indices */
    uint8_t *backdrop;       /* sw * sh, without the window */
    uint8_t *screen;         /* sw * sh, what the framebuffer now holds */
} g_drag;
static int g_drag_present_hold;
static int g_drag_commit_pending;
static unsigned long g_drag_hold_ms;

static void drag_hold_present(int on)
{
    g_drag_present_hold = on;
    g_drag_hold_ms = host_ms();
}

int runtime_present_held(void)
{
    /* Bounded so an unexpected guest path can never freeze the display. */
    if (g_drag_present_hold && host_ms() - g_drag_hold_ms > DRAG_HOLD_MAX_MS)
        g_drag_present_hold = 0;
    return g_drag_present_hold;
}

static int window_drag_live(void)
{
    static int live = -1;
    if (live < 0) {
        const char *e = getenv("SIMEARTH_WINDOW_DRAG");
        live = !(e && !strcmp(e, "outline"));
    }
    return live;
}

/* Call a guest far-cdecl UI routine; args are in C order. */
static void drag_call(CPU *cpu, uint16_t seg, uint16_t off,
                      int nargs, const uint16_t *args)
{
    CPU saved = *cpu;
    cpu->ds = DRAG_DGROUP_SEG;
    cpu->flags &= ~FLAG_DF;
    while (nargs > 0) push16(cpu, args[--nargs]);
    push16(cpu, seg);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
}

static void drag_call0(CPU *cpu, uint16_t seg, uint16_t off)
{
    drag_call(cpu, seg, off, 0, NULL);
}

static void drag_call1(CPU *cpu, uint16_t seg, uint16_t off, uint16_t arg)
{
    drag_call(cpu, seg, off, 1, &arg);
}

/* Call a routine whose first argument is a far pointer to a rectangle, placed
 * below the live guest stack for the duration of the call. */
static void drag_call_rect(CPU *cpu, uint16_t seg, uint16_t off,
                           const int r[4], int extra, uint16_t arg)
{
    uint16_t sp = cpu->sp;
    cpu->sp = (uint16_t)(sp - 8u);
    for (int i = 0; i < 4; i++)
        mem_write16(cpu, cpu->ss, (uint16_t)(cpu->sp + i * 2), (uint16_t)r[i]);
    uint16_t args[3] = { cpu->sp, cpu->ss, arg };
    drag_call(cpu, seg, off, extra ? 3 : 2, args);
    cpu->sp = sp;
}

static uint16_t drag_window_word(CPU *cpu, uint16_t id, unsigned off)
{
    return mem_read16(cpu, mem_read16(cpu, DRAG_DGROUP_SEG, DRAG_WINDOW_SEG_PTR),
                      (uint16_t)(0x0800u + id * 0x1Du + off));
}

static void drag_window_rect(CPU *cpu, uint16_t id, int r[4])
{
    for (unsigned i = 0; i < 4; i++)
        r[i] = (int16_t)drag_window_word(cpu, id, 5u + i * 2u);
}

/* Undraw the guest's software cursor so it is neither captured nor painted
 * over; drag_cursor_show() puts it back if it was visible at drag start. */
static void drag_cursor_hide(CPU *cpu)
{
    if ((int8_t)mem_read8(cpu, DRAG_DGROUP_SEG, DRAG_CURSOR_SHOWN) > 0)
        drag_call0(cpu, 0x1692u, 0x02A5u);           /* fn_16BC5 */
}

static void drag_cursor_show(CPU *cpu)
{
    if (g_drag.cursor)
        drag_call0(cpu, 0x1692u, 0x01E8u);           /* fn_16B08 */
}

/* Repaint everything the top window (id, rectangle r) hides.  Same steps as
 * the guest's close path, except the window goes straight back on top. */
static void drag_paint_behind(CPU *cpu, uint16_t id, const int r[4])
{
    uint16_t zseg = mem_read16(cpu, DRAG_DGROUP_SEG, DRAG_STACK_SEG_PTR);
    uint16_t others[DRAG_MAX_WINDOWS];
    int n = 0;
    int clip[4] = { r[0], r[1], r[2] - 1, r[3] - 1 };
    while (n < DRAG_MAX_WINDOWS - 1) {
        uint16_t o = mem_read16(cpu, zseg, (uint16_t)(DRAG_STACK_OFF + 2 + n * 2));
        if (o == DRAG_STACK_END) break;
        others[n++] = o;
    }

    drag_call0(cpu, 0x1D56u, 0x032Cu);               /* drop hover highlight */
    drag_call0(cpu, 0x194Bu, 0x0C6Du);               /* push clip state */

    /* Desktop and menu bar, clipped to the part no other window covers. */
    drag_call0(cpu, 0x194Bu, 0x03ADu);               /* full-screen clip */
    drag_call_rect(cpu, 0x194Bu, 0x077Bu, clip, 0, 0); /* intersect */
    for (int i = 0; i < n; i++) {
        int o[4];
        drag_window_rect(cpu, others[i], o);
        o[2]--; o[3]--;
        drag_call_rect(cpu, 0x194Bu, 0x08C8u, o, 0, 0); /* subtract */
    }
    drag_call0(cpu, 0x0BA9u, 0x131Cu);

    /* Unlink the window so the others' visible regions include its area, then
     * list it first again: redraw callbacks compare against the active id. */
    drag_call1(cpu, 0x194Bu, 0x0289u, id);
    mem_write16(cpu, zseg, DRAG_STACK_OFF, id);
    for (int i = 0; i < n; i++)
        mem_write16(cpu, zseg, (uint16_t)(DRAG_STACK_OFF + 2 + i * 2), others[i]);
    mem_write16(cpu, zseg, (uint16_t)(DRAG_STACK_OFF + 2 + n * 2), DRAG_STACK_END);
    for (int i = 0; i < n; i++) {
        drag_call1(cpu, 0x194Bu, 0x02F2u, others[i]);    /* window clip */
        drag_call_rect(cpu, 0x194Bu, 0x077Bu, clip, 0, 0);
        drag_call1(cpu, 0x1B26u, 0x048Eu, others[i]);    /* redraw */
    }
    drag_call1(cpu, 0x194Bu, 0x0219u, id);           /* raise, rebuild regions */
    drag_call0(cpu, 0x194Bu, 0x0C76u);               /* pop clip state */
}

static void drag_free(void)
{
    free(g_drag.window);
    free(g_drag.backdrop);
    free(g_drag.screen);
    memset(&g_drag, 0, sizeof g_drag);
}

static void drag_composite(CPU *cpu, int x, int y)
{
    int x0 = x < g_drag.x ? x : g_drag.x, x1 = (x > g_drag.x ? x : g_drag.x) + g_drag.w;
    int y0 = y < g_drag.y ? y : g_drag.y, y1 = (y > g_drag.y ? y : g_drag.y) + g_drag.h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_drag.sw) x1 = g_drag.sw;
    if (y1 > g_drag.sh) y1 = g_drag.sh;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            size_t k = (size_t)py * (size_t)g_drag.sw + (size_t)px;
            int wx = px - x, wy = py - y;
            uint8_t v = (wx >= 0 && wy >= 0 && wx < g_drag.w && wy < g_drag.h)
                ? g_drag.window[(size_t)wy * (size_t)g_drag.w + (size_t)wx]
                : g_drag.backdrop[k];
            if (v == g_drag.screen[k]) continue;
            g_drag.screen[k] = v;
            video_write_index(cpu, px, py, v);
        }
    }
    g_drag.x = x;
    g_drag.y = y;
}

/* Copy the window's pixels.  Anything beyond the screen edge repeats the
 * nearest visible pixel (only possible for windows larger than the screen). */
static void drag_capture_window(CPU *cpu, int x, int y)
{
    drag_cursor_hide(cpu);
    video_read_indices(cpu, g_drag.screen);
    for (int wy = 0; wy < g_drag.h; wy++) {
        for (int wx = 0; wx < g_drag.w; wx++) {
            int sx = x + wx, sy = y + wy;
            sx = sx < 0 ? 0 : sx >= g_drag.sw ? g_drag.sw - 1 : sx;
            sy = sy < 0 ? 0 : sy >= g_drag.sh ? g_drag.sh - 1 : sy;
            g_drag.window[(size_t)wy * (size_t)g_drag.w + (size_t)wx] =
                g_drag.screen[(size_t)sy * (size_t)g_drag.sw + (size_t)sx];
        }
    }
}

static void window_drag_begin(CPU *cpu)
{
    uint16_t sp = cpu->sp, ss = cpu->ss;
    uint16_t rect_off = mem_read16(cpu, ss, (uint16_t)(sp + 4u));
    uint16_t rect_seg = mem_read16(cpu, ss, (uint16_t)(sp + 6u));
    uint16_t id = mem_read16(cpu, mem_read16(cpu, DRAG_DGROUP_SEG, DRAG_STACK_SEG_PTR),
                             DRAG_STACK_OFF);
    int r[4], rec[4];
    drag_free();
    if (mem_read16(cpu, ss, (uint16_t)(sp + 0x0Cu)) != 0) return; /* resize */
    if (id > DRAG_MAX_WINDOWS + 3) return;
    drag_window_rect(cpu, id, rec);
    for (int i = 0; i < 4; i++) {
        r[i] = (int16_t)mem_read16(cpu, rect_seg, (uint16_t)(rect_off + i * 2));
        if (r[i] != rec[i]) return;                  /* not the active window */
    }
    video_get_size(&g_drag.sw, &g_drag.sh);
    g_drag.w = r[2] - r[0];
    g_drag.h = r[3] - r[1];
    if (g_drag.w <= 0 || g_drag.h <= 0 || g_drag.w > 2048 || g_drag.h > 2048)
        return;
    size_t screen = (size_t)g_drag.sw * (size_t)g_drag.sh;
    g_drag.window = (uint8_t *)malloc((size_t)g_drag.w * (size_t)g_drag.h);
    g_drag.backdrop = (uint8_t *)malloc(screen);
    g_drag.screen = (uint8_t *)malloc(screen);
    if (!g_drag.window || !g_drag.backdrop || !g_drag.screen) {
        drag_free();                                 /* keep the outline */
        return;
    }
    g_drag.cursor =
        (int8_t)mem_read8(cpu, DRAG_DGROUP_SEG, DRAG_CURSOR_SHOWN) > 0;
    unsigned long t0 = host_ms();
    drag_hold_present(1);

    /* A window left partly off screen has no pixels there to capture, so let
     * the guest draw it fully on screen first, in steps that keep its 8x2
     * dither phase, and then put it back. */
    int top = (int8_t)mem_read8(cpu, DRAG_DGROUP_SEG, DRAG_LINE_HEIGHT) * 3 / 2;
    int dx = 0, dy = 0;
    if (r[2] > g_drag.sw) dx = -((r[2] - g_drag.sw + 7) & ~7);
    if (r[0] + dx < 0) dx += (7 - (r[0] + dx)) & ~7;
    if (r[3] > g_drag.sh) dy = -((r[3] - g_drag.sh + 1) & ~1);
    if (r[1] + dy < top && dy) dy += (top - (r[1] + dy) + 1) & ~1;
    if (dx || dy) {
        /* fn_1BE62 anchors a move at left/top: right/bottom stay as they are,
         * exactly as fn_1DBB2 passes them. */
        int on[4] = { r[0] + dx, r[1] + dy, r[2], r[3] };
        drag_call_rect(cpu, 0x1B26u, 0x0C02u, on, 1, 1); /* fn_1BE62 */
        drag_capture_window(cpu, on[0], on[1]);
        drag_cursor_show(cpu);
        drag_call_rect(cpu, 0x1B26u, 0x0C02u, r, 1, 1);
    } else {
        drag_capture_window(cpu, r[0], r[1]);
    }

    drag_paint_behind(cpu, id, r);
    drag_cursor_hide(cpu);
    video_read_indices(cpu, g_drag.backdrop);
    memcpy(g_drag.screen, g_drag.backdrop, screen);
    g_drag.x = r[0];
    g_drag.y = r[1];
    drag_composite(cpu, r[0], r[1]);
    drag_cursor_show(cpu);
    drag_hold_present(0);
    g_drag.active = 1;
    trace_log("[HOST] window drag begin id=%u rect=%d,%d,%d,%d onscreen=%d,%d ms=%lu\n",
              (unsigned)id, r[0], r[1], r[2], r[3], dx, dy, host_ms() - t0);
}

static int window_drag_guest_enter(CPU *cpu, const char *fn)
{
    if (!g_drag.active && !g_drag_commit_pending) {
        if (!strcmp(fn, "fn_1D564") && window_drag_live())
            window_drag_begin(cpu);
        return 0;                                    /* run the guest loop */
    }
    if (g_drag.active && !strcmp(fn, "fn_1C858")) {
        int x = (int16_t)mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4u));
        int y = (int16_t)mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6u));
        /* The guest erases the old outline, then draws the new one; the erase
         * names the position already shown. */
        if (x != g_drag.x || y != g_drag.y) {
            drag_hold_present(1);
            drag_cursor_hide(cpu);
            drag_composite(cpu, x, y);
            drag_cursor_show(cpu);
            drag_hold_present(0);
        }
        cpu->sp = (uint16_t)(cpu->sp + 4u);          /* pop far return address */
        return 1;
    }
    if (g_drag.active && !strcmp(fn, "fn_0D80E")) {
        uint16_t id = mem_read16(cpu, mem_read16(cpu, DRAG_DGROUP_SEG,
                                                 DRAG_STACK_SEG_PTR), DRAG_STACK_OFF);
        int r[4];
        drag_window_rect(cpu, id, r);
        g_drag_commit_pending = g_drag.x != r[0] || g_drag.y != r[1];
        trace_log("[HOST] window drag end %d,%d -> %d,%d\n",
                  r[0], r[1], g_drag.x, g_drag.y);
        drag_hold_present(g_drag_commit_pending);
        drag_free();
    } else if (g_drag_commit_pending && !strcmp(fn, "fn_1D950")) {
        g_drag_commit_pending = 0;                   /* fn_1BE62 is done */
        drag_hold_present(0);
    }
    return 0;
}

/* ---- Stack-safe override for the SIM.OVL recursive cell-chain scan -----
 *
 * ovl27_2FE6E (SIM.OVL overlay 27, 0x2FE6E) is a recursive chain walker
 * invoked from ovl27_2FA98/ovl27_2F5D0 during periodic terrain/event
 * updates.  Each call marks one 128x64 cell in the runtime word grid
 * 3B2D:76E1 and follows a single neighbor direction derived from the coarse
 * layer cell (chunk 5, 3B2D:6EE1, low 3 bits) via the delta tables at
 * DGROUP:1AE/1BE, recursing when the neighbor is unvisited and the active
 * lookup at DGROUP:00AE (indexed by coarse high nibble + DGROUP:0AC2 phase)
 * allows it.  The post-order pass then merges low-5-bit elevation values
 * between the current cell and its neighbor in the primary grid
 * 3B2D:06BD (chunk 1).
 *
 * A long chain at late simulation states (for example after running the
 * world for billions of simulated years) grows the guest stack by ~40 bytes
 * per cell until _chkstk (fn_24706) raises the guest CRT stack-overflow
 * abort.  Chains are bounded by the 8192-cell grid, but the DOS stack is
 * only ~4.8 KB, so the guest recursion is inherently unsafe.  This host
 * override performs the identical entry traversal and post-order updates
 * iteratively using a fixed-size host frame array, preserving the exact
 * cell order and memory effects while keeping the guest stack bounded.
 * Generated C is not modified. */
#define SCAN_FE6E_MAX_CELLS 8192u

static int stack_safe_fe6e_enter(CPU *cpu, const char *fn)
{
    if (!cpu || !fn || strcmp(fn, "ovl27_2FE6E") != 0) return 0;
    uint16_t sp = cpu->sp;
    /* Generated near/far call convention: sentinel return frame sits at
     * [sp]=0xFFFF, [sp+2]=SEG_2F5D, followed by the two word arguments at
     * [sp+4] (row) and [sp+6] (col).  Only override that exact call shape. */
    if (mem_read16(cpu, cpu->ss, sp) != 0xFFFFu ||
        mem_read16(cpu, cpu->ss, (uint16_t)(sp + 2u)) != 0x2F5Du)
        return 0;

    typedef struct {
        uint16_t cell_off;  /* ss:[bp-0xC] */
        uint16_t nb_off;    /* ss:[bp-0xE] */
        uint16_t hi_nibble; /* ss:[bp-0xA] */
    } ScanFrame;
    static ScanFrame frames[SCAN_FE6E_MAX_CELLS];

    uint16_t cur_a = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 4u));
    uint16_t cur_b = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 6u));
    size_t depth = 0;

    for (;;) {
        uint16_t ds = cpu->ds;
        uint16_t grid_vis_seg = mem_read16(cpu, ds, 0xC1B8u);
        uint16_t coarse_bx = (uint16_t)(((cur_a & 0xFFFEu) << 4) +
                                        (uint16_t)((int16_t)cur_b >> 1));
        uint16_t coarse = mem_read8(cpu, grid_vis_seg,
                                    (uint16_t)(coarse_bx + 0x6EE1u));
        uint16_t hi = (uint16_t)((int16_t)coarse >> 4);

        uint16_t dir_bx = (uint16_t)((coarse & 7u) << 1);
        uint16_t si = (uint16_t)(mem_read16(cpu, ds,
                                            (uint16_t)(dir_bx + 0x1AEu)) +
                                 cur_a);
        uint16_t di = (uint16_t)(mem_read16(cpu, ds,
                                            (uint16_t)(dir_bx + 0x1BEu)) +
                                 cur_b);
        if ((int16_t)di < 0) {
            di = 0;
            si = (uint16_t)(si + 0x40u);
        } else if ((int16_t)di > 0x3F) {
            di = 0x3Fu;
            si = (uint16_t)(si + 0x40u);
        }

        uint16_t cell_off = (uint16_t)(((uint16_t)(cur_a << 6) + cur_b) << 1);
        uint16_t grid_word_seg = mem_read16(cpu, ds, 0xC1BEu);
        /* or byte es:[cell_off+76E1], 8 */
        uint16_t mark_off = (uint16_t)(cell_off + 0x76E1u);
        mem_write8(cpu, grid_word_seg, mark_off,
                   (uint8_t)(mem_read8(cpu, grid_word_seg, mark_off) | 0x08u));

        si &= 0x7Fu;
        uint16_t nb_off = (uint16_t)(((uint16_t)(si << 6) + di) << 1);

        int descend = 0;
        uint16_t next_a = 0, next_b = 0;
        if ((mem_read8(cpu, grid_word_seg,
                       (uint16_t)(nb_off + 0x76E1u)) & 0x08u) == 0) {
            uint16_t dgroup = mem_read16(cpu, ds, 0xC1BCu);
            uint16_t phase = mem_read16(cpu, dgroup, 0xAC2u);
            uint16_t active_idx = (uint16_t)((hi << 4) + phase);
            if (mem_read8(cpu, ds, (uint16_t)(active_idx + 0x00AEu)) != 0) {
                descend = 1;
                next_a = si;
                next_b = di;
            }
        }

        if (depth >= SCAN_FE6E_MAX_CELLS) {
            descend = 0;
        } else {
            frames[depth].cell_off = cell_off;
            frames[depth].nb_off = nb_off;
            frames[depth].hi_nibble = hi;
            depth++;
        }
        if (!descend) break;
        cur_a = next_a;
        cur_b = next_b;
    }

    /* Unwind in the same LIFO order as the guest recursion's post-order
     * elevation merge.  Reads happen at unwind time because a child may
     * have already modified the parent's current-cell value when its
     * neighbor points back to the parent (a 2-cell cycle). */
    while (depth > 0) {
        const ScanFrame *f = &frames[--depth];
        uint16_t ds = cpu->ds;
        uint16_t seg = mem_read16(cpu, ds, 0xC1C0u);
        uint16_t cur_off = (uint16_t)(f->cell_off + 0x6BDu);
        uint16_t nb_ptr_off = (uint16_t)(f->nb_off + 0x6BDu);
        uint16_t cur_low = mem_read8(cpu, seg, cur_off) & 0x1Fu;
        uint16_t nb_low = mem_read8(cpu, seg, nb_ptr_off) & 0x1Fu;

        if ((int16_t)nb_low > 3) {
            if ((int16_t)cur_low <= 3)
                goto clear_current;
            uint16_t sum = (uint16_t)(nb_low + cur_low - 3u);
            uint16_t limit = (uint16_t)(f->hi_nibble + 0x10u);
            if ((int16_t)sum >= (int16_t)limit)
                continue; /* jge 0x0111: leave current cell intact */
            uint16_t nb_word = mem_read16(cpu, seg, nb_ptr_off);
            nb_word = (uint16_t)((nb_word & 0xFFE0u) | sum);
            mem_write16(cpu, seg, nb_ptr_off, nb_word);
        } else {
            uint16_t nb_word = mem_read16(cpu, seg, nb_ptr_off);
            nb_word = (uint16_t)((nb_word & 0xFFE0u) | cur_low);
            mem_write16(cpu, seg, nb_ptr_off, nb_word);
        }
    clear_current:
        mem_write8(cpu, seg, cur_off,
                   (uint8_t)(mem_read8(cpu, seg, cur_off) & 0xE0u));
    }

    /* Consume the synthetic far return address; caller pops the two args. */
    cpu->sp = (uint16_t)(sp + 4u);
    return 1;
}

#ifndef SIMEARTH_SELFTEST
/* fn_1AF13 is the game's generic elapsed-timer wait: called in a tight loop
 * by the main sim loop (fn_0D850), splash and UI wait loops until the guest
 * timer (1692:0127/0129) reaches *saved + delay (stack at entry: far return
 * at sp, saved-tick far ptr at sp+4, delay word at sp+8). Sleeping on every
 * not-due call would also inflate short internal waits inside simulation
 * steps (animation sub-delays), measurably slowing the sim clock. Instead,
 * sleep one idle chunk only after IDLE_STREAK consecutive not-due polls for
 * the same (saved, delay) wait from the main loop (fn_0D850, the L_BF spin
 * between sim steps) — the signature of a caller spin-waiting on the timer.
 * Timer-based waits absorb the sleep (due time is wall-clock),
 * and callers still re-poll input each iteration, so added latency is at
 * most one chunk. After sleeping, service IRQs via recomp_tick (the
 * back-edge poll this wait replaces) so the guest timer advances and queued
 * keys are delivered from the tick path. Compute-heavy paths (planet
 * generation etc.) never sit in this wait. SIMEARTH_IDLE_SLEEP_MS=0 disables. */
#define IDLE_STREAK 32

static void idle_wait_throttle(CPU *cpu)
{
    static uint32_t last_ptr;
    static uint32_t last_delay;
    static int streak;
    int ms = idle_sleep_ms();
    if (ms <= 0 || !cpu || !cpu->mem || cpu->halted) return;
    uint16_t ptr_off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    uint16_t ptr_seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6));
    uint32_t delay = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 8));
    if (!delay) { streak = 0; g_idle_kbd_streak = 0; return; }
    uint32_t cur = mem_read16(cpu, ULTRA_GAME_TIMER_SEG, 0x0127u) |
                   ((uint32_t)mem_read16(cpu, ULTRA_GAME_TIMER_SEG,
                                          0x0129u) << 16);
    uint32_t saved = mem_read16(cpu, ptr_seg, ptr_off) |
                     ((uint32_t)mem_read16(cpu, ptr_seg,
                                            (uint16_t)(ptr_off + 2u)) << 16);
    if ((uint32_t)(cur - saved) >= delay) { streak = 0; g_idle_kbd_streak = 0; return; } /* due */
    /* Sleep only for main-loop (fn_0D850) waits: its L_BF spin between sim
     * steps is the long idle wait. Internal step waits (animation sub-delays
     * in sim segments) must not sleep — they are frame-paced work, and
     * sleeping there measurably slows the sim clock (speed_dates ultra). */
    if (mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2)) != ULTRA_MAIN_LOOP_SEG)
        return;
    uint32_t ptr = ((uint32_t)ptr_seg << 4) + ptr_off;
    if (ptr == last_ptr && delay == last_delay) {
        if (++streak < IDLE_STREAK) return;
    } else {
        last_ptr = ptr;
        last_delay = delay;
        streak = 1;
        return;
    }
    platform_sleep_ms((unsigned)ms);
    recomp_tick(cpu);
}
#endif

const char *g_recomp_fn_stack[RECOMP_FN_STACK_MAX];
int g_recomp_fn_depth;
int g_recomp_track_fn;
const char *runtime_current_fn(void) {
    int d = g_recomp_fn_depth;
    if (d <= 0) return "";
    if (d > RECOMP_FN_STACK_MAX) d = RECOMP_FN_STACK_MAX;
    return g_recomp_fn_stack[d - 1] ? g_recomp_fn_stack[d - 1] : "";
}
static RuntimeMainLoopHook g_main_loop_hook[RUNTIME_MAIN_LOOP_HOOKS];
static int g_main_loop_hooks;
int runtime_set_main_loop_hook(RuntimeMainLoopHook hook, int on) {
    int slot = -1;
    for (int i = RUNTIME_MAIN_LOOP_HOOKS - 1; i >= 0; i--) {
        if (g_main_loop_hook[i] == hook) {
            if (!on) { g_main_loop_hook[i] = NULL; g_main_loop_hooks--; }
            return 0;
        }
        if (!g_main_loop_hook[i]) slot = i;
    }
    if (!on) return 0;
    if (slot < 0) return -1;
    g_main_loop_hook[slot] = hook;
    g_main_loop_hooks++;
    return 0;
}
static void main_loop_hooks_run(CPU *cpu) {
    for (int i = 0; i < RUNTIME_MAIN_LOOP_HOOKS; i++)
        if (g_main_loop_hook[i]) g_main_loop_hook[i](cpu);
}

static void planet_name_keep(CPU *cpu);
static void unopened_save_forget(void);

/* Every guest function that a hook below compares by name.  A function missing
 * here never reaches its hook; tools/check_hook_names.py enforces the list. */
static const char *const g_hooked_fns[] = {
    "fn_0BA90", "fn_0BBB5", "fn_0C867", "fn_0CDC8", "fn_0D0F3", "fn_0D80E",
    "fn_1AF13", "fn_1B82E", "fn_1B9B4", "fn_1C09B", "fn_1C858", "fn_1D564",
    "fn_1D950", "fn_25F0A", "ovl24_2E747", "ovl24_2E937", "ovl27_2FE6E",
    EVENT_LOOP_FN, SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME,
    /* save_service.c */
    "fn_03D4C", "fn_04CA4", "fn_094B3", "fn_1676C", "fn_1A80D", "fn_1A821",
    "fn_1AB70", "fn_25426", "fn_254DA", "fn_2568C", "fn_2578A", "fn_26666",
    "fn_0C629",
    "fn_037C3", "fn_1C0D3", SIMEARTH_SYM_UI_EVENT_LOOP_LIFTED_NAME,
    SIMEARTH_SYM_UI_MENU_COMMAND_LIFTED_NAME,
};

/* Functions that notice_enter() only looks at, those of map_undo.c and, while an
 * assist is on, those of guest_assist.c.  Unlike those above they do not poll on
 * entry, so the game runs exactly as without the hook. */
static const char *const g_observed_fns[] = {
    "fn_00F08", "fn_022D1", "fn_055DD", "fn_0D93F", "fn_11992", "fn_11A4F",
    "fn_11C88", "fn_11FA4", "ovl26_2E7CB",
};

enum { SITE_NEW = 0, SITE_PLAIN, SITE_HOOKED, SITE_OBSERVED };

static unsigned char classify_site(const char *fn)
{
    for (size_t i = 0; i < sizeof g_hooked_fns / sizeof g_hooked_fns[0]; i++)
        if (!strcmp(fn, g_hooked_fns[i])) return SITE_HOOKED;
    for (size_t i = 0; i < sizeof g_observed_fns / sizeof g_observed_fns[0]; i++)
        if (!strcmp(fn, g_observed_fns[i])) return SITE_OBSERVED;
    return SITE_PLAIN;
}

/* Fill the event log.  Reads guest memory and nothing else. */
static int g_notice_wars = -1;

static void notice_add(const GuestNotice *n)
{
    if (event_log_add(n) && trace_enabled()) {
        char date[64];
        GuestState when = n->when;
        when.relative_date = 0;
        guest_state_format_clock(&when, date, sizeof date);
        const EventLogEntry *e = event_log_find(event_log_latest());
        trace_log("[HOST] event %u planet=%u kind=%d id=%X date=\"%s\" text=\"%s\"\n",
                  (unsigned)e->serial, (unsigned)e->planet, (int)n->kind, n->id, date,
                  n->text);
    }
}

static void notice_enter(CPU *cpu, const char *fn)
{
    GuestNotice n;
    if (!event_log_enabled()) {
        g_notice_wars = -1;
        return;
    }
    if (!strcmp(fn, "fn_0D93F")) {
        GuestState now;
        guest_state_read(cpu->mem, MEM_SIZE, &now);
        event_log_step(&now);
        while (guest_notice_war(cpu->mem, MEM_SIZE, &g_notice_wars, &n)) notice_add(&n);
    } else if (guest_notice_decode(cpu->mem, MEM_SIZE, fn, cpu->ss, cpu->sp, &n)) {
        notice_add(&n);
    }
}

static int recomp_enter_hooks(const char *fn);

/* Guest calls between two interrupt/input polls.  Calls take well under a
 * microsecond, so this delays an interrupt by microseconds but removes most of
 * the polling cost.  SIMEARTH_ENTER_POLL=1 polls on every call. */
#define ENTER_POLL_CALLS 16
static int g_enter_budget;

static void enter_poll(void)
{
    static int calls;
    if (!calls) {
        const char *s = getenv("SIMEARTH_ENTER_POLL");
        calls = s ? atoi(s) : ENTER_POLL_CALLS;
        if (calls < 1 || calls > 4096) calls = ENTER_POLL_CALLS;
    }
    g_enter_budget = calls;
    runtime_service_polls(g_cpu, "enter");
}

int recomp_enter_site(const char *fn, unsigned char *site)
{
    g_vclock_ns += g_vclock_step;
    if (*site == SITE_NEW) *site = classify_site(fn);
    if (g_cpu) {
        note_guest_sp(g_cpu);
        /* Hooked functions include the ones wait loops spin on. */
        if (--g_enter_budget <= 0 || *site == SITE_HOOKED) enter_poll();
    }
    if (*site == SITE_OBSERVED && g_cpu) {
        if (map_undo_guest_enter(g_cpu, fn)) return 1;
        if (guest_assist_enter(g_cpu, fn)) return 1;
        notice_enter(g_cpu, fn);
    }
    if (*site == SITE_HOOKED || g_fn_pos < 140) return recomp_enter_hooks(fn);
    g_fn_ring[g_fn_pos++ % TRACE_RING] = fn;
    return g_cpu ? enhancements_guest_enter(g_cpu, fn) : 0;
}

/* Unlike a call site, a direct call always polls. */
int recomp_enter(const char *fn)
{
    g_vclock_ns += g_vclock_step;
    if (g_cpu) {
        note_guest_sp(g_cpu);
        enter_poll();
    }
    return recomp_enter_hooks(fn);
}

static int recomp_enter_hooks(const char *fn)
{
    if (g_cpu && !strcmp(fn, "fn_0D0F3"))
        menu_click_sticky_begin(g_cpu);
    if (g_cpu && !strcmp(fn, SIMEARTH_SYM_COPYPROTECT_ANSWER_COMPARE_LIFTED_NAME))
        copyprotect_autofill(g_cpu);
    if (g_cpu) canvas_repaint_poll(g_cpu, fn);
    if (g_cpu) dialog_center_poll(g_cpu, fn);
    /* main_loop polls its step timer (fn_1AF13) between steps; the same function
     * called from inside a step has another return segment. */
    if (g_main_loop_hooks && g_cpu && !strcmp(fn, "fn_1AF13") &&
        mem_read16(g_cpu, g_cpu->ss, (uint16_t)(g_cpu->sp + 2)) == ULTRA_MAIN_LOOP_SEG)
        main_loop_hooks_run(g_cpu);
    if (g_cpu && stack_safe_fe6e_enter(g_cpu, fn)) return 1;
    if (g_cpu && window_drag_guest_enter(g_cpu, fn)) return 1;
    if (g_cpu && save_service_guest_enter(g_cpu, fn)) return 1;
    if (g_cpu && !strcmp(fn, "ovl24_2E937")) planet_name_keep(g_cpu);
    if (!strcmp(fn, "ovl24_2E747")) unopened_save_forget();
    if (g_cpu && file_dialog_guest_enter(g_cpu, fn)) return 1;
    if (g_cpu && !strcmp(fn, SIMEARTH_SYM_UI_EVENT_LOOP_LIFTED_NAME))
        host_command_point(g_cpu);
    if (g_cpu && !strcmp(fn, SIMEARTH_SYM_UI_MENU_COMMAND_LIFTED_NAME))
        host_command_menu(g_cpu);
    if (g_cpu) host_command_planet(g_cpu, fn);
    if (g_cpu && ultra_guest_enter(g_cpu, fn)) return 1;
#ifndef SIMEARTH_SELFTEST
    if (g_cpu && !strcmp(fn, "fn_1AF13")) idle_wait_throttle(g_cpu);
#endif
    int skip_body = 0;
    if (g_cpu) skip_body = enhancements_guest_enter(g_cpu, fn);
    if (trace_enabled() && g_fn_pos < 140 && g_cpu) {
        log_printf("[sp] %2u %s sp=%04X ax=%04X bx=%04X ds=%04X es=%04X\n",
                   g_fn_pos, fn, g_cpu->sp, g_cpu->ax, g_cpu->bx, g_cpu->ds, g_cpu->es);
    }
    g_fn_ring[g_fn_pos++ % TRACE_RING] = fn;
    return skip_body;
}

#ifdef RECOMP_TRACE
static void trace_recent(const char *tag) {
    if (!trace_enabled()) return;
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    LogLine l;
    l.n = 0;
    log_line_add(&l, "[recent] ");
    log_line_add(&l, tag);
    log_line_add(&l, ":");
    for (unsigned i = 0; i < n && i < 24; i++) {
        unsigned k = (start + n - 24 + i) % TRACE_RING;
        log_line_add(&l, " ");
        log_line_add(&l, g_fn_ring[k]);
    }
    log_line_end(&l);
}
#else
static void trace_recent(const char *tag) { (void)tag; }
#endif

void recomp_trace_dump(const char *why) {
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    char count[64];
    snprintf(count, sizeof count, ": last %u lifted calls (oldest first):", n);
    LogLine l;
    l.n = 0;
    log_line_add(&l, "[trace] ");
    log_line_add(&l, why);
    log_line_add(&l, count);
    for (unsigned i = 0; i < n; i++) {
        log_line_add(&l, " ");
        log_line_add(&l, g_fn_ring[(start + i) % TRACE_RING]);
    }
    log_line_end(&l);
}
void recomp_debug_recent(const char *tag)
{
#ifdef RECOMP_TRACE
    if (!trace_enabled()) return;
    unsigned n = g_fn_pos < TRACE_RING ? g_fn_pos : TRACE_RING;
    unsigned start = g_fn_pos < TRACE_RING ? 0 : g_fn_pos % TRACE_RING;
    LogLine l;
    l.n = 0;
    log_line_add(&l, "[ctx] ");
    log_line_add(&l, tag);
    log_line_add(&l, ":");
    unsigned show = n < 16 ? n : 16;
    for (unsigned i = 0; i < show; i++) {
        unsigned k = (start + n - show + i) % TRACE_RING;
        log_line_add(&l, " ");
        log_line_add(&l, g_fn_ring[k]);
    }
    log_line_end(&l);
#else
    (void)tag;
#endif
}

#endif
static char g_game_dir[HOST_PATH_MAX];    /* UTF-8 */
static int g_trace = -1;
static unsigned long g_int_calls[256];
static int g_unhandled_int21[256];

void recomp_tail_set(CPU *cpu, void (*fn)(CPU *))
{
    cpu->tail_fn = fn;
    cpu->tail_dispatch = 0;
}

void recomp_tail_set_dispatch(CPU *cpu, unsigned seg, unsigned off)
{
    cpu->tail_fn = NULL;
    cpu->tail_seg = (uint16_t)seg;
    cpu->tail_off = (uint16_t)off;
    cpu->tail_dispatch = 1;
}

void recomp_run_tail(CPU *cpu)
{
    while (cpu->tail_fn || cpu->tail_dispatch) {
        if (cpu->tail_fn) {
            void (*fn)(CPU *) = cpu->tail_fn;
            cpu->tail_fn = NULL;
            fn(cpu);
        } else {
            unsigned seg = cpu->tail_seg, off = cpu->tail_off;
            cpu->tail_dispatch = 0;
            (void)recomp_dispatch(cpu, seg, off);
        }
    }
}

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
    log_vprintf(fmt, ap);
    va_end(ap);
}

#ifdef SIMEARTH_SELFTEST
/* tools/runtime_selftest.c drives deterministic timing through these hooks;
 * production builds use the OS clock and never compile this block. */
static unsigned long g_selftest_ms;
static int g_selftest_clock;
#endif

/* Virtual clock for tools/perf_bench.py.  SIMEARTH_VCLOCK_NS=<n> replaces wall
 * time with n nanoseconds per lifted function call or loop poll (plus every
 * host sleep), so two builds given the same script do exactly the same guest
 * work and can be compared byte for byte.  A loop poll stands for thousands of
 * iterations; SIMEARTH_VCLOCK_LOOP_NS gives it its own cost, or a guest that
 * waits in a loop without calls hardly moves time.  SIMEARTH_VCLOCK_END_MS
 * stops the run at that virtual time.  Off (one predictable branch) unless requested. */
static unsigned long long g_vclock_ns, g_vclock_end_ns;
static unsigned g_vclock_step, g_vclock_loop_step;

void runtime_vclock_init(void)
{
    const char *s = getenv("SIMEARTH_VCLOCK_NS");
    const char *e = getenv("SIMEARTH_VCLOCK_END_MS");
    int v = s ? atoi(s) : 0;
    if (v <= 0 || v > 1000000) return;
    g_vclock_step = g_vclock_loop_step = (unsigned)v;
    s = getenv("SIMEARTH_VCLOCK_LOOP_NS");
    v = s ? atoi(s) : 0;
    if (v > 0 && v <= 1000000) g_vclock_loop_step = (unsigned)v;
    g_vclock_ns = 1000000000ULL;
    if (e && atoi(e) > 0)
        g_vclock_end_ns = g_vclock_ns + (unsigned long long)atoi(e) * 1000000ULL;
}

int runtime_vclock_active(void) { return g_vclock_step != 0; }

int runtime_vclock_expired(void)
{
    return g_vclock_end_ns && g_vclock_ns >= g_vclock_end_ns;
}

void runtime_vclock_sleep(unsigned ms)
{
    g_vclock_ns += (unsigned long long)ms * 1000000ULL;
}

/* Calendar time for the guest; fixed under the virtual clock. */
static time_t guest_time(void)
{
    return g_vclock_step ? (time_t)662688000 : time(NULL);   /* 1991-01-01 */
}

unsigned long host_ms(void)
{
    if (g_vclock_step) return (unsigned long)(g_vclock_ns / 1000000ULL);
#ifdef SIMEARTH_SELFTEST
    if (g_selftest_clock) return g_selftest_ms;
#endif
#ifdef _WIN32
    return (unsigned long)GetTickCount64();
#elif defined(__WIIU__)
    static int init;
    static OSTime base;
    if (!init) { base = OSGetSystemTime(); init = 1; }
    return (unsigned long)OSTicksToMilliseconds(OSGetSystemTime() - base);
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

/* Monotonic host microseconds for PIT channel 0 tick scheduling. */
unsigned long long host_us(void)
{
    if (g_vclock_step) return g_vclock_ns / 1000ULL;
#ifdef SIMEARTH_SELFTEST
    if (g_selftest_clock) return (unsigned long long)g_selftest_ms * 1000ULL;
#endif
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    unsigned long long f = (unsigned long long)freq.QuadPart;
    unsigned long long q = (unsigned long long)now.QuadPart / f;
    unsigned long long r = (unsigned long long)now.QuadPart % f;
    return q * 1000000ULL + (r * 1000000ULL) / f;
#elif defined(__WIIU__)
    static int init;
    static OSTime base;
    if (!init) { base = OSGetSystemTime(); init = 1; }
    return (unsigned long long)OSTicksToMicroseconds(OSGetSystemTime() - base);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (unsigned long long)ts.tv_sec * 1000000ULL +
               (unsigned long long)ts.tv_nsec / 1000ULL;
    }
    return (unsigned long long)host_ms() * 1000ULL;
#endif
}

static unsigned long g_last_ticks;
static int g_time_scale = 0;
static unsigned long g_vga_t0;
static int g_timer_irq_busy;
static unsigned long g_timer_irq_last;

/* Optional automated-test acceleration: SIMEARTH_TIME_SCALE=N advances the
 * guest BIOS/INT 08 timer clock N times faster than wall time (1 = normal).
 * Host scripted-input timing and real-window sleeps stay on wall time. */
static int time_scale(void)
{
    if (g_time_scale <= 0) {
        const char *s = getenv("SIMEARTH_TIME_SCALE");
        int v = s ? atoi(s) : 1;
        if (v < 1) v = 1;
        if (v > 32) v = 32;
        g_time_scale = v;
    }
    return g_time_scale;
}

unsigned long vga_ticks(void)
{
    /* 18.2 Hz BIOS ticks since boot, derived from wall time (scaled in tests) */
    unsigned long now = host_ms();
    if (!g_vga_t0) g_vga_t0 = now;
    return (unsigned long)(((now - g_vga_t0) * 1193ULL * (unsigned)time_scale()) / 65536ULL);
}

/* PIT channel 0 state: BIOS default divisor 0 -> 65536 -> 18.2065 Hz.  The
 * sound driver reprograms channel 0 to 0x4800 (64.74 Hz) and chains to the
 * old INT 08h hook on its accumulator carry (~18.2 Hz); timer_irq_poll must
 * dispatch at the programmed channel-0 rate for correct music tempo. */
static PitTimer g_pit0;
static int g_pit0_ready;

static void pit0_ensure(void)
{
    if (!g_pit0_ready) {
        g_pit0_ready = 1;
        pit_timer_reset(&g_pit0, 65536u);
    }
}

static void pit0_set_divisor(unsigned divisor)
{
    pit0_ensure();
    unsigned old = g_pit0.divisor;
    pit_timer_set_divisor(&g_pit0, divisor, host_us(), (unsigned)time_scale());
    if (g_pit0.divisor != old && trace_enabled()) {
        trace_log("[PIT] ch0 divisor=%u rate=%.2f Hz at %lu ms\n", g_pit0.divisor,
                  PIT0_BASE_HZ / (double)g_pit0.divisor, host_elapsed_ms());
    }
}

unsigned runtime_pit0_divisor(void)
{
    return g_pit0_ready ? g_pit0.divisor : 65536u;
}

#ifdef SIMEARTH_SELFTEST
void runtime_test_set_ms(unsigned long ms)
{
    g_selftest_ms = ms;
    g_selftest_clock = 1;
}

void runtime_test_reset_timing(void)
{
    g_selftest_clock = 0;
    g_selftest_ms = 0;
    g_start_ms = 0;
    g_last_ticks = 0;
    g_vga_t0 = 0;
    g_time_scale = 0;
    g_pit0_ready = 0;
    g_timer_irq_busy = 0;
    g_timer_irq_last = 0;
}
#endif

unsigned long sim_int_calls(int vec) { return g_int_calls[vec & 0xFF]; }

void sim_runtime_set_game_dir(const char *dir)
{
    if (!dir) return;
    snprintf(g_game_dir, sizeof g_game_dir, "%s", dir);
    export_root_remember(g_game_dir);
}

const char *sim_runtime_game_dir(void)
{
    return g_game_dir;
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

/* Guest names are bytes in the system code page, as the DOS file list gives them.
 * Convert before looking for separators: a byte of a two-byte character can look
 * like one, and two such bytes can look like UTF-8. */
#define GUEST_PATH_UTF8 1600        /* 511 bytes, each at most three in UTF-8 */

static void guest_path_utf8(const char *name, char *out, size_t n)
{
    if (!host_path_from_native(name, out, n)) snprintf(out, n, "%s", name);
}

static const char *strip_dos_path(const char *name)
{
    const char *base = name;
    if (base[0] && base[1] == ':') base += 2;
    for (const char *p = base; *p; p++)
        if (*p == '\\' || *p == '/') base = p + 1;
    return base;
}

static FILE *fopen_unbuffered(const char *path, const char *mode)
{
    FILE *f = host_fopen(path, mode);
    if (f) setvbuf(f, NULL, _IONBF, 0);
    return f;
}

/* Read-only game files are usually uppercase on disk, while the DOS game
 * opens some of them through a lowercase path (e.g. simearth.cfg).  Path of the
 * game folder's file with that name, whatever its case is there. */
static void game_file_path(const char *name, char *out, size_t outsz)
{
    snprintf(out, outsz, "%s%s%s", g_game_dir, g_game_dir[0] ? "/" : "", name);
    host_path_match_case(out);
}
static int ascii_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static const char *path_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

static int has_pla_extension(const char *path)
{
    const char *base = path_basename(path);
    size_t n = strlen(base);
    if (n < 4) return 0;
    const char *ext = base + n - 4;
    return ext[0] == '.' &&
           tolower((unsigned char)ext[1]) == 'p' &&
           tolower((unsigned char)ext[2]) == 'l' &&
           tolower((unsigned char)ext[3]) == 'a';
}

static int file_exists_regular(const char *path)
{
    FILE *f = host_fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int parent_dir_exists(const char *path)
{
    char dir[HOST_PATH_MAX];
    return host_path_dir(path, dir, sizeof dir) &&
           host_path_kind(dir) == HOST_PATH_DIR;
}

/* ---- optional IA resource substitution --------------------------------
 *
 * The reference SimEarth install only ships HCEGAIA.DAT/.NDX.  Other display
 * modes ask for lcegaIA.* / monoIA.* / tdygaIA.*: the game creates empty
 * placeholders for those files and then shows a blank screen or aborts
 * ("Could not find fonts!").  With --substitute-resources (or
 * SIMEARTH_SUBSTITUTE_RESOURCES=1) the host serves explicit fallback copies
 * from a private temp directory without touching the original game files:
 *   - lcegaIA.* / monoIA.* : byte copies of the installed HCEGAIA files
 *     (same convention as tools/mode_test.py --substitute).
 *   - tdygaIA.* : a synthetic archive built from HCEGAIA.DAT/.NDX plus:
 *       * raw 8 KiB embedded IBM BIOS 8x8 glyph data for the Tandy/mode-13
 *         type-0xB font resources (ids 0x13/0x14/0x15),
 *       * a blank 16 KiB raw fallback tile block for type-9 id 0x3B6
 *         (fits the 0x4C2C Tandy/mode-13 tile budget; the EGA tile block is
 *         too large for that driver path),
 *       * a 768-byte placeholder type-9 id 0x2710 map palette buffer.
 *     None of this is authentic lcega/mono/tdyga artwork or fonts; logging
 *     says explicitly that fallback resources are in use.  Default behavior
 *     (option off) is unchanged. */
#define SUBST_TILE_LEN 0x4000
static char g_subst_dir[1024];     /* UTF-8, like the paths in it */
static char g_subst_path[3][2][1100];
static int g_subst_ready;
static int g_subst_init_done;
static int g_subst_logged[3][2];

static int subst_enabled(void)
{
    const char *s = getenv("SIMEARTH_SUBSTITUTE_RESOURCES");
    if (!s || !*s) return 0;
    if (ascii_ieq(s, "0") || ascii_ieq(s, "false") ||
        ascii_ieq(s, "no") || ascii_ieq(s, "off"))
        return 0;
    return 1;
}

static uint16_t subst_rd16(const unsigned char *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t subst_rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void subst_wr16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)(v >> 8);
}

static void subst_wr32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF);
    p[3] = (unsigned char)((v >> 24) & 0xFF);
}

static int subst_match_base(const char *base, int *prefix_idx, int *ext_idx)
{
    char low[64];
    size_t n = strlen(base);
    if (n >= sizeof low) return 0;
    for (size_t i = 0; i <= n; i++)
        low[i] = (char)tolower((unsigned char)base[i]);
    static const char *const names[3][2] = {
        { "lcegaia.dat", "lcegaia.ndx" },
        { "monoia.dat",  "monoia.ndx"  },
        { "tdygaia.dat", "tdygaia.ndx" },
    };
    for (int p = 0; p < 3; p++)
        for (int e = 0; e < 2; e++)
            if (!strcmp(low, names[p][e])) {
                *prefix_idx = p;
                *ext_idx = e;
                return 1;
            }
    return 0;
}

static int subst_file_nonempty(const char *path)
{
    FILE *f = host_fopen(path, "rb");
    if (!f) return 0;
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
    fclose(f);
    return sz > 0;
}

static int subst_real_resource_exists(const char *norm, int has_drive,
                                      const char *base)
{
    if (!has_drive && norm[0] && subst_file_nonempty(norm)) return 1;
    if (g_game_dir[0]) {
        char path[HOST_PATH_MAX + 64];
        game_file_path(base, path, sizeof path);
        if (subst_file_nonempty(path)) return 1;
    }
    if (subst_file_nonempty(base)) return 1;
    return 0;
}

static int subst_read_source(const char *name, unsigned char **out, long *len)
{
    char low[128];
    size_t n = strlen(name);
    if (n >= sizeof low) return 0;
    for (size_t i = 0; i <= n; i++)
        low[i] = (char)tolower((unsigned char)name[i]);
    char path[HOST_PATH_MAX + 64];
    for (int variant = 0; variant < 2; variant++) {
        const char *nm = variant ? low : name;
        for (int where = 0; where < 2; where++) {
            if (where == 0) snprintf(path, sizeof path, "%s", nm);
            else if (g_game_dir[0])
                snprintf(path, sizeof path, "%s/%s", g_game_dir, nm);
            else continue;
            FILE *f = host_fopen(path, "rb");
            if (!f) continue;
            if (fseek(f, 0, SEEK_END) != 0) { fclose(f); continue; }
            long sz = ftell(f);
            if (sz <= 0 || sz > 64L * 1024L * 1024L ||
                fseek(f, 0, SEEK_SET) != 0) {
                fclose(f);
                continue;
            }
            unsigned char *buf = (unsigned char *)malloc((size_t)sz);
            if (!buf) { fclose(f); continue; }
            if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
                free(buf);
                fclose(f);
                continue;
            }
            fclose(f);
            *out = buf;
            *len = sz;
            return 1;
        }
    }
    return 0;
}

static int subst_write_file(const char *path, const unsigned char *data, long len)
{
    FILE *f = host_fopen(path, "wb");
    if (!f) return 0;
    int ok = (len >= 0 && (len == 0 ||
              fwrite(data, 1, (size_t)len, f) == (size_t)len)) &&
             fclose(f) == 0;
    if (!ok) (void)host_remove(path);
    return ok;
}

struct SubstRec {
    uint32_t off;
    uint16_t id;
    uint8_t type;
    uint8_t flags;
};

static int subst_rec_cmp(const void *a, const void *b)
{
    const struct SubstRec *ra = (const struct SubstRec *)a;
    const struct SubstRec *rb = (const struct SubstRec *)b;
    if (ra->type != rb->type) return (int)ra->type - (int)rb->type;
    return (int)ra->id - (int)rb->id;
}

static long subst_append_block(unsigned char *dat, long *len, long cap,
                               const unsigned char *src, long n)
{
    if (n < 0 || *len + 10 + n > cap) return -1;
    long block = *len;
    memcpy(dat + block, "xV4\x12", 4);
    subst_wr16(dat + block + 4, 0);
    subst_wr32(dat + block + 6, (uint32_t)n);
    if (src) memcpy(dat + block + 10, src, (size_t)n);
    else memset(dat + block + 10, 0, (size_t)n);
    *len += 10 + n;
    return block - 14; /* NDX record offset convention */
}

static void subst_fill_palette(unsigned char pal[768])
{
    /* Coherent placeholder 6-bit-ish palette, kept <= 127 so the game's
     * signed byte >> 2 palette pass cannot sign-extend it. */
    static const unsigned char ega[16][3] = {
        {0,0,0}, {0,0,42}, {0,42,0}, {0,42,42},
        {42,0,0}, {42,0,42}, {42,21,0}, {42,42,42},
        {21,21,21}, {21,21,63}, {21,63,21}, {21,63,63},
        {63,21,21}, {63,21,63}, {63,63,21}, {63,63,63},
    };
    memset(pal, 0, 768);
    for (int i = 0; i < 16; i++) {
        pal[i * 3 + 0] = (unsigned char)(ega[i][0] >> 1);
        pal[i * 3 + 1] = (unsigned char)(ega[i][1] >> 1);
        pal[i * 3 + 2] = (unsigned char)(ega[i][2] >> 1);
    }
    for (int i = 16; i < 256; i++) {
        unsigned char v = (unsigned char)((i * 31) / 255);
        pal[i * 3 + 0] = pal[i * 3 + 1] = pal[i * 3 + 2] = v;
    }
}

static int subst_build_tdyga(const unsigned char *hdat, long hdat_len,
                              const unsigned char *hndx, long hndx_len,
                              const char *out_dat, const char *out_ndx)
{
    if (hndx_len < 20 || hdat_len <= 0) return 0;
    unsigned count = subst_rd16(hndx);
    if (count > 4000u || 20L + (long)count * 8L > hndx_len) return 0;
    long cap = hdat_len + (SUBST_TILE_LEN + 10) + 3L * (2048 + 10) +
               (768 + 10) + 256;
    unsigned char *dat = (unsigned char *)malloc((size_t)cap);
    struct SubstRec *recs = (struct SubstRec *)malloc(
        (size_t)(count + 16) * sizeof *recs);
    if (!dat || !recs) { free(dat); free(recs); return 0; }
    memcpy(dat, hdat, (size_t)hdat_len);
    long dat_len = hdat_len;
    unsigned nrec = 0;
    int have_tile = 0;

    for (unsigned i = 0; i < count; i++) {
        const unsigned char *r = hndx + 20 + (long)i * 8;
        struct SubstRec rec;
        rec.off = subst_rd32(r);
        rec.id = subst_rd16(r + 4);
        rec.type = r[6];
        rec.flags = r[7];
        if (rec.type == 0x0B &&
            (rec.id == 0x13 || rec.id == 0x14 || rec.id == 0x15))
            continue; /* replace with embedded fallback font below */
        if (rec.id == 0x2710 && rec.type == 9)
            continue; /* replace with placeholder palette below */
        if (rec.id == 0x03B6 && rec.type == 9) {
            if (have_tile) continue;
            have_tile = 1;
            long block = (long)rec.off + 14;
            int placed = 0;
            if (block >= 0 && block + 10 + SUBST_TILE_LEN <= dat_len &&
                !memcmp(dat + block, "xV4\x12", 4)) {
                uint32_t old_len = subst_rd32(dat + block + 6);
                if (old_len >= SUBST_TILE_LEN &&
                    block + 10 + (long)SUBST_TILE_LEN <= hdat_len) {
                    subst_wr16(dat + block + 4, 0);
                    subst_wr32(dat + block + 6, SUBST_TILE_LEN);
                    memset(dat + block + 10, 0, SUBST_TILE_LEN);
                    rec.flags = 0;
                    placed = 1;
                }
            }
            if (!placed) {
                long noff = subst_append_block(dat, &dat_len, cap, NULL,
                                               SUBST_TILE_LEN);
                if (noff < 0) { free(dat); free(recs); return 0; }
                rec.off = (uint32_t)noff;
                rec.flags = 0;
            }
            recs[nrec++] = rec;
            continue;
        }
        recs[nrec++] = rec;
    }
    if (!have_tile) {
        long noff = subst_append_block(dat, &dat_len, cap, NULL, SUBST_TILE_LEN);
        if (noff < 0) { free(dat); free(recs); return 0; }
        struct SubstRec t = { (uint32_t)noff, 0x03B6, 9, 0 };
        recs[nrec++] = t;
    }
    unsigned char pal[768];
    subst_fill_palette(pal);
    long poff = subst_append_block(dat, &dat_len, cap, pal, 768);
    if (poff < 0) { free(dat); free(recs); return 0; }
    struct SubstRec pr = { (uint32_t)poff, 0x2710, 9, 0 };
    recs[nrec++] = pr;
    static const uint16_t font_ids[3] = { 0x13, 0x14, 0x15 };
    for (int k = 0; k < 3; k++) {
        long foff = subst_append_block(dat, &dat_len, cap, bios_font_8x8,
                                       (long)sizeof bios_font_8x8);
        if (foff < 0) { free(dat); free(recs); return 0; }
        struct SubstRec fr = { (uint32_t)foff, font_ids[k], 0x0B, 0 };
        recs[nrec++] = fr;
    }
    qsort(recs, nrec, sizeof *recs, subst_rec_cmp);
    long ndx_out_len = 20 + (long)nrec * 8;
    unsigned char *ndx_out = (unsigned char *)malloc((size_t)ndx_out_len);
    if (!ndx_out) { free(dat); free(recs); return 0; }
    memcpy(ndx_out, hndx, 20);
    subst_wr16(ndx_out, (uint16_t)nrec);
    for (unsigned i = 0; i < nrec; i++) {
        unsigned char *r = ndx_out + 20 + (long)i * 8;
        subst_wr32(r, recs[i].off);
        subst_wr16(r + 4, recs[i].id);
        r[6] = recs[i].type;
        r[7] = recs[i].flags;
    }
    int ok = subst_write_file(out_dat, dat, dat_len) &&
             subst_write_file(out_ndx, ndx_out, ndx_out_len);
    free(ndx_out);
    free(dat);
    free(recs);
    return ok;
}

static void subst_cleanup_files(void)
{
    for (int p = 0; p < 3; p++)
        for (int e = 0; e < 2; e++)
            if (g_subst_path[p][e][0]) (void)host_remove(g_subst_path[p][e]);
    if (g_subst_dir[0]) {
#ifdef _WIN32
        wchar_t w[HOST_PATH_MAX];
        if (host_path_wide(g_subst_dir, w, HOST_PATH_MAX)) RemoveDirectoryW(w);
#else
        rmdir(g_subst_dir);
#endif
        g_subst_dir[0] = 0;
    }
}

void sim_substitute_resources_cleanup(void)
{
    if (g_subst_dir[0]) {
        fh_close_all(); /* release guest resource handles so Windows can unlink */
        subst_cleanup_files();
    }
    g_subst_ready = 0;
}

static void sim_substitute_resources_init(void)
{
    if (!subst_enabled() || g_subst_init_done) return;
    g_subst_init_done = 1;
    unsigned char *hdat = NULL, *hndx = NULL;
    long hdat_len = 0, hndx_len = 0;
    if (!subst_read_source("HCEGAIA.DAT", &hdat, &hdat_len) ||
        !subst_read_source("HCEGAIA.NDX", &hndx, &hndx_len)) {
        fprintf(stderr, "[RES] substitute: missing/empty HCEGAIA.DAT/.NDX; "
                "fallback resources unavailable (original behavior)\n");
        free(hdat);
        free(hndx);
        return;
    }
#ifdef _WIN32
    wchar_t wtmp[MAX_PATH + 1];
    char tmp[MAX_PATH * 3];
    DWORD tn = GetTempPathW(MAX_PATH + 1, wtmp);
    if (tn == 0 || tn > MAX_PATH || !host_text_utf8(wtmp, tmp, sizeof tmp))
        snprintf(tmp, sizeof tmp, ".");
    snprintf(g_subst_dir, sizeof g_subst_dir,
             "%s/Lovelock_subst_%lu_%lu", tmp,
             (unsigned long)GetCurrentProcessId(), (unsigned long)time(NULL));
    if (!host_mkdir(g_subst_dir)) g_subst_dir[0] = 0;
#else
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(g_subst_dir, sizeof g_subst_dir,
             "%s/Lovelock_subst_%ld_%lu", tmp, (long)getpid(),
             (unsigned long)time(NULL));
    if (mkdir(g_subst_dir, 0700) != 0) g_subst_dir[0] = 0;
#endif
    if (!g_subst_dir[0]) {
        fprintf(stderr, "[RES] substitute: cannot create temp directory; "
                "fallback resources unavailable\n");
        free(hdat);
        free(hndx);
        return;
    }
    static const char *const prefixes[3] = { "lcegaIA", "monoIA", "tdygaIA" };
    int any = 0;
    for (int p = 0; p < 3; p++) {
        snprintf(g_subst_path[p][0], sizeof g_subst_path[p][0],
                 "%s/%s.dat", g_subst_dir, prefixes[p]);
        snprintf(g_subst_path[p][1], sizeof g_subst_path[p][1],
                 "%s/%s.ndx", g_subst_dir, prefixes[p]);
        int ok;
        if (p == 2)
            ok = subst_build_tdyga(hdat, hdat_len, hndx, hndx_len,
                                   g_subst_path[p][0], g_subst_path[p][1]);
        else
            ok = subst_write_file(g_subst_path[p][0], hdat, hdat_len) &&
                 subst_write_file(g_subst_path[p][1], hndx, hndx_len);
        if (ok) {
            any = 1;
            fprintf(stderr, "[RES] substitute: prepared fallback %s.dat/"
                    "ndx in temp dir (from HCEGAIA + embedded BIOS 8x8 font; "
                    "not authentic artwork/fonts)%s\n", prefixes[p],
                    p == 2 ? "; Tandy/mode-13 tile=blank16K palette=placeholder"
                           : "");
        } else {
            g_subst_path[p][0][0] = g_subst_path[p][1][0] = 0;
        }
    }
    free(hdat);
    free(hndx);
    if (any) {
        atexit(subst_cleanup_files);
        g_subst_ready = 1;
    } else {
        subst_cleanup_files();
    }
}

static FILE *subst_open_resource(const char *norm, int has_drive,
                                 const char *base, const char *mode)
{
    if (!subst_enabled()) return NULL;
    int pfx, ext;
    if (!subst_match_base(base, &pfx, &ext)) return NULL;
    if (subst_real_resource_exists(norm, has_drive, base)) return NULL;
    if (!g_subst_init_done) sim_substitute_resources_init();
    if (!g_subst_ready || !g_subst_path[pfx][ext][0]) return NULL;
    if (mode && (strchr(mode, 'w') || strchr(mode, 'a'))) {
        /* Resource substitutes are read-only; never let guest placeholder
         * creation truncate them or recreate empty files in the game dir. */
        return NULL;
    }
    FILE *f = fopen_unbuffered(g_subst_path[pfx][ext], "rb");
    if (f && !g_subst_logged[pfx][ext]) {
        g_subst_logged[pfx][ext] = 1;
        fprintf(stderr, "[RES] substitute: serving '%s' from fallback temp "
                "file (original file missing or empty; game dir untouched)\n",
                base);
    }
    return f;
}

/* Resolve the cwd-relative target that open_game_file's writable path would
 * use for `name`, matching its safe-relative-or-basename policy.  Returns
 * the primary candidate in `primary` (empty when the name is not safe
 * relative) and the basename fallback in `fallback`.  With a Save folder, a
 * planet has one place only, a full path in `fallback`: if that folder is gone,
 * the save has to fail instead of going somewhere else. */
static void cwd_write_candidates(const char *name, char *primary,
                                 size_t primary_n, char *fallback,
                                 size_t fallback_n)
{
    char norm[GUEST_PATH_UTF8];
    guest_path_utf8(name, norm, sizeof norm);
    for (char *q = norm; *q; q++) if (*q == '\\') *q = '/';
    const char *base = strip_dos_path(norm);
    char planet[HOST_PATH_MAX];
    int moved = 0;
    primary[0] = 0;
    if (has_pla_extension(base)) {
        if (!save_player_path(base, planet, sizeof planet)) planet[0] = 0;
        moved = strcmp(planet, base) != 0;
    }
    snprintf(fallback, fallback_n, "%s", moved ? planet : base);
    int has_drive = norm[0] && norm[1] == ':';
    int safe_rel = !moved && norm[0] != 0 && norm[0] != '/' && !has_drive;
    for (const char *q = norm; safe_rel && *q; ) {
        const char *seg = q;
        while (*q && *q != '/') q++;
        size_t slen = (size_t)(q - seg);
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') safe_rel = 0;
        if (*q == '/') q++;
    }
    if (safe_rel) snprintf(primary, primary_n, "%s", norm);
    /* The game shows and writes names in capitals, as DOS did. */
    host_path_match_case(primary);
    host_path_match_case(fallback);
}

/* Host QOL feature: keep the bytes of a .pla save that is about to be replaced
 * (host/save_backup.h).  It never changes what the guest sees; a failure is only
 * logged and the save goes on.  Returns 1 and fills rec if a backup was made. */
static int backup_pla_file(const char *src, SaveBackupRecord *rec)
{
    char err[HOST_PATH_MAX + 300], dir[HOST_PATH_MAX];
    if (!save_dir_path(SAVE_DIR_BACKUPS, dir, sizeof dir)) dir[0] = 0;
    if (!save_backup_make(src, g_game_dir, rec, err, sizeof err)) {
        if (save_online_only(src)) {            /* see backup_if_enabled() */
            fprintf(stderr, "[DOS] no backup of '%s': %s\n", src, err);
            return 0;
        }
        fprintf(stderr, "[DOS] backup warning: '%s': %s; guest save continues\n",
                src, err);
        host_error_report(HOST_ERR_BACKUP, dir, "No backup of '%s': %s",
                          host_path_base(src), err);
        return 0;
    }
    fprintf(stderr, "[DOS] backup '%s' -> '%s' (%llu bytes)\n",
            src, rec->path, (unsigned long long)rec->size);
    host_error_resolved(HOST_ERR_BACKUP, dir);
    return 1;
}

/* Called before a guest write-intent open or create.  `is_create` means the
 * guest requested a truncating create (INT 21h 3Ch); otherwise it is an
 * existing-file open with write access (3Dh AL&3 != 0). */
static void maybe_backup_pla_before_open(const char *name, int is_create)
{
    if (!save_backup_enabled()) return;
    SaveBackupRecord rec;
    {
        int map_kind = 0;
        char mapped[HOST_PATH_MAX];
        if (file_dialog_lookup_mapping(name, &map_kind, mapped,
                                       sizeof mapped)) {
            /* The guest save writer probes the synthetic name with a
             * write-intent open before taking its create path; that probe
             * must not back up twice (the create path backs up the real
             * host destination once). */
            if (map_kind == FILE_DIALOG_KIND_SAVE && !is_create) return;
            if (file_exists_regular(mapped) && has_pla_extension(mapped))
                (void)backup_pla_file(mapped, &rec);
            return;
        }
    }
    char primary[HOST_PATH_MAX], fallback[HOST_PATH_MAX];
    cwd_write_candidates(name, primary, sizeof primary,
                         fallback, sizeof fallback);
    const char *target = NULL;
    if (primary[0] && file_exists_regular(primary)) {
        target = primary;
    } else if (primary[0] && strcmp(primary, fallback) != 0) {
        /* A create opens the safe relative path when its parent directory
         * exists (creating a new file, so no backup needed); otherwise the
         * writable resolver falls back to the cwd basename. */
        if (!(is_create && parent_dir_exists(primary)) &&
            fallback[0] && file_exists_regular(fallback))
            target = fallback;
    } else if (!primary[0] && fallback[0] && file_exists_regular(fallback)) {
        target = fallback;
    }
    if (!target || !has_pla_extension(target)) return;
    (void)backup_pla_file(target, &rec);
}


static FILE *open_game_dir_file_ci(const char *base, const char *mode)
{
    if (!g_game_dir[0] || !base || !*base) return NULL;
    char path[HOST_PATH_MAX + 64];
    game_file_path(base, path, sizeof path);
    return fopen_unbuffered(path, mode);
}

/* Host-selected sound-mode policy for the guest SIMEARTH.CFG reader.
 *   0 = auto: keep explicit non-speaker letters, but treat the original's
 *       default Sound Mode I (internal PC speaker) as legacy default and
 *       serve AdLib/OPL2 A instead (highest-fidelity option in this build).
 *   1 = config: pass SIMEARTH.CFG through unchanged.
 *   2 = force: replace a valid Sound Mode letter with the chosen letter. */
static int g_cfg_sound_policy;
static char g_cfg_sound_letter = 'A';

void sim_set_config_sound_policy(int mode, char letter)
{
    g_cfg_sound_policy = mode;
    if (letter) g_cfg_sound_letter = (char)toupper((unsigned char)letter);
}

static int cfg_sound_letter_valid(unsigned char c)
{
    switch (c) {
        case 'N': case 'A': case 'B': case 'C': case 'I': case 'T':
        case 'n': case 'a': case 'b': case 'c': case 'i': case 't':
            return 1;
        default:
            return 0;
    }
}

static FILE *open_config_with_sound_override(const char *name, const char *base,
                                             const char *mode)
{
    if (g_cfg_sound_policy == 1) return NULL;  /* explicit config mode */
    if (!base || !ascii_ieq(base, "SIMEARTH.CFG")) return NULL;
    if (mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')))
        return NULL;
    FILE *f = NULL;
    if (name && *name) f = fopen_unbuffered(name, "rb");
    if (!f && g_game_dir[0]) f = open_game_dir_file_ci(base, "rb");
    if (!f) return NULL;
    const size_t max_bytes = 65536u;
    unsigned char *buf = (unsigned char *)malloc(max_bytes + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, max_bytes, f);
    fclose(f);
    buf[n] = 0;
    int changed = 0;
    unsigned char old_letter = 0, new_letter = 0;
    size_t i = 0;
    while (i < n) {
        size_t line_start = i;
        while (i < n && buf[i] != '\r' && buf[i] != '\n') i++;
        size_t line_end = i;
        while (i < n && (buf[i] == '\r' || buf[i] == '\n')) i++;
        size_t p = line_start;
        while (p < line_end && (buf[p] == ' ' || buf[p] == '\t')) p++;
        static const char key[] = "sound mode:";
        size_t k = 0;
        while (k < sizeof key - 1 && p + k < line_end) {
            unsigned char c = buf[p + k];
            if ((unsigned char)tolower(c) != (unsigned char)key[k]) break;
            k++;
        }
        if (k != sizeof key - 1) continue;
        size_t q = p + k;
        while (q < line_end && (buf[q] == ' ' || buf[q] == '\t')) q++;
        if (q >= line_end) continue;
        unsigned char oldc = buf[q];
        if (!cfg_sound_letter_valid(oldc)) continue;
        unsigned char newc = oldc;
        if (g_cfg_sound_policy == 0) {
            if (oldc == 'I' || oldc == 'i') newc = 'A';
        } else {
            newc = (unsigned char)g_cfg_sound_letter;
        }
        if (newc != oldc) {
            buf[q] = newc;
            old_letter = oldc;
            new_letter = newc;
            changed = 1;
        }
    }
    if (!changed) {
        free(buf);
        return NULL;  /* let the normal resolver open the original file */
    }
    FILE *tf = tmpfile();
    if (!tf) {
        free(buf);
        return NULL;
    }
    if (fwrite(buf, 1, n, tf) != n) {
        fclose(tf);
        free(buf);
        return NULL;
    }
    free(buf);
    fflush(tf);
    rewind(tf);
    trace_log("[CFG] sound mode %c -> %c (%s; use --sound config or --sound pc to keep the file value)\n",
              old_letter, new_letter,
              g_cfg_sound_policy == 0 ? "default AdLib/OPL2" : "host --sound override");
    return tf;
}

/* The file of that name in the current folder, whatever its case is there. */
static FILE *fopen_cwd(const char *path, const char *mode)
{
    char base[GUEST_PATH_UTF8];
    snprintf(base, sizeof base, "%s", strip_dos_path(path));
    host_path_match_case(base);
    return fopen_unbuffered(base, mode);
}

static FILE *open_game_file(const char *name, const char *mode)
{
    char norm[GUEST_PATH_UTF8];
    guest_path_utf8(name, norm, sizeof norm);
    for (char *q = norm; *q; q++) if (*q == '\\') *q = '/';
    const char *base = strip_dos_path(norm);
    int writable = (strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL ||
                    strchr(mode, '+') != NULL);
    {
        int map_kind = 0;
        char mapped[HOST_PATH_MAX];
        if (file_dialog_lookup_mapping(name, &map_kind, mapped,
                                       sizeof mapped)) {
            /* Host-dialog synthetic save alias: the host Save dialog already
             * confirmed overwrite, so make every guest open probe (including
             * the read-only fallback in INT 21h 3Dh) fail and let the guest
             * take its INT 21h 3Ch create path, which maps to the chosen
             * destination with "wb+". */
            if (map_kind == FILE_DIALOG_KIND_SAVE) {
                if (!strchr(mode, 'w') && !strchr(mode, 'a'))
                    return NULL;
                trace_log("[DOS] dialog path '%s' -> '%s' mode=%s\n",
                          name, mapped, mode);
                return fopen_unbuffered(mapped, mode);
            }
            trace_log("[DOS] dialog path '%s' -> '%s' mode=%s\n",
                      name, mapped, mode);
            return fopen_unbuffered(mapped, mode);
        }
    }
    /* Never write into the user's original game directory: resolve
       non-absolute names against the process cwd and rewrite DOS drive
       paths ("C:\FOO.SAV") to their basename in the cwd. */
    int has_drive = norm[0] && norm[1] == ':';
    FILE *subst = subst_open_resource(norm, has_drive, base, mode);
    if (subst) return subst;
    if (!writable) {
        FILE *cfg_override = open_config_with_sound_override(norm, base, mode);
        if (cfg_override) return cfg_override;
        if (!has_drive) {
            FILE *f = fopen_unbuffered(norm, mode);
            if (f) return f;
        }
        if (g_game_dir[0]) {
            FILE *f = open_game_dir_file_ci(base, mode);
            if (f) return f;
        }
        return fopen_cwd(norm, mode);
    }
    /* Writes and deletes are strictly cwd-relative: accept a plain relative
       path only when it cannot escape the process cwd; otherwise reduce any
       DOS drive/absolute/traversal path to its basename in the cwd. */
    int safe_rel = norm[0] != 0 && norm[0] != '/' && !has_drive;
    for (const char *q = norm; safe_rel && *q; ) {
        const char *seg = q;
        while (*q && *q != '/') q++;
        size_t slen = (size_t)(q - seg);
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') safe_rel = 0;
        if (*q == '/') q++;
    }
    if (safe_rel) {
        FILE *f = fopen_unbuffered(norm, mode);
        if (f) return f;
    }
    return fopen_cwd(norm, mode);
}

/* ---- DOS file handles -------------------------------------------------- */

#define MAXFH 40
static FILE *g_fh[MAXFH];
/* Set for .pla saves being written; g_fh[h] is NULL once the save has been
 * published or has failed, while the guest still holds the handle. */
static SaveTxn *g_fh_save[MAXFH];
static char g_fh_save_name[MAXFH][512];  /* guest DOS name */
/* A planet being loaded: PLA_FILE_SIZE checked bytes instead of a file. */
static struct { uint8_t *data; long pos; } g_fh_load[MAXFH];
static char g_failed_save_name[512];
/* The game takes a failed open for "no such file" and creates it without asking.
 * It also opens a name from its own list twice.  So an existing save that could not
 * be opened is remembered here until that create, and both fail for the same
 * reason, even if the file has become free in between. */
static char g_unopened_name[512], g_unopened_path[HOST_PATH_MAX];
static char g_unopened_why[HOST_PATH_MAX + 200];

static int fh_alloc(FILE *f)
{
    for (int i = 5; i < MAXFH; i++)
        if (!g_fh[i] && !g_fh_save[i] && !g_fh_load[i].data) { g_fh[i] = f; return i; }
    return -1;
}

static FILE *fh_get(int h)
{
    if (h >= 5 && h < MAXFH) return g_fh[h];
    return NULL;
}

static uint8_t *fh_load(int h)
{
    return h >= 5 && h < MAXFH ? g_fh_load[h].data : NULL;
}

/* Returns 0 when closing discarded an incomplete save. */
static int fh_close(int h)
{
    if (h < 5 || h >= MAXFH) return 1;
    if (g_fh_save[h]) {
        SaveTxnResult r = save_txn_end(g_fh_save[h]);
        g_fh_save[h] = NULL;
        g_fh[h] = NULL;
        /* After a failed write the guest closes the file and then deletes it
         * by name.  The previous save is still there, so remember to ignore
         * that one delete. */
        if (r == SAVE_TXN_FAILED)
            snprintf(g_failed_save_name, sizeof g_failed_save_name, "%s",
                     g_fh_save_name[h]);
        return r != SAVE_TXN_INCOMPLETE;
    }
    free(g_fh_load[h].data);
    g_fh_load[h].data = NULL;
    if (g_fh[h]) {
        fclose(g_fh[h]);
        g_fh[h] = NULL;
    }
    return 1;
}

/* The player's own save goes on even without a backup.  An online-only file is
 * different: nobody on this computer has seen what it replaces. */
static int backup_if_enabled(const char *dest)
{
    SaveBackupRecord rec;
    if (!save_backup_enabled() || !has_pla_extension(dest)) return 1;
    return backup_pla_file(dest, &rec) || !save_online_only(dest);
}

/* Route a guest create or write-intent open of a planet save through an
 * atomic replacement.  Returns 0 when `name` is not a save target, so the
 * caller uses the normal path; otherwise *out is the save, or NULL when the
 * DOS call must fail.  Name resolution matches open_game_file(). */
static int save_target_begin(const char *name, int is_create, SaveTxn **out)
{
    *out = NULL;
    if (!SAVE_TXN_SUPPORTED) return 0;
    int kind = 0;
    char mapped[HOST_PATH_MAX];
    const char *tried = mapped;
    char where[2][HOST_PATH_MAX];
    int unopened = ascii_ieq(name, g_unopened_name);
    g_failed_save_name[0] = 0;
    if (is_create) g_unopened_name[0] = 0;
    errno = 0;
    if (file_dialog_lookup_mapping(name, &kind, mapped, sizeof mapped)) {
        /* Opening the save alias must keep failing; see open_game_file(). */
        if (kind != FILE_DIALOG_KIND_SAVE || !is_create) return 0;
        *out = save_txn_begin(mapped, g_game_dir, 1, backup_if_enabled);
    } else {
        if (!has_pla_extension(name)) return 0;
        if (unopened && !is_create) return 1;
        if (unopened) {
            fprintf(stderr, "[SAVE] not replacing '%s', which could not be opened: "
                    "%s\n", g_unopened_path, g_unopened_why);
            host_error_report(HOST_ERR_SAVE, g_unopened_path, "Cannot write '%s': %s",
                              g_unopened_path, g_unopened_why);
            return 1;
        }
        cwd_write_candidates(name, where[0], sizeof where[0],
                             where[1], sizeof where[1]);
        for (int i = 0; i < 2 && !*out; i++) {
            if (!where[i][0] || (i == 0 ? !parent_dir_exists(where[0])
                                        : !strcmp(where[0], where[1]))) continue;
            tried = where[i];
            errno = 0;
            *out = save_txn_begin(tried, g_game_dir, is_create, backup_if_enabled);
            int err = errno;
            if (*out || err == EPERM) break;    /* refused: do not save elsewhere */
            if (err != ENOENT && host_path_kind(tried) != HOST_PATH_ABSENT) {
                if (!is_create) {
                    snprintf(g_unopened_name, sizeof g_unopened_name, "%s", name);
                    snprintf(g_unopened_path, sizeof g_unopened_path, "%s", tried);
                    save_read_problem(tried, err, g_unopened_why,
                                      sizeof g_unopened_why);
                }
                i = 2;
            }
            errno = err;
        }
    }
    /* A failed open is only the game asking whether the file exists. */
    if (is_create && !*out && errno != EPERM) { /* save_txn_begin() told why */
        char why[HOST_PATH_MAX + 200];
        save_write_problem(tried, errno, why, sizeof why);
        host_error_report(HOST_ERR_SAVE, tried, "Cannot write '%s': %s", tried, why);
    }
    return 1;
}

/* Every Save Planet and Save As starts afresh. */
static void unopened_save_forget(void) { g_unopened_name[0] = 0; }

/* File > Snapshot could not create its .pcx file. */
static void report_snapshot_failure(const char *name)
{
    char primary[GUEST_PATH_UTF8], fallback[GUEST_PATH_UTF8];
    size_t n = strlen(name);
    int err = errno;
    if (n < 4 || (strcmp(name + n - 4, ".pcx") && strcmp(name + n - 4, ".PCX"))) return;
    cwd_write_candidates(name, primary, sizeof primary, fallback, sizeof fallback);
    const char *path = fallback[0] ? fallback : primary;
    host_error_report(HOST_ERR_SNAPSHOT, path, "Cannot write '%s'%s%s", path,
                      err ? ": " : "", err ? strerror(err) : "");
}

/* The game clears the running planet before it reads the file, so a save that is
 * cut short, or that a sync program cannot deliver, would cost the player both.
 * Read and check all of it first.  The game then gets these bytes, because the
 * file can change in the meantime.  Closes f.  Returns a buffer of PLA_FILE_SIZE
 * bytes for free(), or NULL. */
static uint8_t *check_planet_load(FILE *f, const char *path)
{
    char why[HOST_PATH_MAX + 200];
    size_t n;
    uint8_t *data = pla_stream_read(f, &n);
    if (data && save_read_fault()) { free(data); data = NULL; }
    if (!data) {
        save_read_problem(path, errno, why, sizeof why);
    } else {
        /* The game never reads past the end; old downloads can be padded. */
        unsigned bad = pla_load_check(data, n > PLA_FILE_SIZE ? PLA_FILE_SIZE : n, NULL);
        if (!bad) {
            const char *fault = getenv("SIMEARTH_SAVE_FAULT");
            if (fault && !strcmp(fault, "load-pause")) {    /* tests only */
                fprintf(stderr, "[LOAD] checked '%s'\n", path);
#ifdef _WIN32
                Sleep(1500);        /* real time, also on the virtual clock */
#else
                nanosleep(&(struct timespec){ 1, 500000000 }, NULL);
#endif
            }
            return data;
        }
        snprintf(why, sizeof why, "%s", pla_load_error_text(bad));
        free(data);
    }
    fprintf(stderr, "[LOAD] refused '%s': %s\n", path, why);
    host_error_report(HOST_ERR_LOAD, path, "Cannot load '%s': %s", path, why);
    return NULL;
}

/* The name that Save Planet reuses (docs/SAVE_SERVICE.md).  The game's loader puts
 * the new one there before it opens the file, so after a refused load the old one
 * has to come back: Save Planet would replace the refused file. */
#define PLANET_FILE_NAME    (0x4B2D0u + 0x5D84u)
static uint8_t g_planet_file_name[104];
static int g_planet_file_name_kept;

/* Entering the game's file window, the last stop before the name changes. */
static void planet_name_keep(CPU *cpu)
{
    if (mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 8)) != 0) return; /* saving */
    memcpy(g_planet_file_name, cpu->mem + PLANET_FILE_NAME, sizeof g_planet_file_name);
    g_planet_file_name_kept = 1;
}

static void planet_name_settle(CPU *cpu, int loaded)
{
    if (!loaded && g_planet_file_name_kept)
        memcpy(cpu->mem + PLANET_FILE_NAME, g_planet_file_name,
               sizeof g_planet_file_name);
    g_planet_file_name_kept = 0;
}

/* A planet from the game's own list: look where saves go before looking in the
 * game folder, which can have another planet of that name.  path gets the file
 * found or, after a failure, the one to blame. */
static FILE *open_listed_planet(const char *name, char *path, size_t n)
{
    char where[2][HOST_PATH_MAX];
    cwd_write_candidates(name, where[0], sizeof where[0], where[1], sizeof where[1]);
    for (int i = 0; i < 2; i++) {
        if (!where[i][0] || (i && !strcmp(where[0], where[1]))) continue;
        snprintf(path, n, "%s", where[i]);
        FILE *f = host_fopen_wait(path, "rb");
        int err = errno;
        if (f || host_path_kind(path) != HOST_PATH_ABSENT) {
            errno = err;
            return f;
        }
    }
    const char *base = host_path_base(where[1]);
    FILE *f = open_game_dir_file_ci(base, "rb");
    if (f) game_file_path(base, path, n);
    else errno = ENOENT;
    return f;
}

/* A planet opened for reading.  Returns 0 if NAME is something else. */
static int load_target_open(CPU *cpu, const char *name, uint8_t **out)
{
    FILE *f = NULL;
    *out = NULL;
    int kind = 0;
    char path[HOST_PATH_MAX];
    int chosen = file_dialog_lookup_mapping(name, &kind, path, sizeof path);
    if (chosen ? kind == FILE_DIALOG_KIND_SAVE : !has_pla_extension(name)) return 0;
    if (chosen) save_service_opening(path);
    f = chosen ? host_fopen_wait(path, "rb")
               : open_listed_planet(name, path, sizeof path);
    /* The game has its own words for a name that is not in its list. */
    if (!f && (chosen || errno != ENOENT)) {
        char why[HOST_PATH_MAX + 200];
        save_read_problem(path, errno, why, sizeof why);
        host_error_report(HOST_ERR_LOAD, path, "Cannot load '%s': %s", path, why);
    }
    if (f) *out = check_planet_load(f, path);
    planet_name_settle(cpu, *out != NULL);
    if (*out) {
        host_error_resolved(HOST_ERR_LOAD, path);
        save_service_report_copies(path);
    }
    return 1;
}

static void fh_attach_save(int h, SaveTxn *save, const char *name)
{
    g_fh_save[h] = save;
    snprintf(g_fh_save_name[h], sizeof g_fh_save_name[h], "%s", name);
}

static void fh_close_all(void)
{
    for (int i = 5; i < MAXFH; i++) fh_close(i);
}

/* ---- virtual low memory: real-mode IVT + BIOS data area ---------------- */

/* The MZ module is loaded at segment 0 in this host, so image bytes occupy
 * linear 0.. and would collide with the real-mode IVT (0000:0000..03FF) and
 * BDA (0040:0000..04FF).  Guest data accesses in that range are redirected by
 * RECOMP_MEM_HOOK to this backing store, while lifted code executes from C
 * against the untouched image.  The IVT is a real 256-entry table here: both
 * INT 21h/25h/35h and guest code reading/writing 0000:vec*4 see the same
 * bytes.  Built-in BIOS/DOS vectors use ROM segment 0xF000 with offset
 * 0xE000+vector, which runtime_dispatch_builtin intercepts. */
#define LOWMEM_SIZE       0x500
#define IVT_SEG           0xF000
#define IVT_OFF_BASE      0xE000
static uint8_t g_low[LOWMEM_SIZE];
#if LOWMEM_SIZE > RECOMP_PLAIN_LO
#error "cpu.h would bypass lowmem_read8/lowmem_write8"
#endif

int lowmem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    (void)cpu;
    if (addr < LOWMEM_SIZE) { *out = g_low[addr]; return 1; }
    return 0;
}

int lowmem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    (void)cpu;
    if (addr < LOWMEM_SIZE) { g_low[addr] = val; return 1; }
    return 0;
}

/* Runtime execution of self-modified two-byte 8-bit ALU instructions.
 * SimEarth's graphics drivers overwrite instructions in their own code
 * segment (e.g. GR.OVL 2B939/2B956 patch `and al,al` <-> `not al` at
 * CS:0BD1/0BF4/0C10/CB4/CD8/CF7) to choose whether a bitmap mask is
 * composited directly or inverted.  The lifted C is compiled ahead of time,
 * so the instruction at an SMC site is dispatched through here and reads the
 * current opcode/modrm bytes from the guest-loaded overlay image. */
static uint8_t smc_get_r8(CPU *cpu, int r)
{
    switch (r & 7) {
        case 0: return cpu->al;
        case 1: return cpu->cl;
        case 2: return cpu->dl;
        case 3: return cpu->bl;
        case 4: return cpu->ah;
        case 5: return cpu->ch;
        case 6: return cpu->dh;
        default: return cpu->bh;
    }
}

static void smc_set_r8(CPU *cpu, int r, uint8_t v)
{
    switch (r & 7) {
        case 0: cpu->al = v; break;
        case 1: cpu->cl = v; break;
        case 2: cpu->dl = v; break;
        case 3: cpu->bl = v; break;
        case 4: cpu->ah = v; break;
        case 5: cpu->ch = v; break;
        case 6: cpu->dh = v; break;
        default: cpu->bh = v; break;
    }
}

void recomp_smc_exec8(CPU *cpu, uint16_t seg, uint16_t off)
{
    uint8_t op = cpu->mem[seg_off(seg, off)];
    uint8_t modrm = cpu->mem[seg_off(seg, (uint16_t)(off + 1))];
    int mod = (modrm >> 6) & 3;
    int reg = (modrm >> 3) & 7;
    int rm = modrm & 7;
    if (mod != 3) {
        trace_log("[SMC] unsupported memory operand %02X %02X at %04X:%04X\n",
                  op, modrm, seg, off);
        return;
    }
    if (op == 0x08 || op == 0x0A || op == 0x20 || op == 0x22 ||
        op == 0x30 || op == 0x32) {
        int dst = (op & 0x02) ? reg : rm;
        int src = (op & 0x02) ? rm : reg;
        uint8_t a = smc_get_r8(cpu, dst);
        uint8_t b = smc_get_r8(cpu, src);
        uint8_t r;
        if ((op & 0xFC) == 0x20) r = (uint8_t)(a & b);
        else if ((op & 0xFC) == 0x08) r = (uint8_t)(a | b);
        else r = (uint8_t)(a ^ b);
        flags_logic8(cpu, r);
        smc_set_r8(cpu, dst, r);
        return;
    }
    if (op == 0xF6 && reg == 2) {           /* not r/m8 (flags unchanged) */
        smc_set_r8(cpu, rm, (uint8_t)~smc_get_r8(cpu, rm));
        return;
    }
    if (op == 0xF6 && reg == 3) {           /* neg r/m8 */
        uint8_t r = smc_get_r8(cpu, rm);
        r = flags_sub8(cpu, 0, r);
        smc_set_r8(cpu, rm, r);
        return;
    }
    trace_log("[SMC] unsupported instruction %02X %02X at %04X:%04X\n",
              op, modrm, seg, off);
}

void runtime_set_bda_ticks(CPU *cpu, unsigned long ticks)
{
    (void)cpu;
    g_low[0x46C] = (uint8_t)ticks;
    g_low[0x46D] = (uint8_t)(ticks >> 8);
    g_low[0x46E] = (uint8_t)(ticks >> 16);
    g_low[0x46F] = (uint8_t)(ticks >> 24);
}

static void ivt_set_raw(int vec, uint16_t seg, uint16_t off)
{
    uint32_t a = (uint32_t)(vec & 0xFF) * 4u;
    g_low[a + 0] = (uint8_t)off;
    g_low[a + 1] = (uint8_t)(off >> 8);
    g_low[a + 2] = (uint8_t)seg;
    g_low[a + 3] = (uint8_t)(seg >> 8);
}

static void ivt_get_raw(int vec, uint16_t *seg, uint16_t *off)
{
    uint32_t a = (uint32_t)(vec & 0xFF) * 4u;
    if (off) *off = (uint16_t)(g_low[a] | (g_low[a + 1] << 8));
    if (seg) *seg = (uint16_t)(g_low[a + 2] | (g_low[a + 3] << 8));
}

static int is_bios_builtin(uint16_t seg, uint16_t off)
{
    return seg == IVT_SEG && off >= IVT_OFF_BASE &&
           off < IVT_OFF_BASE + 256;
}

static void lowmem_init(void)
{
    memset(g_low, 0, sizeof g_low);
    bda_kbd_init(g_low);                 /* 0040:001A/001C/001E.. buffer */
    g_low[0x449] = 0x03;                 /* video mode: text until INT 10h */
    g_low[0x44A] = 80;                   /* columns */
    g_low[0x44C] = 0x1000 & 0xFF; g_low[0x44D] = 0x1000 >> 8;
    g_low[0x463] = 0xD4; g_low[0x464] = 0x03; /* CRTC base 3D4h */
    for (int v = 0; v < 256; v++) ivt_set_raw(v, IVT_SEG, (uint16_t)(IVT_OFF_BASE + v));
}

/* ---- interrupts vectors ------------------------------------------------ */

static unsigned long g_kbd_events, g_kbd_makes, g_kbd_breaks;
static unsigned long g_kbd_to_bios, g_kbd_consumed;
static unsigned long g_timer_dispatches;
static unsigned long g_kbd_from_tick;
static unsigned long g_irq_unbalanced;
static unsigned long g_pic_eoi_count, g_pic_eoi_auto;
static int g_irq_eoi_done;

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
static int g_ovl_error;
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

static const char *ovl_basename(const char *name)
{
    const char *base = name;
    for (const char *q = name; *q; q++)
        if (*q == '\\' || *q == '/' || *q == ':') base = q + 1;
    return base;
}

static int same_ovl_name(int a, int b)
{
    return g_ovl[a].used && g_ovl[b].used &&
           !strcmp(ovl_basename(g_ovl[a].name), ovl_basename(g_ovl[b].name));
}

/* Where a file of the original game belongs, for error messages. */

static void overlays_parse(void)
{
    if (g_ovl_parsed || !g_cpu || !g_cpu->mem) return;
    g_ovl_parsed = 1;
    g_ovl_error = 0;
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
    }
    g_ovl_n = (int)count;

    /* Read each overlay file once (all descriptors for a basename share it).
       The game's overlay manager can rewrite descriptor names with a drive or
       root prefix ("C:\\GR.OVL"/"C:\\"); files live next to SIMEARTH.EXE, so
       resolve the basename under g_game_dir and keep the in-memory copy for
       the runtime's overlay_load relocation/byte loader. */
    for (int k = 0; k < (int)count; k++) {
        if (!g_ovl[k].used) continue;
        int seen = 0;
        for (int prev = 0; prev < k; prev++) {
            if (same_ovl_name(prev, k)) {
                g_ovl_file[k] = g_ovl_file[prev];
                g_ovl_file_len[k] = g_ovl_file_len[prev];
                seen = 1;
                break;
            }
        }
        if (seen) continue;
        const char *base = ovl_basename(g_ovl[k].name);
        FILE *f = open_game_dir_file_ci(base, "rb");
        if (!f) f = host_fopen(g_ovl[k].name, "rb");
        if (f) {
            long len = -1;
            if (fseek(f, 0, SEEK_END) == 0) len = ftell(f);
            if (len >= 0 && fseek(f, 0, SEEK_SET) == 0) {
                unsigned char *buf = (unsigned char *)malloc((size_t)(len > 0 ? len : 1));
                if (buf && fread(buf, 1, (size_t)(len > 0 ? len : 0), f) == (size_t)(len > 0 ? len : 0)) {
                    g_ovl_file[k] = buf;
                    g_ovl_file_len[k] = len;
                } else {
                    free(buf);
                }
            }
            fclose(f);
        }
        if (!g_ovl_file[k]) {
            char path[1024];
            game_file_path(base, path, sizeof path);
            host_error_print(HOST_ERR_GAME_FILE_MISSING, path,
                             "[OVL] ERROR: missing overlay file '%s' in '%s'\n",
                             base, g_game_dir);
            g_ovl_error = 1;
        }
    }

    /* Validate every unique overlay file against all its section descriptors.
       A final section in a file can end up to 16 bytes short of its declared
       paragraph-aligned length and is zero-padded by the loader (known
       originals are short by 2..10 bytes); anything shorter than
       declared_end - 15 is a truncated/invalid copy. */
    for (int k = 0; k < (int)count; k++) {
        if (!g_ovl[k].used) continue;
        int seen = 0;
        for (int prev = 0; prev < k; prev++)
            if (same_ovl_name(prev, k)) { seen = 1; break; }
        if (seen) continue;
        unsigned long max_end = 0;
        for (int j = 0; j < (int)count; j++) {
            if (!same_ovl_name(k, j)) continue;
            unsigned long end = (unsigned long)g_ovl[j].code_off + g_ovl[j].code_len;
            if (end > max_end) max_end = end;
        }
        if (!g_ovl_file[k]) continue;
        long need = (long)max_end - 15;
        if (need < 0) need = 0;
        if (g_ovl_file_len[k] < need) {
            char path[1024];
            game_file_path(ovl_basename(g_ovl[k].name), path, sizeof path);
            host_error_print(HOST_ERR_GAME_FILE_BAD, path,
                             "[OVL] ERROR: overlay file '%s' is truncated (%ld bytes, need at least %ld)\n",
                             ovl_basename(g_ovl[k].name), g_ovl_file_len[k], need);
            g_ovl_error = 1;
        }
    }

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
    if (g_ovl_error) {
        fprintf(stderr, "[OVL] ERROR: cannot load overlay %d (%s): overlay files are missing or invalid; aborting\n",
                idx, (idx >= 0 && idx < g_ovl_n) ? g_ovl[idx].name : "?");
        sim_terminate(1);
        return;
    }
    if (idx >= g_ovl_n || !g_ovl[idx].used) {
        fprintf(stderr, "[OVL] ERROR: bad overlay index %d\n", idx);
        sim_terminate(1);
        return;
    }
    OvDesc *d = &g_ovl[idx];
    if (!g_ovl_file[idx]) {
        fprintf(stderr, "[OVL] ERROR: overlay %d file %s not available\n", idx, d->name);
        sim_terminate(1);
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
    enhancements_dispatch_overlay_load(cpu, idx, d->name, d->seg,
                                       d->base_linear, d->code_len);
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

static uint16_t g_dta_seg = PSP_SEG, g_dta_off = 0x80;
static uint16_t g_alloc_next = 0x5FD0;   /* just above initial stack top 0x5FCD0 */
static int g_argc = 0;

/* ---- DOS find first/next (INT 21h 4E/4F) ------------------------------- */

#define MAX_FIND 256
static char g_find_names[MAX_FIND][64];
static unsigned long g_find_sizes[MAX_FIND];
static int g_find_count, g_find_idx;

static int dos_ci_eq(int a, int b)
{
    return tolower((unsigned char)a) == tolower((unsigned char)b);
}

static int dos_wild_match(const char *pat, const char *name)
{
    const char *p = pat, *n = name;
    while (*p) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return 1;
            for (; *n; n++)
                if (dos_wild_match(p, n)) return 1;
            return 0;
        }
        if (!*n) return 0;
        if (*p != '?' && !dos_ci_eq(*p, *n)) return 0;
        p++; n++;
    }
    return *n == 0;
}

static void dos_find_add_name(const char *name, unsigned long size)
{
    if (g_find_count >= MAX_FIND) return;
    if (save_txn_is_temp_name(name)) return;
    char up[64];
    int i = 0;
    for (; name[i] && i < (int)sizeof up - 1; i++) {
#ifdef _WIN32
        /* The second byte of a character can look like a lowercase letter. */
        if (IsDBCSLeadByte((BYTE)name[i]) && name[i + 1] && i + 2 < (int)sizeof up) {
            up[i] = name[i];
            i++;
            up[i] = name[i];
            continue;
        }
#endif
        up[i] = (char)toupper((unsigned char)name[i]);
    }
    up[i] = 0;
    strncpy(g_find_names[g_find_count], up, sizeof g_find_names[0] - 1);
    g_find_names[g_find_count][sizeof g_find_names[0] - 1] = 0;
    g_find_sizes[g_find_count] = size;
    g_find_count++;
}

static void dos_find_begin(const char *pattern)
{
    const char *base = strip_dos_path(pattern);
    if (!*base) base = "*.*";
    g_find_count = 0;
    g_find_idx = 0;
    /* Only the game's own file window asks, with "*.*", and for planets. */
    char where[HOST_PATH_MAX];
#ifdef _WIN32
    char utf8[HOST_PATH_MAX];
    if (save_player_path(base, utf8, sizeof utf8) && strcmp(utf8, base) &&
        host_path_to_native(utf8, where, sizeof where)) base = where;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(base, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            dos_find_add_name(fd.cFileName, (unsigned long)fd.nFileSizeLow);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    if (!save_dir_path(SAVE_DIR_PLAYER, where, sizeof where))
        strcpy(where, ".");
    DIR *d = opendir(where);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (!dos_wild_match(base, de->d_name)) continue;
            struct stat st;
            char path[HOST_PATH_MAX + 260];
            snprintf(path, sizeof path, "%s/%s", where, de->d_name);
            if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) continue;
            dos_find_add_name(de->d_name, (unsigned long)st.st_size);
        }
        closedir(d);
    }
#endif
    /* simple insertion sort by name for deterministic ordering */
    for (int i = 1; i < g_find_count; i++) {
        char nk[64]; unsigned long sk;
        strcpy(nk, g_find_names[i]); sk = g_find_sizes[i];
        int j = i - 1;
        while (j >= 0 && strcmp(g_find_names[j], nk) > 0) {
            strcpy(g_find_names[j + 1], g_find_names[j]);
            g_find_sizes[j + 1] = g_find_sizes[j];
            j--;
        }
        strcpy(g_find_names[j + 1], nk);
        g_find_sizes[j + 1] = sk;
    }
    trace_log("[DOS] find first '%s' -> %d matches\n", pattern, g_find_count);
}

static int dos_find_next(CPU *cpu)
{
    if (g_find_idx >= g_find_count) return 0;
    const char *name = g_find_names[g_find_idx];
    unsigned long size = g_find_sizes[g_find_idx];
    g_find_idx++;
    /* MS-DOS 2.x/3.x search DTA layout (offsets from DTA start) */
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x15), 0x00); /* normal attr */
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x16), 0);
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x17), 0);
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x18), 0);
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x19), 0);
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1A), (uint8_t)(size & 0xFF));
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1B), (uint8_t)((size >> 8) & 0xFF));
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1C), (uint8_t)((size >> 16) & 0xFF));
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1D), (uint8_t)((size >> 24) & 0xFF));
    int i = 0;
    for (; name[i] && i < 12; i++)
        mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1E + i), (uint8_t)name[i]);
    mem_write8(cpu, g_dta_seg, (uint16_t)(g_dta_off + 0x1E + i), 0);
    return 1;
}

/* ---- DOS INT 21h ------------------------------------------------------- */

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
    enhancements_dispatch_dos_int21(cpu, ENH_PHASE_ENTER, cpu->ah);
    uint8_t ah = cpu->ah;
    switch (ah) {
        case 0x00:
        case 0x4C:
            trace_recent("terminate");
            fprintf(stderr, "[DOS] terminate (%02X) code=%d\n", ah, cpu->al);
#ifdef RECOMP_TRACE
            /* 4096 names: only useful after an error or in a trace. */
            if (cpu->al || trace_enabled()) recomp_trace_dump("dos terminate");
#endif
            cpu->halted = 1;
            sim_terminate(cpu->al);
            break;
        case 0x01:
        case 0x07:
        case 0x08: {
            /* blocking char input through the BIOS keyboard buffer */
            int key = kbd_get_blocking(cpu);
            uint8_t ch = (uint8_t)key;
            cpu->al = ch;
            if (ah == 0x01) fputc(ch, stdout);
            break;
        }
        case 0x02:
            trace_log("[DOS] char out '%c'\n", (char)cpu->dl);
            break;
        case 0x06:              /* the game only beeps with it, in text fields */
            if (cpu->dl == 0xFF) trace_log("[DOS] unhandled INT 21h AH=06 input\n");
            else trace_log("[DOS] char out %02X\n", cpu->dl);
            cpu->al = cpu->dl == 0xFF ? 0 : cpu->dl;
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
            int key = kbd_get_blocking(cpu);
            uint8_t ch = (uint8_t)key;
            mem_write8(cpu, cpu->ds, cpu->dx + 1, 1);
            mem_write8(cpu, cpu->ds, cpu->dx + 2, ch);
            mem_write8(cpu, cpu->ds, cpu->dx + 3, 0x0D);
            cpu->dx = (uint16_t)a;
            (void)max;
            break;
        }
        case 0x0B: {
            keyboard_irq_poll(cpu, "dos");
            uint16_t key;
            cpu->al = bda_kbd_peek(g_low, &key) ? 0xFF : 0x00;
            break;
        }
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
            ivt_set_raw(vec, cpu->ds, cpu->dx);
            trace_log("[DOS] set vector %02X -> %04X:%04X\n", vec, cpu->ds, cpu->dx);
            break;
        }
        case 0x2F:
            cpu->bx = g_dta_off;
            cpu->es = g_dta_seg;
            break;
        case 0x35: {
            uint16_t off, seg;
            ivt_get_raw(cpu->al, &seg, &off);
            cpu->bx = off;
            cpu->es = seg;
            break;
        }
        case 0x2A: {
            time_t t = guest_time();
            struct tm *tm = localtime(&t);
            cpu->cx = (uint16_t)(tm->tm_year + 1900);
            cpu->dx = (uint16_t)(((tm->tm_mon + 1) << 8) | tm->tm_mday);
            cpu->al = (uint8_t)tm->tm_wday;
            break;
        }
        case 0x2C: {
            time_t t = guest_time();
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
            SaveTxn *save = NULL;
            FILE *f;
            if (save_target_begin(name, 1, &save)) {
                f = save ? save_txn_file(save) : NULL;
            } else {
                maybe_backup_pla_before_open(name, 1);
                errno = 0;
                f = open_game_file(name, "wb+");
                if (!f) report_snapshot_failure(name);
            }
            trace_log("[DOS] create '%s' -> %s\n", name, f ? "ok" : "fail");
            if (!f) {
                dos_fail(cpu, 3);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_CREATE, name, 0, 0, -1, 0, 0);
                break;
            }
            int h = fh_alloc(f);
            if (h < 0) {
                if (save) (void)save_txn_end(save);
                else fclose(f);
                dos_fail(cpu, 4);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_CREATE, name, 0, 0, -1, 0, 0);
                break;
            }
            if (save) fh_attach_save(h, save, name);
            cpu->ax = (uint16_t)h;
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_CREATE, name,
                                           (uint16_t)h, 0, h, 1, 0);
            break;
        }
        case 0x3D: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            int access = cpu->al & 3;
            const char *mode = access == 0 ? "rb" : "r+b";
            SaveTxn *save = NULL;
            uint8_t *planet = NULL;
            FILE *f = NULL;
            if (access != 0 && save_target_begin(name, 0, &save)) {
                f = save ? save_txn_file(save) : NULL;
            } else {
                if (access != 0) maybe_backup_pla_before_open(name, 0);
                if (access != 0 || !load_target_open(cpu, name, &planet))
                    f = open_game_file(name, mode);
            }
            if (!f && access == 2) {
                /* The guest opens its read-only resource files with DOS
                   read/write access (mode 2), so allow a read-only fallback to
                   the game directory for plain relative names.  Do not do that
                   for O_WRONLY opens (mode 1): the CRT's O_CREAT|O_EXCL probe
                   opens snapN.pcx write-only and must not see a same-named file
                   in the original game directory, and a write-intent open must
                   never resolve there.  Drive/path-qualified names are writes
                   to cwd save/snapshot outputs and likewise stay cwd-only. */
                int plain = name[0] != 0 && name[1] != ':' &&
                            !strchr(name, '\\') && !strchr(name, '/') &&
                            !strstr(name, "..") && !has_pla_extension(name);
                if (plain) f = open_game_file(name, "rb");
            }
            trace_recent(ah==0x3C?"create":"open");
            trace_log("[DOS] open '%s' mode=%d -> %s\n", name, cpu->al,
                      f || planet ? "ok" : "fail");
#ifdef RECOMP_TRACE
            if (trace_enabled() && strstr(name, "falloc")) recomp_trace_dump("falloc open");
#endif
            if (!f && !planet) {
                dos_fail(cpu, 2);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_OPEN, name, 0, 0, -1, 0, cpu->al);
                break;
            }
            int h = fh_alloc(f);
            if (h < 0) {
                if (save) (void)save_txn_end(save);
                else if (f) fclose(f);
                free(planet);
                dos_fail(cpu, 4);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_OPEN, name, 0, 0, -1, 0, cpu->al);
                break;
            }
            if (save) fh_attach_save(h, save, name);
            g_fh_load[h].data = planet;
            g_fh_load[h].pos = 0;
            cpu->ax = (uint16_t)h;
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_OPEN, name,
                                           (uint16_t)h, 0, h, 1, cpu->al);
            break;
        }
        case 0x3E: {
            int h = cpu->bx;
            int is_save = h >= 5 && h < MAXFH && g_fh_save[h] != NULL;
            int closed = fh_close(h);
            if (is_save)
                trace_log("[DOS] close save h=%d -> %s\n", h,
                          closed ? "ok" : "incomplete");
            if (closed) dos_ok(cpu);
            else dos_fail(cpu, 5);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_CLOSE, NULL,
                                           (uint16_t)h, 0, closed ? 0 : -1,
                                           closed, 0);
            break;
        }
        case 0x3F: {
            int h = cpu->bx;
            unsigned cnt = cpu->cx;
            uint32_t a = seg_off(cpu->ds, cpu->dx);
            FILE *f = fh_get(h);
            long got = 0;
            if (h == 0) {
                int key = kbd_get_blocking(cpu);
                if (a < MEM_SIZE) mem_write8(cpu, cpu->ds, (uint16_t)(cpu->dx), (uint8_t)key);
                got = 1;
            } else if (fh_load(h)) {
                got = (long)PLA_FILE_SIZE - g_fh_load[h].pos;
                if (got > (long)cnt) got = (long)cnt;
                if (got < 0 || a + (uint32_t)got > MEM_SIZE) got = 0;
                memcpy(cpu->mem + a, fh_load(h) + g_fh_load[h].pos, (size_t)got);
                g_fh_load[h].pos += got;
            } else if (f) {
                got = (long)fread(cpu->mem + a, 1, cnt, f);
            }
            if (got < 0) got = 0;
            cpu->ax = (uint16_t)got;
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_READ, NULL,
                                           (uint16_t)h, cnt, got, 1, 0);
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
                    LogLine l;
                    l.n = 0;
                    log_line_add(&l, h == 1 ? "[DOS] write h=1: " : "[DOS] write h=2: ");
                    for (unsigned i = 0; i < cnt; i++) {
                        uint8_t c = cpu->mem[a + i];
                        int shown = c >= 32 || c == '\n' || c == '\r' || c == '\t';
                        char s[2] = { shown ? (char)c : '.', 0 };
                        log_line_add(&l, s);
                    }
                    log_line_end(&l);
                }
                fwrite(cpu->mem + a, 1, cnt, stdout);
                put = (long)cnt;
            } else if (h >= 5 && h < MAXFH && g_fh_save[h]) {
                put = save_txn_write(g_fh_save[h], cpu->mem + a, cnt);
                int writing = g_fh[h] != NULL;
                g_fh[h] = save_txn_file(g_fh_save[h]);
                if (writing && !g_fh[h] && put)     /* it is complete */
                    save_service_report_copies(save_txn_dest(g_fh_save[h]));
            } else if (f) {
                put = (long)fwrite(cpu->mem + a, 1, cnt, f);
            }
            if (trace_enabled() && h >= 5 && put != (long)cnt)
                trace_log("[DOS] write h=%d req=%u -> %ld\n", h, cnt, put);
            cpu->ax = (uint16_t)put;
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_WRITE, NULL,
                                           (uint16_t)h, cnt, put, 1, 0);
            break;
        }
        case 0x41: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            if (g_failed_save_name[0] && ascii_ieq(name, g_failed_save_name)) {
                g_failed_save_name[0] = 0;
                trace_recent("delete");
                trace_log("[DOS] delete '%s' -> ignored after failed save\n",
                          name);
                dos_ok(cpu);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_DELETE, name,
                                               0, 0, 0, 1, 0);
                break;
            }
            int map_kind = 0;
            char mapped[HOST_PATH_MAX];
            if (file_dialog_lookup_mapping(name, &map_kind, mapped,
                                           sizeof mapped)) {
                int removed = host_remove(mapped);
                trace_recent("delete");
                trace_log("[DOS] delete dialog '%s' -> '%s' -> %s\n",
                          name, mapped, removed ? "ok" : "fail");
                if (!removed) dos_fail(cpu, 2);
                else dos_ok(cpu);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_DELETE, name,
                                               0, 0, removed ? 0 : -1,
                                               removed ? 1 : 0, 0);
                break;
            }
            char utf8[GUEST_PATH_UTF8];
            guest_path_utf8(name, utf8, sizeof utf8);
            char *base = utf8 + (strip_dos_path(utf8) - utf8);
            char planet[HOST_PATH_MAX], why[300];
            if (has_pla_extension(base))
                base = save_player_path(base, planet, sizeof planet) ? planet : NULL;
            if (base) host_path_match_case(base);
            if (base == planet && !save_path_check(planet, g_game_dir, why, sizeof why))
                base = NULL;
            /* only touch the cwd copy; never delete from the game dir */
            int removed = base && *base && host_remove(base);
            trace_recent("delete");
            trace_log("[DOS] delete '%s' (cwd '%s') -> %s\n", name, base ? base : "",
                      removed ? "ok" : "fail");
            if (!removed) dos_fail(cpu, 2);
            else dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_DELETE, name,
                                           0, 0, removed ? 0 : -1,
                                           removed ? 1 : 0, 0);
            break;
        }
        case 0x42: {
            int h = cpu->bx;
            FILE *f = fh_get(h);
            uint8_t whence_al = cpu->al;
            uint8_t *planet = fh_load(h);
            if (!f && !planet) {
                dos_fail(cpu, 6);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_SEEK, NULL,
                                               (uint16_t)h, 0, -1, 0, whence_al);
                break;
            }
            long off = (long)(int32_t)(((uint32_t)cpu->cx << 16) | cpu->dx);
            int whence = (whence_al == 0) ? SEEK_SET : (whence_al == 1) ? SEEK_CUR : SEEK_END;
            if (planet)
                off += whence == SEEK_CUR ? g_fh_load[h].pos
                     : whence == SEEK_END ? (long)PLA_FILE_SIZE : 0;
            if (planet ? off < 0 : fseek(f, off, whence) != 0) {
                dos_fail(cpu, 2);
                enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_SEEK, NULL,
                                               (uint16_t)h, 0, -1, 0, whence_al);
                break;
            }
            long pos = planet ? (g_fh_load[h].pos = off) : ftell(f);
            cpu->ax = (uint16_t)(pos & 0xFFFF);
            cpu->dx = (uint16_t)(((unsigned long)pos >> 16) & 0xFFFF);
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_SEEK, NULL,
                                           (uint16_t)h, 0, pos, 1, whence_al);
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
        case 0x3B: {
            char name[512];
            read_dos_string(cpu, cpu->ds, cpu->dx, name, sizeof name);
            trace_log("[DOS] chdir '%s' -> ok\n", name);
            dos_ok(cpu);
            enhancements_dispatch_dos_file(cpu, ENH_DOS_FILE_CHDIR, name,
                                           0, 0, 0, 1, 0);
            break;
        }
        case 0x4E:
        case 0x4F: {
            char pat[512];
            pat[0] = '\0';
            if (ah == 0x4E) {
                read_dos_string(cpu, cpu->ds, cpu->dx, pat, sizeof pat);
                dos_find_begin(pat);
            }
            int found = dos_find_next(cpu);
            if (found) dos_ok(cpu);
            else dos_fail(cpu, 18);
            enhancements_dispatch_dos_file(
                cpu,
                (ah == 0x4E) ? ENH_DOS_FILE_FIND_FIRST : ENH_DOS_FILE_FIND_NEXT,
                (ah == 0x4E) ? pat : NULL, 0, 0, found ? 0 : -1,
                found ? 1 : 0, 0);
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
    enhancements_dispatch_dos_int21(cpu, ENH_PHASE_EXIT, ah);
}

/* ---- BIOS / mouse / timer --------------------------------------------- */

static uint8_t g_video_mode = 0x03;

/* INT 33h device ranges (functions 7/8).  g_mouse_range_set is nonzero once
 * the guest has programmed them after a driver reset. */
static int g_mx_min, g_mx_max = 639, g_my_min, g_my_max = 199;
static int g_mouse_range_set;

/* DGROUP inclusive right/bottom of the guest's screen clip rectangle
 * (9C6A left, 9C6C top, 9C6E right, 9C70 bottom).  fn_17AC8 fills it once
 * during graphics init; every window and cursor draw is clipped to it. */
#define SCREEN_CLIP_RIGHT_OFF  0x9C6Eu
#define SCREEN_CLIP_BOTTOM_OFF 0x9C70u
/* Scanline -> plane offset table; the guest's fill patterns follow it. */
#define LINE_TABLE_OFF  0x7FF4u
#define LINE_TABLE_ROWS 480
/* GLOBE.OVL caches its point list of plane offsets in rtglobe.dat: CRT file
 * handle (0 = create it) and "list written" flag. */
#define GLOBE_LIST_FD_OFF     0x1E92u
#define GLOBE_LIST_CACHED_OFF 0x1F08u
/* Far pointer to the guest's list of clickable regions: a count word, then
 * 18-byte entries holding left/top/right/bottom, a handler and an id (+0Ch). */
#define MOUSE_REGIONS_PTR_OFF 0x9686u
#define MOUSE_REGION_SIZE     18
#define MOUSE_REGION_SCREEN   0xFF00u  /* catch-all that window drags rely on */
/* Margin fn_16A7A leaves between the canvas size and the INT 33h maximum. */
#define MOUSE_RANGE_MARGIN 4

void runtime_set_virtual_resolution(int w, int h)
{
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    if (w == 0 || h == 0) { w = 0; h = 0; }
    g_virtual_w = w;
    g_virtual_h = h;
}

uint16_t recomp_row_start(CPU *cpu, uint16_t seg, uint16_t index2)
{
    int row = index2 >> 1;
    if (row >= LINE_TABLE_ROWS && row < mem_read16(cpu, cpu->ss, 0x7FAC))
        return (uint16_t)(row * mem_read16(cpu, cpu->ss, 0x7FAE));
    return mem_read16(cpu, seg, (uint16_t)(LINE_TABLE_OFF + index2));
}

void runtime_get_virtual_resolution(int *w, int *h)
{
    if (w) *w = g_virtual_w;
    if (h) *h = g_virtual_h;
}

/* The catch-all region is registered once with the startup screen size, and a
 * press outside every region is dropped: title bars beyond it would be dead. */
static void mouse_screen_region_resize(CPU *cpu, uint16_t ds, int w, int h)
{
    uint16_t off = mem_read16(cpu, ds, MOUSE_REGIONS_PTR_OFF);
    uint16_t seg = mem_read16(cpu, ds, MOUSE_REGIONS_PTR_OFF + 2);
    if (!seg) return;
    int n = mem_read8(cpu, seg, off);
    for (int i = 0; i < n; i++) {
        uint16_t e = (uint16_t)(off + 2 + i * MOUSE_REGION_SIZE);
        if (mem_read16(cpu, seg, (uint16_t)(e + 12)) != MOUSE_REGION_SCREEN)
            continue;
        mem_write16(cpu, seg, (uint16_t)(e + 4), (uint16_t)(w - 1));
        mem_write16(cpu, seg, (uint16_t)(e + 6), (uint16_t)(h - 1));
    }
}

/* Rebuild the guest's EGA geometry globals and line-offset table in the main
 * DGROUP.  Called after every BIOS mode set and when the host expands or
 * shrinks the virtual UI canvas for a resized window. */
static void apply_virtual_resolution_to_ds(CPU *cpu, uint16_t ds)
{
    int w = g_virtual_w, h = g_virtual_h;
    const char *s = getenv("SIMEARTH_VIRTUAL_RES");
    if (s && *s) {
        int ew = 0, eh = 0;
        if (sscanf(s, "%dx%d", &ew, &eh) == 2) { w = ew; h = eh; }
    }
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
    uint8_t mode = video_get_mode();
    if (mode != 0x10 && mode != 0x12) return;
    int use_virtual = 1;
    int stride = w / 8;
    if (w <= 0 || h <= 0 || (w == nw && h == nh)) {
        use_virtual = 0;
    } else if ((w & 7) != 0 || w < nw || h < nh ||
               stride <= 0 || stride > 255 || w > 2040 || h > 650 ||
               (long)stride * h > 65536L ||
               (long)stride * (h - 1) >= 65536L) {
        trace_log("[VIDEO] ignoring virtual UI %dx%d (native %dx%d) limits\n",
                  w, h, nw, nh);
        use_virtual = 0;
    }
    if (!use_virtual) {
        w = nw; h = nh; stride = nw / 8;
    }
    g_recomp_track_fn = use_virtual;
    video_set_custom_size(w, h, stride);
    mem_write16(cpu, ds, 0x7FAA, (uint16_t)w);
    mem_write16(cpu, ds, 0x7FAC, (uint16_t)h);
    mem_write16(cpu, ds, 0x7FAE, (uint16_t)stride);
    uint16_t tabseg = mem_read16(cpu, ds, 0x7FA6);
    for (int y = 0; y < h && y < LINE_TABLE_ROWS; y++)
        mem_write16(cpu, tabseg, (uint16_t)(LINE_TABLE_OFF + 2 * y),
                    (uint16_t)(y * stride));
    /* The guest derives these bounds from the canvas size only at startup, so
     * a live resize has to refresh them or windows and the cursor stay
     * confined to the old area. */
    mem_write16(cpu, ds, SCREEN_CLIP_RIGHT_OFF, (uint16_t)(w - 1));
    mem_write16(cpu, ds, SCREEN_CLIP_BOTTOM_OFF, (uint16_t)(h - 1));
    mouse_screen_region_resize(cpu, ds, w, h);
    if (g_mouse_range_set) {
        g_mx_max = w - MOUSE_RANGE_MARGIN;
        g_my_max = h - MOUSE_RANGE_MARGIN;
    }
    trace_log("[VIDEO] %s UI %dx%d stride=%d (native %dx%d)\n",
              use_virtual ? "virtual" : "native", w, h, stride, nw, nh);
}

static void guest_far_call(CPU *cpu, uint16_t seg, uint16_t off)
{
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
}

/* ---- Centered dialogs ---------------------------------------------------
 * Dialog templates carry fixed positions laid out around the middle of a
 * 640x350 screen.  On a larger canvas a dialog is moved to the real middle
 * when it opens, and its template is restored when it closes so the shift is
 * neither accumulated nor saved with the window layout. */
#define WINDOW_SEG          0x4B2Du
#define WINDOW_TABLE_OFF    0x0800u  /* per window: far template pointer, ... */
#define WINDOW_ENTRY_SIZE   0x1D
#define WINDOW_STATE        4        /* bit 0: open */
#define WINDOW_COUNT_OFF    0x6182u
#define WINDOW_MAX          64
#define WINDOWS_LOADED_OFF  0xA400u  /* DGROUP: templates are final */
#define TEMPLATE_FLAGS      0x02
#define TEMPLATE_RECT       0x14     /* left, top, right, bottom */
#define TEMPLATE_ANCHORS    0x1C     /* one byte per edge */
#define TFLAG_DRAGGABLE     0x0080u
#define TFLAG_MODAL         0x0100u
#define ANCHOR_SCREEN       0x64     /* edge is an absolute coordinate */

typedef struct {
    uint8_t moved;         /* the template currently holds x, y */
    uint8_t rects_shifted; /* so do the resolved item rectangles */
    int16_t x, y, home_x, home_y;
} DialogShift;
static DialogShift g_dialog_shift[WINDOW_MAX];

/* Locate the frame item of a dialog's template.  Movable windows keep the
 * position the player gave them, and palettes/popups anchored to something
 * other than the screen are placed by the guest: neither is centered. */
static int dialog_template(CPU *cpu, int id, uint16_t *seg, uint16_t *item)
{
    int n = mem_read16(cpu, WINDOW_SEG, WINDOW_COUNT_OFF);
    if (id < 0 || id >= n || id >= WINDOW_MAX) return 0;
    uint16_t w = (uint16_t)(WINDOW_TABLE_OFF + id * WINDOW_ENTRY_SIZE);
    uint16_t off = mem_read16(cpu, WINDOW_SEG, w);
    uint16_t s = mem_read16(cpu, WINDOW_SEG, (uint16_t)(w + 2));
    if (!s) return 0;
    uint16_t e = (uint16_t)(off + mem_read16(cpu, s, (uint16_t)(off + 2)));
    uint16_t flags = mem_read16(cpu, s, (uint16_t)(e + TEMPLATE_FLAGS));
    uint16_t a = (uint16_t)(e + TEMPLATE_ANCHORS);
    if (!(flags & TFLAG_MODAL) && (flags & TFLAG_DRAGGABLE)) return 0;
    if (mem_read8(cpu, s, a) != ANCHOR_SCREEN ||
        mem_read8(cpu, s, (uint16_t)(a + 1)) != ANCHOR_SCREEN ||
        mem_read8(cpu, s, (uint16_t)(a + 2)) != 0 ||   /* width */
        mem_read8(cpu, s, (uint16_t)(a + 3)) != 1)     /* height */
        return 0;
    *seg = s;
    *item = e;
    return 1;
}

static int dialog_is_open(CPU *cpu, int id)
{
    return mem_read8(cpu, WINDOW_SEG,
                     (uint16_t)(WINDOW_TABLE_OFF + id * WINDOW_ENTRY_SIZE +
                                WINDOW_STATE)) & 1;
}

static int any_dialog_open(CPU *cpu)
{
    uint16_t seg, item;
    if (!mem_read16(cpu, GUEST_MAIN_STACK_SEG, WINDOWS_LOADED_OFF)) return 0;
    for (int id = 0; id < WINDOW_MAX; id++)
        if (dialog_template(cpu, id, &seg, &item) && dialog_is_open(cpu, id))
            return 1;
    return 0;
}

/* Put a shifted template back unless the player dragged the dialog since. */
static void dialog_restore(CPU *cpu, int id, uint16_t seg, uint16_t item)
{
    DialogShift *d = &g_dialog_shift[id];
    uint16_t r = (uint16_t)(item + TEMPLATE_RECT);
    if (d->moved && (int16_t)mem_read16(cpu, seg, r) == d->x &&
        (int16_t)mem_read16(cpu, seg, (uint16_t)(r + 2)) == d->y) {
        mem_write16(cpu, seg, r, (uint16_t)d->home_x);
        mem_write16(cpu, seg, (uint16_t)(r + 2), (uint16_t)d->home_y);
    }
    d->moved = 0;
}

static void dialog_center(CPU *cpu, int id, uint16_t seg, uint16_t item)
{
    int nw = 640, nh = 350;
    video_get_native_size(&nw, &nh);
    int w = mem_read16(cpu, GUEST_MAIN_STACK_SEG, 0x7FAA);
    int h = mem_read16(cpu, GUEST_MAIN_STACK_SEG, 0x7FAC);
    if (w <= nw && h <= nh) return;
    DialogShift *d = &g_dialog_shift[id];
    uint16_t r = (uint16_t)(item + TEMPLATE_RECT);
    d->home_x = (int16_t)mem_read16(cpu, seg, r);
    d->home_y = (int16_t)mem_read16(cpu, seg, (uint16_t)(r + 2));
    int x = (w - (int16_t)mem_read16(cpu, seg, (uint16_t)(r + 4))) / 2;
    int y = (h - (int16_t)mem_read16(cpu, seg, (uint16_t)(r + 6))) / 2;
    /* Keep the byte column and dither phase the dialog was drawn for. */
    x += (d->home_x - x) & 7;
    y += (d->home_y - y) & 1;
    d->x = (int16_t)x;
    d->y = (int16_t)y;
    d->moved = 1;
    d->rects_shifted = 1;
    mem_write16(cpu, seg, r, (uint16_t)x);
    mem_write16(cpu, seg, (uint16_t)(r + 2), (uint16_t)y);
}

/* The guest looks up item rectangles of some dialogs just before opening them
 * (the copy-protection answer field), so those have to be centered already. */
static void dialog_resolve_closed(CPU *cpu, int id, uint16_t seg, uint16_t item)
{
    DialogShift *d = &g_dialog_shift[id];
    dialog_restore(cpu, id, seg, item);
    int stale = d->rects_shifted;
    d->rects_shifted = 0;
    dialog_center(cpu, id, seg, item);
    if (!d->moved && !stale) return;
    CPU saved = *cpu;
    push16(cpu, (uint16_t)id);
    guest_far_call(cpu, 0x1B26, 0x00D1);   /* fn_1B331: resolve item rects */
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
    dialog_restore(cpu, id, seg, item);
}

static void dialog_center_poll(CPU *cpu, const char *fn)
{
    int open = !strcmp(fn, "fn_1B82E");              /* open window */
    int lookup = !strcmp(fn, "fn_1C09B");            /* get item rectangle */
    if (!open && !lookup && strcmp(fn, "fn_1B9B4") != 0) return;  /* close */
    if (!mem_read16(cpu, GUEST_MAIN_STACK_SEG, WINDOWS_LOADED_OFF)) return;
    uint16_t arg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    int id = (lookup || (arg & 0xFF00)) ? arg >> 8 : arg;
    uint16_t seg, item;
    if (!dialog_template(cpu, id, &seg, &item)) return;
    if ((open || lookup) && dialog_is_open(cpu, id)) return;
    if (lookup) {
        dialog_resolve_closed(cpu, id, seg, item);
        return;
    }
    dialog_restore(cpu, id, seg, item);
    if (open) dialog_center(cpu, id, seg, item);
}

/* A resize crops or exposes parts of windows that the guest believes are
 * already painted, so it has to repaint the whole desktop.  That is only safe
 * at the top of its event loop, not from whichever call polled the host. */
static int g_canvas_repaint_pending;
/* Resizes wait for an open dialog: it could not be moved, so a smaller canvas
 * might put its buttons out of reach.  They also wait for a live window drag,
 * whose buffers are sized for the current canvas.  Meanwhile the host scales
 * the old canvas to the window. */
static int g_canvas_resize_deferred;

#define EVENT_LOOP_BUSY_OFF  0x10D4u  /* nonzero inside menus, drags, dialogs */

/* Drop the globe's cached list so the next draw rebuilds it for the new row
 * stride.  The guest keeps the finished file open read-only, so it has to be
 * closed for fn_0E38E to create it again. */
static void globe_list_invalidate(CPU *cpu)
{
    uint16_t fd = mem_read16(cpu, cpu->ds, GLOBE_LIST_FD_OFF);
    if (!fd) return;
    push16(cpu, fd);
    guest_far_call(cpu, 0x2444, 0x0FE6);   /* fn_25426: CRT close */
    (void)pop16(cpu);
    mem_write16(cpu, cpu->ds, GLOBE_LIST_FD_OFF, 0);
    mem_write16(cpu, cpu->ds, GLOBE_LIST_CACHED_OFF, 0);
}

static void canvas_repaint_poll(CPU *cpu, const char *fn)
{
    if (!(g_canvas_repaint_pending || g_canvas_resize_deferred) ||
        strcmp(fn, EVENT_LOOP_FN) != 0)
        return;
    if (cpu->ds != GUEST_MAIN_STACK_SEG ||
        mem_read16(cpu, cpu->ds, EVENT_LOOP_BUSY_OFF) != 0)
        return;
    if (g_canvas_resize_deferred) runtime_apply_virtual_resolution(cpu);
    if (!g_canvas_repaint_pending) return;
    g_canvas_repaint_pending = 0;
    CPU saved = *cpu;
    guest_far_call(cpu, 0x1692, 0x02A5);   /* fn_16BC5: hide the cursor */
    guest_far_call(cpu, 0x194B, 0x03EA);   /* fn_1989A: window clip regions */
    globe_list_invalidate(cpu);
    push16(cpu, 0);
    guest_far_call(cpu, 0x048D, 0x000C);   /* fn_048DC(0): globe point list */
    (void)pop16(cpu);
    video_clear_workspace();
    guest_far_call(cpu, 0x048D, 0x0988);   /* fn_05258: repaint all windows */
    guest_far_call(cpu, 0x1692, 0x01E8);   /* fn_16B08: show the cursor */
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
    trace_log("[VIDEO] repainted desktop after canvas resize\n");
}

static void virtual_resolution_override(CPU *cpu)
{
    if (cpu) apply_virtual_resolution_to_ds(cpu, GUEST_MAIN_STACK_SEG);
}

void runtime_apply_virtual_resolution(CPU *cpu)
{
    if (!cpu) return;
    uint16_t ds = GUEST_MAIN_STACK_SEG;
    g_canvas_resize_deferred = g_drag.screen != NULL || any_dialog_open(cpu);
    if (g_canvas_resize_deferred) return;
    uint16_t old_w = mem_read16(cpu, ds, 0x7FAA);
    uint16_t old_h = mem_read16(cpu, ds, 0x7FAC);
    apply_virtual_resolution_to_ds(cpu, ds);
    if (mem_read16(cpu, ds, 0x7FAA) != old_w ||
        mem_read16(cpu, ds, 0x7FAC) != old_h)
        g_canvas_repaint_pending = 1;
}

static void bios_int10_impl(CPU *cpu)
{
    uint8_t old_mode = g_video_mode;
    enhancements_dispatch_bios_int10(cpu, ENH_PHASE_ENTER);
    switch (cpu->ah) {
        case 0x00:
            g_video_mode = cpu->al;
            g_low[0x449] = cpu->al;
            g_low[0x44A] = (cpu->al == 0x13 || cpu->al == 0x0D) ? 40 : 80;
            video_set_mode(cpu->al);
            virtual_resolution_override(cpu);
            enhancements_dispatch_video_mode(cpu, old_mode, cpu->al);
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
            if (cpu->al == 0x30) {
                /* Get font information (INT 10h AH=11h AL=30h): return a far
                 * pointer to a BIOS ROM font in ES:BP, bytes/char in CX and
                 * screen rows - 1 in DL.  The lifted game asks for BH=3 (ROM
                 * 8x8) and BH=2 (ROM 8x14) and reads glyphs directly from the
                 * returned pointer; without this it rendered garbage glyphs. */
                uint16_t fseg = 0xC100; /* 8x14 font copy in C100:0000 */
                unsigned fheight = 14;
                unsigned rows;
                switch (cpu->bh & 0x07) {
                    case 0: /* INT 1Fh pointer (8x8 lower half) */
                    case 3: fseg = 0xC200; fheight = 8; break;
                    case 4: fseg = 0xC200; fheight = 8; /* 8x8 upper half */ break;
                    case 5: /* ROM alternate 8x14 */
                    case 7: /* ROM alternate 8x14 */
                    case 2: fseg = 0xC100; fheight = 14; break;
                    case 6: fseg = 0xC000; fheight = 16; break;
                    case 1: /* current font */
                    default:
                        if (g_video_mode == 0x03 || g_video_mode == 0x02 ||
                            g_video_mode == 0x07) { fseg = 0xC000; fheight = 16; }
                        else if (g_video_mode == 0x10 || g_video_mode == 0x12 ||
                                 g_video_mode == 0x0F || g_video_mode == 0x11) { fseg = 0xC100; fheight = 14; }
                        else { fseg = 0xC200; fheight = 8; }
                        break;
                }
                rows = (g_video_mode == 0x03 || g_video_mode == 0x02 || g_video_mode == 0x07) ? 25
                     : (g_video_mode == 0x10 || g_video_mode == 0x0F) ? (350 / fheight)
                     : (g_video_mode == 0x11 || g_video_mode == 0x12) ? (480 / fheight)
                     : (g_video_mode == 0x13 || g_video_mode == 0x0D) ? (200 / fheight)
                     : (g_video_mode == 0x0E) ? (200 / fheight) : (350 / fheight);
                if (rows < 1) rows = 1;
                cpu->es = fseg;
                cpu->bp = (cpu->bh & 7) == 4 ? 0x0400 : 0x0000;
                cpu->cx = (uint16_t)fheight;
                cpu->dl = (uint8_t)(rows - 1);
            } else {
                trace_log("[INT10] chargen AH=11 AL=%02X\n", cpu->al);
            }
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
    enhancements_dispatch_bios_int10(cpu, ENH_PHASE_EXIT);
}

static void (*g_input_poll_hook)(CPU *cpu);
void runtime_set_input_poll_hook(void (*hook)(CPU *cpu)) { g_input_poll_hook = hook; }

static void bios_int16_impl(CPU *cpu)
{
    uint16_t key;
    if (g_input_poll_hook && !g_in_irq_dispatch) g_input_poll_hook(cpu);
    /* Service a pending host wheel request at the guest's keyboard-poll
     * point: this is the UI event loop's safe boundary, not inside an active
     * text/graphics redraw where shared DGROUP draw state would be reentered. */
    if (g_host_wheel_pending && !g_poll_in_progress && !g_in_irq_dispatch)
        mouse_wheel_poll(cpu);
    enhancements_dispatch_bios_int16(cpu, ENH_PHASE_ENTER);
    if (cpu->ah == 0x01 || cpu->ah == 0x11) {
        /* Peek the BIOS keyboard ring; a peeked key stays until AH=00/10. */
        keyboard_irq_poll(cpu, "int16");
        if (bda_kbd_peek(g_low, &key)) { cpu->ax = key; cpu->flags &= ~FLAG_ZF; }
        else { cpu->ax = 0; cpu->flags |= FLAG_ZF; }
#ifndef SIMEARTH_SELFTEST
        if (cpu->flags & FLAG_ZF) {
            /* Uncapped speed bypasses the idle throttle entirely. */
            if (++g_idle_kbd_streak >= IDLE_KBD_STREAK &&
                mem_read16(cpu, ULTRA_DGROUP_SEG, ULTRA_SPEED_CODE_OFF) !=
                    UNCAPPED_SPEED_CODE)
                idle_rate_sleep(cpu); /* cap spin-wait polling of the key check */
        } else {
            g_idle_kbd_streak = 0;
        }
#endif
    } else if (cpu->ah == 0x00 || cpu->ah == 0x10) {
        cpu->ax = (uint16_t)kbd_get_blocking(cpu);
        cpu->flags &= ~FLAG_ZF;
    } else if (cpu->ah == 0x02) {
        cpu->al = g_low[0x417];
    } else if (cpu->ah == 0x12) {
        cpu->al = (uint8_t)(g_low[0x417] & 0x73);
    } else {
        trace_log("[INT16] unhandled AH=%02X\n", cpu->ah);
    }
    enhancements_dispatch_bios_int16(cpu, ENH_PHASE_EXIT);
}

/* Mouse: INT 33h.  State is in device units the game sets with functions 7/8;
 * platform_mouse gives host coordinates in the game's video pixels. */
static int g_m_lastx, g_m_lasty;
static int g_m_prev;
static int g_m_press[2], g_m_rel[2];
static int g_m_fn[0x40];
/* INT 33h function 0Ch user event handler (called by the driver on events). */
static uint16_t g_mouse_cb_mask, g_mouse_cb_off, g_mouse_cb_seg;
static int g_mouse_cb_busy, g_mouse_cb_init;
static int g_mouse_cb_prev, g_mouse_cb_lx, g_mouse_cb_ly;

/* Top-menu click handling.  The guest's dropdown loop opens on a mouse press
 * over a menu-bar title, but if the left button is still held when the loop
 * starts it enters press-drag mode and a plain click closes the dropdown on
 * release.  Keyboard Space/Enter instead opens it sticky (stays on screen).
 * To make mouse clicks reliably sticky too, when the dropdown loop starts
 * while the pointer is still in the menu bar, clear the held-left-bit in the
 * guest mouse state so the loop starts in its sticky state.  If the drag then
 * leaves the menu bar while held, the real held button is reported again so
 * press-drag-release item selection works unchanged. */
#define MENU_BAR_MAX_Y 16
static int g_menu_click_suppress;

static void menu_click_sticky_begin(CPU *cpu)
{
    if (!cpu) return;
    uint8_t flags = mem_read8(cpu, 0x5169, 0xCF60);
    if (!(flags & 1)) return;                 /* left button not down */
    int16_t y = (int16_t)mem_read16(cpu, 0x5169, 0xCF64);
    if (y > MENU_BAR_MAX_Y) return;           /* already dragged off the bar */
    mem_write8(cpu, 0x5169, 0xCF60, (uint8_t)(flags & ~1));
    g_menu_click_suppress = 1;
}

static void mouse_map_coords(int hx, int hy, int *x, int *y)
{
    /* platform_mouse returns coordinates in the active guest framebuffer
     * space (native 640x350, or the expanded virtual canvas when the window
     * is enlarged), so normalize against the current video size rather than
     * assuming 640x350.  The guest sets its INT 33 device range to the same
     * virtual canvas width/height minus a 4-pixel margin. */
    int gw = 640, gh = 350;
    video_get_size(&gw, &gh);
    if (gw <= 0) gw = 640;
    if (gh <= 0) gh = 350;
    int bw = g_mx_max > 0 ? (g_mx_max + 1) : gw;
    int bh = g_my_max > 0 ? (g_my_max + 1) : gh;
    int xx = g_mx_min + (int)((long)hx * (bw - g_mx_min) / gw);
    int yy = g_my_min + (int)((long)hy * (bh - g_my_min) / gh);
    if (xx < g_mx_min) xx = g_mx_min;
    if (xx > g_mx_max) xx = g_mx_max;
    if (yy < g_my_min) yy = g_my_min;
    if (yy > g_my_max) yy = g_my_max;
    *x = xx; *y = yy;
}

int runtime_key_pointer(int gx, int gy, int hx, int hy, int *x, int *y)
{
    int lx, ly, w = 640, h = 350;
    mouse_map_coords(hx, hy, &lx, &ly);
    if (lx != g_mouse_cb_lx || ly != g_mouse_cb_ly) return 0;   /* not told yet */
    if (gx == lx && gy == ly) return 0;
    video_get_size(&w, &h);
    /* The smallest pixels that mouse_map_coords() turns into this place. */
    int bw = (g_mx_max > 0 ? g_mx_max + 1 : w) - g_mx_min;
    int bh = (g_my_max > 0 ? g_my_max + 1 : h) - g_my_min;
    if (bw < 1 || bh < 1) return 0;
    *x = ((gx - g_mx_min) * w + bw - 1) / bw;
    *y = ((gy - g_my_min) * h + bh - 1) / bh;
    return 1;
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

/* Deliver the guest's INT 08h hook at the PIT channel 0 output rate.  Observed
 * game paths install 1692:05F0 at vector 08 via INT 21h/AH=25h; its handler
 * keeps the game timer counter (CS:0127/0129) and per-tick animation/
 * simulation state moving and chains to the old vector at the end.  The sound
 * driver reprograms PIT channel 0 to divisor 0x4800 (64.74 Hz), installs its
 * own handler which chains to 1692:05F0 on a 0x4800 carry (~18.2 Hz), and
 * restores divisor 0/65536 when stopping sound.  Run the handler on the main
 * thread at lifted-function boundaries and restore registers/stack afterward,
 * keeping the handler's memory side effects. */
static void timer_irq_poll(CPU *cpu)
{
    if (g_timer_irq_busy || !cpu) return;
    uint16_t off, seg;
    ivt_get_raw(0x08, &seg, &off);
    if (!off && !seg) return;
    pit0_ensure();
    unsigned scale = (unsigned)time_scale();
    /* Cap catch-up at the equivalent of four BIOS 18.2 Hz ticks (about 220 ms
     * at normal speed), scaled with the guest PIT clock. */
    unsigned long max_ticks = (unsigned long)(4.0 * (double)scale * 65536.0 /
                                              (double)g_pit0.divisor);
    unsigned long ticks = pit_timer_take(&g_pit0, host_us(), scale, max_ticks);
    while (ticks--) {
        g_timer_irq_busy = 1;
        g_timer_dispatches++;
        enhancements_dispatch_timer_tick(cpu, g_timer_dispatches);
        irq_invoke(cpu, 0x08);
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
    /* Suppress the held left-button bit while a menu-bar click stays in the
       bar so the dropdown remains sticky; a real drag leaving the bar
       restores it. */
    int guest_hb = hb;
    if (g_menu_click_suppress) {
        if (!(hb & 1)) {
            guest_hb = hb & ~1;
            g_menu_click_suppress = 0;
        } else if (y > MENU_BAR_MAX_Y) {
            g_menu_click_suppress = 0;
        } else {
            guest_hb = hb & ~1;
        }
    }
    /* Update polled button counts too, then call the user handler as a far
       call whose return address is our C-unwind sentinel. */
    mouse_note_buttons(hb);
    g_mouse_cb_lx = x; g_mouse_cb_ly = y; g_mouse_cb_prev = hb;
    enhancements_dispatch_mouse(cpu, (int)(ev & g_mouse_cb_mask), guest_hb, x, y,
                                g_mouse_cb_seg, g_mouse_cb_off);
    CPU saved = *cpu;
    g_mouse_cb_busy = 1;
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    cpu->ax = (uint16_t)(ev & g_mouse_cb_mask);
    cpu->bx = (uint16_t)guest_hb;
    cpu->cx = (uint16_t)x;
    cpu->dx = (uint16_t)y;
    recomp_dispatch(cpu, g_mouse_cb_seg, g_mouse_cb_off);
    recomp_run_tail(cpu);
    *cpu = saved;
    g_mouse_cb_busy = 0;
}

/* ---- mouse wheel over in-game windows -----------------------------------
 * What a notch does is decided in host/guest_wheel.c. */
void runtime_wheel_notify(void)
{
    g_host_wheel_pending = 1;
}

static void mouse_wheel_poll(CPU *cpu)
{
    static int busy;
    int x = 0, y = 0, delta = 0;
    if (!g_host_wheel_pending || busy) return;
    if (!cpu || !cpu->mem || cpu->halted) {
        g_host_wheel_pending = 0;
        return;
    }
    int saved_poll = g_poll_in_progress;
    busy = 1;
    g_poll_in_progress = 1; /* no nested IRQ/UI/input polls in hosted draw */
    while (!cpu->halted && platform_next_wheel_event(&x, &y, &delta)) {
        if (!delta) continue;
        guest_wheel(cpu, x, y, delta);
    }
    g_host_wheel_pending = 0;
    g_poll_in_progress = saved_poll;
    busy = 0;
}

/* ---- menu commands and speed control from the host ----------------------
 * See host/guest_command.h, host/guest_speed.h and docs/GUEST_UI.md. */
#define UI_DGROUP            SIMEARTH_SYM_UI_WINDOW_STACK_SEGMENT
#define UI_LOOP_ACTIVE       0x10D4u    /* word: fn_04CA4 is running */

/* ui_event_post(0xFD00 | number, 0, 0, 0, 0), as the menu code does it. */
static uint8_t host_command_post(CPU *cpu, unsigned command)
{
    uint8_t number = speed_menu_number(cpu, command);
    CPU saved = *cpu;
    int saved_poll = g_poll_in_progress;
    g_poll_in_progress = 1;     /* no input callback may post in between */
    cpu->ds = UI_DGROUP;
    cpu->flags &= ~FLAG_DF;
    for (int i = 0; i < 4; i++) push16(cpu, 0);
    push16(cpu, (uint16_t)(0xFD00u | number));
    push16(cpu, SIMEARTH_SYM_UI_EVENT_POST_SEGMENT);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, SIMEARTH_SYM_UI_EVENT_POST_SEGMENT,
                    SIMEARTH_SYM_UI_EVENT_POST_OFFSET);
    recomp_run_tail(cpu);
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
    g_poll_in_progress = saved_poll;
    if (trace_enabled())
        trace_log("[HOST] command %02X posted as %02X\n", command, number);
    return number;
}

static int g_host_call;         /* a queued host function is running */

static int host_command_call(CPU *cpu, GuestCmdCall fn, void *user)
{
    CPU saved = *cpu;
    if (trace_enabled()) trace_log("[HOST] call begin\n");
    cpu->flags &= ~FLAG_DF;
    /* As when the event loop itself runs a File command: it is 0 here, and a
     * nested fn_04CA4 returns at once while it is set. */
    mem_write16(cpu, UI_DGROUP, UI_LOOP_ACTIVE, 1);
    g_host_call = 1;
    int rc = fn(user, cpu);
    g_host_call = 0;
    mem_write16(cpu, UI_DGROUP, UI_LOOP_ACTIVE, 0);
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
    if (trace_enabled()) trace_log("[HOST] call end rc=%d\n", rc);
    return rc;
}

/* Entry of fn_04CA4.  Only the main loop's own call counts: simulation steps
 * also run the event loop, in the middle of their work. */
static void host_command_point(CPU *cpu)
{
    if (cpu->halted || g_poll_in_progress || g_in_irq_dispatch || g_host_call)
        return;
    if (cpu->ds != UI_DGROUP || mem_read16(cpu, cpu->ss, cpu->sp) != 0xFFFF ||
        mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2)) !=
            SIMEARTH_SYM_MAIN_LOOP_SEGMENT) return;
    GuestState s;
    guest_state_read(cpu->mem, MEM_SIZE, &s);
    guest_speed_tick(s.planet_loaded,
                     s.paused ? GUEST_SPEED_PAUSE : s.speed_mode);
    if (!guest_command_busy()) return;
    GuestCmdPort port;
    port.cpu = cpu;
    port.planet_loaded = s.planet_loaded;
    port.idle = guest_ui_idle(cpu->mem, MEM_SIZE);
    port.post = host_command_post;
    port.call = host_command_call;
    guest_command_pump(&port, host_ms());
}

/* Another planet replaces the current one, so work queued for that is stale.
 *  - File -> Load: ovl24_2E550 has cleared scenario_selector_word and calls
 *    fn_037C3 before reading the file.  A read error after this point still leaves
 *    a different planet.  Overlay 23 also calls it from this segment: at boot, which
 *    is harmless without a planet, and for a running one, which the test skips.
 *  - New Planet: fn_0BEF5 calls fn_1C0D3 once, after the player's last Cancel.
 * planet_state_load_sync would miss read errors and also runs when the player
 * edits model settings. */
static void host_command_planet(CPU *cpu, const char *fn)
{
    int load = !strcmp(fn, "fn_037C3");
    if (!load && strcmp(fn, "fn_1C0D3") != 0) return;
    uint16_t from = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2));
    if (load ? from != SIMEARTH_SYM_LOAD_PLANET_READER_SEGMENT ||
               mem_read16(cpu, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_SEGMENT,
                          SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_OFFSET) != 0
             : from != SIMEARTH_SYM_NEW_PLANET_START_FLOW_SEGMENT) return;
    guest_command_planet_changed();
    event_log_new_planet();
    map_undo_planet_changed();
    assist_new_planet();
    g_notice_wars = -1;
    if (trace_enabled()) trace_log("[HOST] planet %s\n", load ? "load" : "start");
}

/* Entry of fn_0BBB5, before the Speed numbers are translated back. */
static void host_command_menu(CPU *cpu)
{
    uint16_t off = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    uint16_t seg = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6));
    uint8_t number = mem_read8(cpu, seg, (uint16_t)(off + 0x0C));
    if (guest_command_entered(number)) {
        if (trace_enabled())
            trace_log("[HOST] command delivered %02X\n", number);
        return;
    }
    int mode = speed_menu_mode(cpu, number);
    if (mode >= 0) guest_speed_picked((uint16_t)mode);
}

static void mouse_int33_impl(CPU *cpu)
{
    enhancements_dispatch_mouse_int33(cpu, ENH_PHASE_ENTER);
    if (cpu->ax < 0x40) g_m_fn[cpu->ax]++;
    int hx, hy, hb;
    platform_mouse(&hx, &hy, &hb);
    int x, y;
    mouse_map_coords(hx, hy, &x, &y);
    mouse_note_buttons(hb);
    int guest_hb = g_menu_click_suppress ? (hb & ~1) : hb;
    switch (cpu->ax) {
        case 0x0000:
            cpu->ax = 0xFFFF;
            cpu->bx = 2;
            g_mx_min = g_my_min = 0;
            g_mx_max = 639; g_my_max = 199;
            g_mouse_range_set = 0;
            break;
        case 0x0001: case 0x0002: break;
        case 0x0003:
            cpu->bx = (uint16_t)guest_hb;
            cpu->cx = (uint16_t)x;
            cpu->dx = (uint16_t)y;
            break;
        case 0x0004: break;
        case 0x0005: case 0x0006: {
            int i = cpu->bx & 1;
            int press = cpu->ax == 0x0005;
            cpu->ax = (uint16_t)guest_hb;
            cpu->bx = (uint16_t)(press ? g_m_press[i] : g_m_rel[i]);
            cpu->cx = (uint16_t)x;
            cpu->dx = (uint16_t)y;
            if (press) g_m_press[i] = 0; else g_m_rel[i] = 0;
            break;
        }
        case 0x0007:
            g_mx_min = cpu->cx; g_mx_max = cpu->dx;
            g_mouse_range_set = 1;
            trace_log("[MOUSE] x range %d..%d\n", g_mx_min, g_mx_max);
            break;
        case 0x0008:
            g_my_min = cpu->cx; g_my_max = cpu->dx;
            g_mouse_range_set = 1;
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
    enhancements_dispatch_mouse_int33(cpu, ENH_PHASE_EXIT);
}

/* ---- hardware IRQs (INT 08h timer / INT 09h keyboard) and built-ins ---- */

static uint8_t g_kbd_scancode, g_kbd_ascii;
static int g_kbd_irq_busy;

static void irq_frame_consume(CPU *cpu)
{
    /* iret semantics for a frame pushed as FLAGS, CS, IP. */
    (void)pop16(cpu);                       /* IP */
    (void)pop16(cpu);                       /* CS */
    cpu->flags = pop16(cpu);                /* FLAGS */
}

static int kbd_is_modifier(uint8_t scan)
{
    switch (scan & 0x7F) {
        case 0x1D: case 0x2A: case 0x36: case 0x38:
        case 0x3A: case 0x45: case 0x46: case 0x52:
            return 1;
    }
    return 0;
}

static void kbd_update_shift_flags(uint8_t scan, int make)
{
    uint8_t bit = 0;
    switch (scan & 0x7F) {
        case 0x36: bit = 0x01; break;       /* right shift */
        case 0x2A: bit = 0x02; break;       /* left shift */
        case 0x1D: bit = 0x04; break;       /* ctrl */
        case 0x38: bit = 0x08; break;       /* alt */
        case 0x46: bit = 0x10; break;       /* scroll lock */
        case 0x45: bit = 0x20; break;       /* num lock */
        case 0x3A: if (make) g_low[0x417] ^= 0x40; return; /* caps lock */
        case 0x52: if (make) g_low[0x417] ^= 0x80; return; /* insert */
    }
    if (!bit) return;
    if (make) g_low[0x417] |= bit;
    else g_low[0x417] &= (uint8_t)~bit;
}

/* Built-in BIOS keyboard ISR (the "old" INT 09h vector): update shift flags
 * and place make codes in the BDA ring at 0040:001E.  The guest hook calls
 * this through its saved old vector; if it consumed a hotkey it flushes the
 * ring itself (tail = head), exactly as on real hardware. */
static void bios_kbd_builtin(CPU *cpu)
{
    (void)cpu;
    uint8_t scan = g_kbd_scancode;
    int make = !(scan & 0x80);
    kbd_update_shift_flags(scan, make);
    if (make && !kbd_is_modifier(scan)) {
        if (!bda_kbd_push(g_low, scan, g_kbd_ascii)) {
            /* ring full: hardware would beep; drop */
        }
    }
}

static void bios_builtin_service(CPU *cpu, int vec)
{
    switch (vec & 0xFF) {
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
        case 0x24:
            cpu->al = 3;                     /* default critical error: fail */
            break;
        default:
            trace_log("[INT %02X] AH=%02X (unhandled)\n", vec & 0xFF, cpu->ah);
            break;
    }
}

/* Mark the current hardware IRQ acknowledged on the master PIC.  The guest's
 * chained handlers (and the sound driver's timer ISR) write the ocw2 EOI byte
 * 0x20 to port 0x20; the built-in old BIOS vectors do the same before iret.
 * Only the first acknowledgement per dispatched IRQ counts; a handler that
 * forgets it is auto-acknowledged after return so later IRQs cannot wedge. */
static void pic_eoi_current(void)
{
    if (g_in_irq_dispatch > 0 && !g_irq_eoi_done) {
        g_irq_eoi_done = 1;
        g_pic_eoi_count++;
    }
}

/* A guest far-call/jmp chain reached a saved built-in vector (F000:E0xx).
 * Execute the ROM-equivalent action and return through the interrupt frame. */
static void bios_builtin_vector(CPU *cpu, int vec)
{
    uint16_t seg, off;
    ivt_get_raw(vec, &seg, &off);
    switch (vec & 0xFF) {
        case 0x08:
            /* Timer tick: BDA 0040:006C is updated by the host tick source. */
            pic_eoi_current();
            break;
        case 0x09:
            bios_kbd_builtin(cpu);
            pic_eoi_current();
            break;
        case 0x21:
        case 0x10:
        case 0x16:
        case 0x33:
        case 0x1A:
        case 0x03:
        case 0x24:
            bios_builtin_service(cpu, vec);
            break;
        default:
            trace_log("[IRQ] builtin old vector %02X chained\n", vec & 0xFF);
            break;
    }
    irq_frame_consume(cpu);
}

int runtime_dispatch_builtin(CPU *cpu, unsigned seg, unsigned off)
{
    if (seg == IVT_SEG && off >= IVT_OFF_BASE && off < IVT_OFF_BASE + 256) {
        bios_builtin_vector(cpu, (int)(off - IVT_OFF_BASE));
        return 1;
    }
    /* Some lifted code invokes a software interrupt through a tiny stack
     * thunk generated at runtime ("int N; retf" = CD imm8 CB) and far-called
     * with the usual generated sentinel frame.  Execute the interrupt
     * service, consume the far-return frame, and report it handled so mode
     * drivers using this generic INT helper (e.g. VGA mode 13h palette/setup)
     * do not show up as dispatch misses. */
    if (cpu && seg == cpu->ss) {
        unsigned char b0 = mem_read8(cpu, (uint16_t)seg, (uint16_t)off);
        unsigned char b1 = mem_read8(cpu, (uint16_t)seg, (uint16_t)(off + 1));
        unsigned char b2 = mem_read8(cpu, (uint16_t)seg, (uint16_t)(off + 2));
        if (b0 == 0xCD && b2 == 0xCB) {
            int vec = b1 & 0xFF;
            trace_log("[INT %02X] dynamic stack thunk at %04X:%04X\n",
                      vec, (unsigned)seg, (unsigned)off);
            int_handler(cpu, vec);
            cpu->sp = (uint16_t)(cpu->sp + 4); /* thunk retf / sentinel frame */
            return 1;
        }
    }
    return 0;
}

/* Deliver one hardware IRQ vector by pushing a real-mode interrupt frame
 * (FLAGS, CS, IP-sentinel) and running the guest vector or built-in handler.
 * The caller's complete CPU state is restored afterwards; handler memory and
 * I/O side effects persist, like an interrupt that saved/restored all regs.
 * Nested polling is suppressed while the handler runs (IRQ entry clears IF,
 * and the guest handlers keep interrupts disabled in this model). */
static void irq_invoke(CPU *cpu, int vec)
{
    uint16_t off, seg;
    ivt_get_raw(vec, &seg, &off);
    if (!off && !seg) return;
    CPU saved = *cpu;
    uint16_t pushed_flags = (uint16_t)(saved.flags | 0x0002);
    push16(cpu, pushed_flags);
    push16(cpu, saved.cs);
    push16(cpu, 0xFFFF);
    cpu->flags = (uint16_t)(pushed_flags & ~FLAG_IF);
    int prev_eoi = g_irq_eoi_done;
    g_irq_eoi_done = 0;
    g_in_irq_dispatch++;
    if (is_bios_builtin(seg, off)) bios_builtin_vector(cpu, vec);
    else recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
    g_in_irq_dispatch--;
    if (!g_irq_eoi_done) {
        g_pic_eoi_auto++;
        if (g_pic_eoi_auto <= 8)
            trace_log("[PIC] missing EOI for IRQ%02X (auto-ack)\n", vec & 0xFF);
    }
    g_irq_eoi_done = prev_eoi;
    /* The handler must consume the interrupt frame (iret or built-in chain). */
    if (cpu->sp != saved.sp) {
        g_irq_unbalanced++;
        trace_log("[IRQ%02X] stack imbalance sp=%04X expected=%04X\n",
                  vec & 0xFF, cpu->sp, saved.sp);
    }
    *cpu = saved;
}

static void keyboard_deliver_event(CPU *cpu, uint16_t ax, const char *source)
{
    uint8_t scan = (uint8_t)(ax >> 8);
    uint16_t seg, off, peek;
    g_kbd_scancode = scan;
    g_kbd_ascii = (uint8_t)(ax & 0xFF);
    ivt_get_raw(0x09, &seg, &off);
    g_kbd_events++;
    if (scan & 0x80) g_kbd_breaks++; else g_kbd_makes++;
    if (source && !strcmp(source, "tick")) g_kbd_from_tick++;
    trace_log("[IRQ09] %s scan=%02X ascii=%02X vec=%04X:%04X src=%s\n",
              (scan & 0x80) ? "break" : "make", scan & 0x7F, g_kbd_ascii,
              seg, off, source ? source : "?");
    enhancements_dispatch_keyboard(cpu, (uint8_t)(scan & 0x7F), g_kbd_ascii,
                                   (scan & 0x80) ? 0 : 1, source, seg, off);
    irq_invoke(cpu, 0x09);
    if (!(scan & 0x80)) {
        if (bda_kbd_peek(g_low, &peek)) g_kbd_to_bios++;
        else g_kbd_consumed++;
    }
}

static void keyboard_irq_poll(CPU *cpu, const char *source)
{
    if (g_kbd_irq_busy || !cpu) return;
    g_kbd_irq_busy = 1;
    uint16_t ax;
    while (!cpu->halted && platform_next_key_event(&ax))
        keyboard_deliver_event(cpu, ax, source);
    g_kbd_irq_busy = 0;
}

/* Blocking guest keyboard read: pump pending hardware key IRQs into the BDA
 * ring, waiting for the host source if the ring is empty. */
static int kbd_get_blocking(CPU *cpu)
{
    for (;;) {
        keyboard_irq_poll(cpu, "block");
        uint16_t key;
        if (bda_kbd_pop(g_low, &key)) return (int)key;
        int ev = platform_wait_key();
        if (g_kbd_irq_busy) continue;
        g_kbd_irq_busy = 1;
        keyboard_deliver_event(cpu, (uint16_t)ev, "wait");
        g_kbd_irq_busy = 0;
    }
}

void int_handler(CPU *cpu, int vec)
{
    vec &= 0xFF;
    g_int_calls[vec]++;
    video_tick_registers(cpu);
    platform_ui_poll(cpu);
    uint16_t off, seg;
    ivt_get_raw(vec, &seg, &off);
    if (!off && !seg) {
        /* No vector installed: still support our built-in services. */
        bios_builtin_service(cpu, vec);
        return;
    }
    if (is_bios_builtin(seg, off)) {
        bios_builtin_service(cpu, vec);
        return;
    }
    /* Guest-installed software interrupt handler (e.g. INT 24h or INT 00h):
       build the interrupt frame and dispatch the lifted code. */
    trace_log("[INT %02X] guest vector %04X:%04X\n", vec, seg, off);
    push16(cpu, (uint16_t)(cpu->flags | 0x0002));
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    cpu->flags = (uint16_t)((cpu->flags | 0x0002) & ~FLAG_IF);
    recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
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
/* PIT channel 0 divisor programming (0x43 control, 0x40 data writes). */
static uint8_t g_pit0_access = 3;  /* 1=lobyte, 2=hibyte, 3=lobyte/hibyte */
static uint8_t g_pit0_low;
static int g_pit0_wait_hi;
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
    enhancements_dispatch_audio_speaker(g_cpu, on, freq);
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
    uint8_t snd;
    if (is_video_port(port)) return video_port_in8(cpu, port);
    if (audio_sound_port_in8(port, &snd)) {
        enhancements_dispatch_audio_port(cpu, 0, port, snd, 1);
        return snd;
    }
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
        case 0x60: { /* keyboard data port: last injected make/break code */
            return g_kbd_scancode;
        }
        case 0x61: return g_port61;
        case 0x64: return 0x14; /* keyboard controller status */
        case 0x20: case 0x21: case 0xA0: case 0xA1:
            return 0;
        /* Sound-card probes for configs using AdLib (388h/389h) or Sound
           Blaster/Covox (220h..22Fh) modes: accepted as idle/ready stubs so
           those Sound Mode letters boot cleanly without unhandled-port logs.
           Only Sound Mode I/N are synthesized today. */
        case 0x388: case 0x389:
        case 0x220: case 0x221: case 0x222: case 0x223:
        case 0x224: case 0x225: case 0x226: case 0x227:
        case 0x228: case 0x229: case 0x22A: case 0x22B:
        case 0x22C: case 0x22D: case 0x22E: case 0x22F:
        case 0xC0: case 0xC1:
            return 0;
        default:
            trace_log("[PORT] in  %04X\n", port);
            return 0xFF;
    }
}

void port_out8(CPU *cpu, uint16_t port, uint8_t val)
{
    if (is_video_port(port)) { video_port_out8(cpu, port, val); return; }
    if (audio_sound_port_out8(port, val)) {
        enhancements_dispatch_audio_port(cpu, 1, port, val, 1);
        return;
    }
    switch (port) {
        case 0x43: {
            unsigned ch = (unsigned)((val >> 6) & 3);
            unsigned access = (unsigned)((val >> 4) & 3);
            if (ch == 0) {
                if (access == 0) {
                    /* Counter latch command. */
                    g_pit_counter = pit_counter();
                    g_pit_hi = 0;
                } else {
                    /* Mode/access control word: 0x36 = ch0, lobyte/hibyte. */
                    g_pit0_access = (uint8_t)access;
                    g_pit0_wait_hi = 0;
                    g_pit0_low = 0;
                }
            } else if (ch == 2) {
                g_pit2_ctl = val;
                g_pit2_wait_hi = 0;
            }
            if (trace_enabled()) trace_log("[PIT] ctrl %02X\n", val);
            break;
        }
        case 0x40:
            /* PIT channel 0 count writes set the IRQ0/INT 08h rate. */
            if (g_pit0_access == 1) {
                pit0_set_divisor(val ? (unsigned)val : 65536u);
            } else if (g_pit0_access == 2) {
                pit0_set_divisor(val ? ((unsigned)val << 8) : 65536u);
            } else if (!g_pit0_wait_hi) {
                g_pit0_low = val;
                g_pit0_wait_hi = 1;
            } else {
                g_pit0_wait_hi = 0;
                pit0_set_divisor(((unsigned)val << 8) | g_pit0_low);
            }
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
        case 0x20:
            /* Master PIC OCW2: 0x20 (bit5) is the EOI command. */
            if (val & 0x20) pic_eoi_current();
            break;
        case 0x21: case 0xA0: case 0xA1: case 0x64:
            break; /* PIC mask/slave/keyboard: accepted silently */
        /* AdLib / Sound Blaster-Covox / Tandy-PSG ports: harmless stubs. */
        case 0x388: case 0x389:
        case 0x220: case 0x221: case 0x222: case 0x223:
        case 0x224: case 0x225: case 0x226: case 0x227:
        case 0x228: case 0x229: case 0x22A: case 0x22B:
        case 0x22C: case 0x22D: case 0x22E: case 0x22F:
        case 0xC0: case 0xC1:
            break;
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
    char saves[HOST_PATH_MAX];
    (void)save_txn_sweep_stale(".");
    if (save_dir_path(SAVE_DIR_PLAYER, saves, sizeof saves) && strcmp(saves, "."))
        (void)save_txn_sweep_stale(saves);
    g_cpu = cpu;
    FILE *f = host_fopen(path, "rb");
    if (!f) {
        host_error_print(errno == ENOENT ? HOST_ERR_GAME_EXE_MISSING
                                         : HOST_ERR_GAME_EXE_BAD,
                         path, "cannot open %s\n", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = (unsigned char *)malloc((size_t)sz);
    if (!file || fread(file, 1, (size_t)sz, f) != (size_t)sz) {
        host_error_report(HOST_ERR_GAME_EXE_BAD, path, "Cannot read %s", path);
        fclose(f);
        free(file);
        return -1;
    }
    fclose(f);
    if (sz < 0x1C || file[0] != 'M' || file[1] != 'Z') {
        host_error_print(HOST_ERR_GAME_EXE_BAD, path, "not an MZ file\n"); free(file); return -1;
    }
    uint16_t reloc_cnt = (uint16_t)(file[6] | (file[7] << 8));
    uint16_t reloc_off = (uint16_t)(file[0x18] | (file[0x19] << 8));
    uint16_t hdr_para = (uint16_t)(file[8] | (file[9] << 8));
    unsigned long img_off = (unsigned long)hdr_para * 16;
    if (img_off >= (unsigned long)sz) { host_error_print(HOST_ERR_GAME_EXE_BAD, path, "bad MZ header\n"); free(file); return -1; }
    long img_sz = sz - (long)img_off;
    if (img_sz > MEM_SIZE) { host_error_print(HOST_ERR_GAME_EXE_BAD, path, "image too large\n"); free(file); return -1; }
    memcpy(cpu->mem, file + img_off, (size_t)img_sz);
    /* Load segment is 0, so every MZ relocation adds 0; validate the table
       range anyway so a malformed image is rejected like DOS would. */
    if ((unsigned long)reloc_off + (unsigned long)reloc_cnt * 4ul > img_off) {
        host_error_print(HOST_ERR_GAME_EXE_BAD, path, "bad MZ relocation table\n"); free(file); return -1;
    }
    for (uint16_t i = 0; i < reloc_cnt; i++) {
        unsigned long ro = (unsigned long)reloc_off + (unsigned long)i * 4ul;
        uint16_t off = (uint16_t)(file[ro] | (file[ro + 1] << 8));
        uint16_t seg = (uint16_t)(file[ro + 2] | (file[ro + 3] << 8));
        unsigned long lin = (unsigned long)seg * 16ul + off;
        if (lin + 1 >= (unsigned long)img_sz) {
            host_error_print(HOST_ERR_GAME_EXE_BAD, path, "bad MZ relocation entry %u\n", i); free(file); return -1;
        }
    }
    /* The header says how long the file is: 512-byte pages, the last one partly
       used.  Bytes after that are allowed. */
    long pages = file[4] | (file[5] << 8), last = file[2] | (file[3] << 8);
    long said = pages * 512 - (last && last < 512 ? 512 - last : 0);
    if (sz < said) {
        host_error_print(HOST_ERR_GAME_EXE_BAD, path,
                         "%s is truncated (%ld bytes, its header says %ld)\n",
                         path, sz, said);
        free(file);
        return -1;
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

    /* Virtual real-mode low memory: IVT defaults to built-in F000:E0xx
       vectors and the BDA keyboard ring is initialized empty. */
    lowmem_init();
    /* BIOS ROM font tables exposed through INT 10h AH=11h/AL=30h at
       C000:0000 (8x16), C100:0000 (8x14) and C200:0000 (8x8); the C0000
       ROM area is above DOS allocation limits and unused by the game. */
    memcpy(cpu->mem + 0xC0000, bios_font_8x16, sizeof bios_font_8x16);
    memcpy(cpu->mem + 0xC1000, bios_font_8x14, sizeof bios_font_8x14);
    memcpy(cpu->mem + 0xC2000, bios_font_8x8,  sizeof bios_font_8x8);

    /* MZ initial registers for load_seg 0 */
    cpu->cs = SIMEARTH_SYM_MZ_ENTRY_SEGMENT;
    cpu->ip = SIMEARTH_SYM_MZ_ENTRY_OFFSET;
    cpu->ss = 0x5E8D;
    cpu->sp = 0x1400;
    cpu->ds = PSP_SEG;
    cpu->es = PSP_SEG;
    printf("loaded %ld image bytes at linear 0; entry %04X:%04X SS:SP %04X:%04X DS=%04X\n",
           img_sz, cpu->cs, cpu->ip, cpu->ss, cpu->sp, cpu->ds);
    return 0;
}

/* ---- pre-boot resource validation ------------------------------------- */

/* Resolve a read-only game data file the same way open_game_file() does for a
   relative DOS name: cwd first, then the game directory.  Returns 1 on
   success and fills path/size. */
static int find_game_data_file(const char *name, char *path, size_t pathsz,
                               long *size)
{
    FILE *f = host_fopen(name, "rb");
    if (f) {
        snprintf(path, pathsz, "%s", name);
    } else {
        f = open_game_dir_file_ci(name, "rb");
        if (f) game_file_path(name, path, pathsz);
    }
    if (!f) return 0;
    long len = -1;
    if (fseek(f, 0, SEEK_END) == 0) len = ftell(f);
    fclose(f);
    if (len < 0) return 0;
    *size = len;
    return 1;
}

static int ci_prefix(const char *line, const char *prefix)
{
    while (*prefix) {
        if (!*line) return 0;
        if (tolower((unsigned char)*line) != tolower((unsigned char)*prefix))
            return 0;
        line++; prefix++;
    }
    return 1;
}

/* True when SIMEARTH.CFG selects the default colour resource set (E or V).
   Invalid/missing configs return 0 and are left for the lifted parser to
   diagnose with its own DOS message.  A config with a valid E/V display
   letter expects HCEGAIA.DAT/NDX to be present (the reference install and
   default V/EGA paths use those files). */
static int config_uses_hcega(void)
{
    char cfg_path[HOST_PATH_MAX + 64];
    FILE *f = host_fopen("SIMEARTH.CFG", "rb");
    if (f) snprintf(cfg_path, sizeof cfg_path, "%s", "SIMEARTH.CFG");
    else {
        game_file_path("SIMEARTH.CFG", cfg_path, sizeof cfg_path);
        f = host_fopen(cfg_path, "rb");
    }
    if (!f) return 0;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    for (size_t i = 0; i < n; i++)
        if (buf[i] == 0) buf[i] = ' ';
    int found = 0;
    char *p = buf;
    while (p && *p) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = 0;
        char *line = p;
        while (*line == ' ' || *line == '\t') line++;
        if (ci_prefix(line, "display mode:")) {
            char *v = line + strlen("display mode:");
            while (*v == ' ' || *v == '\t') v++;
            if ((*v == 'E' || *v == 'V') &&
                (v[1] == 0 || v[1] == '\r' || v[1] == ' ' || v[1] == '\t'))
                found = 1;
            break;
        }
        p = eol ? eol + 1 : NULL;
    }
    return found;
}

/* Validate an NDX/DAT pair structurally so missing/empty/truncated copies
   fail with a clear host error instead of handing garbage to the lifted game:
   - DAT must exist and be non-empty;
   - NDX must be at least one 8-byte index record plus header (24) and
     trailer (4), and its size must be 28 + 8*N;
   - index offsets must fit in the DAT.  SHARED.NDX offsets all resolve there
     (all_offsets=1).  HCEGAIA.NDX contains records whose offsets point past
     the DAT (higher resource types/alternate index entries), so only the
     fundamental resource records (flag <= 7) are bounds-checked there; this
     still rejects zero/empty/truncated copies before bootstrap. */
static int validate_ndx_dat(const char *dat_name, const char *ndx_name,
                            int all_offsets)
{
    char dat_path[HOST_PATH_MAX + 64], ndx_path[HOST_PATH_MAX + 64];
    long dat_size = 0, ndx_size = 0;
    if (!find_game_data_file(dat_name, dat_path, sizeof dat_path, &dat_size)) {
        game_file_path(dat_name, dat_path, sizeof dat_path);
        host_error_print(HOST_ERR_GAME_FILE_MISSING, dat_path,
                         "[RES] ERROR: missing resource file '%s' in '%s'\n",
                         dat_name, g_game_dir);
        return -1;
    }
    if (dat_size <= 0) {
        host_error_print(HOST_ERR_GAME_FILE_BAD, dat_path, "[RES] ERROR: resource data file '%s' is empty\n", dat_path);
        return -1;
    }
    if (!find_game_data_file(ndx_name, ndx_path, sizeof ndx_path, &ndx_size)) {
        game_file_path(ndx_name, ndx_path, sizeof ndx_path);
        host_error_print(HOST_ERR_GAME_FILE_MISSING, ndx_path,
                         "[RES] ERROR: missing resource file '%s' in '%s'\n",
                         ndx_name, g_game_dir);
        return -1;
    }
    if (ndx_size < 36 || ((ndx_size - 28) % 8) != 0) {
        host_error_print(HOST_ERR_GAME_FILE_BAD, ndx_path, "[RES] ERROR: index file '%s' is truncated or malformed (%ld bytes)\n",
                ndx_path, ndx_size);
        return -1;
    }
    FILE *f = host_fopen(ndx_path, "rb");
    if (!f) {
        host_error_print(HOST_ERR_GAME_FILE_BAD, ndx_path, "[RES] ERROR: cannot open index file '%s'\n", ndx_path);
        return -1;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)ndx_size);
    if (!buf) {
        fclose(f);
        host_error_print(HOST_ERR_GAME_FILE_BAD, ndx_path, "[RES] ERROR: out of memory reading index file '%s'\n", ndx_path);
        return -1;
    }
    if (fread(buf, 1, (size_t)ndx_size, f) != (size_t)ndx_size) {
        fclose(f);
        free(buf);
        host_error_print(HOST_ERR_GAME_FILE_BAD, ndx_path, "[RES] ERROR: cannot read index file '%s'\n", ndx_path);
        return -1;
    }
    fclose(f);
    size_t nrec = (size_t)((ndx_size - 28) / 8);
    unsigned long max_off = 0;
    for (size_t i = 0; i < nrec; i++) {
        const unsigned char *r = buf + 24 + i * 8;
        unsigned flag = (unsigned)r[2] | ((unsigned)r[3] << 8);
        unsigned long off = (unsigned long)r[4] |
                            ((unsigned long)r[5] << 8) |
                            ((unsigned long)r[6] << 16) |
                            ((unsigned long)r[7] << 24);
        if ((all_offsets || flag <= 7) && off > max_off) max_off = off;
    }
    free(buf);
    if ((unsigned long)dat_size <= max_off) {
        host_error_print(HOST_ERR_GAME_FILE_BAD, dat_path, "[RES] ERROR: resource data file '%s' is truncated (%ld bytes, index requires at least %lu)\n",
                dat_path, dat_size, max_off + 1UL);
        return -1;
    }
    return 0;
}

#define CFG_MAX_FILE_BYTES 65536
#define CFG_MAX_TOKEN_BYTES 29

/* The lifted guest config reader (fn_03BD3 -> fn_03BA9/fn_03B33) parses
   exactly six whitespace-delimited tokens plus three single characters and
   copies tokens into a fixed 30-byte stack buffer.  A token longer than 29
   bytes overruns its caller's locals/saved registers and can leave the guest
   spinning in a text-mode loop until the watchdog fires.  Reject those inputs
   (and pathologically large files) up front with a clear host error; leave
   missing/empty/otherwise-malformed configs to the guest parser so its own
   DOS error messages and exit code 1 are preserved. */
static int config_file_valid(void)
{
    static const char *const names[] = { "SIMEARTH.CFG", "simearth.cfg" };
    char path[HOST_PATH_MAX + 64];
    FILE *f = NULL;
    for (size_t i = 0; i < sizeof names / sizeof *names && !f; i++) {
        snprintf(path, sizeof path, "%s", names[i]);
        f = host_fopen(path, "rb");
        if (!f && g_game_dir[0]) {
            f = open_game_dir_file_ci(names[i], "rb");
            if (f) snprintf(path, sizeof path, "%s/%s", g_game_dir, names[i]);
        }
    }
    if (!f) return 0;
    long size = 0, line = 1;
    long token_start = 0;
    int token = 0, ch;
    while ((ch = fgetc(f)) != EOF) {
        size++;
        if (size > CFG_MAX_FILE_BYTES) {
            fclose(f);
            host_error_print(HOST_ERR_CONFIG_BAD, path,
                    "[CFG] ERROR: configuration file '%s' is too large (more than %d bytes)\n",
                    path, CFG_MAX_FILE_BYTES);
            return -1;
        }
        if (ch == ' ' || (ch >= 0x09 && ch <= 0x0D)) {
            token = 0;
            if (ch == '\n') line++;
            continue;
        }
        if (token == 0) token_start = size;
        if (++token > CFG_MAX_TOKEN_BYTES) {
            fclose(f);
            host_error_print(HOST_ERR_CONFIG_BAD, path,
                    "[CFG] ERROR: configuration file '%s' has an overlong token at byte %ld (line %ld, max %d bytes)\n",
                    path, token_start, line, CFG_MAX_TOKEN_BYTES);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

static int check_resources(void)
{
    overlays_parse();
    int failed = g_ovl_error;
    if (config_file_valid() != 0) failed = 1;
    if (validate_ndx_dat("SHARED.DAT", "SHARED.NDX", 1) != 0) failed = 1;
    if (config_uses_hcega() &&
        validate_ndx_dat("HCEGAIA.DAT", "HCEGAIA.NDX", 0) != 0) failed = 1;
    return failed ? -1 : 0;
}

int sim_validate_resources(void)
{
    if (check_resources() != 0) return -1;
    sim_substitute_resources_init();
    return 0;
}

static void overlays_forget(void)
{
    for (int k = 0; k < 32; k++) {
        /* Descriptors of one file share its buffer. */
        for (int j = k + 1; j < 32; j++)
            if (g_ovl_file[j] == g_ovl_file[k]) g_ovl_file[j] = NULL;
        free(g_ovl_file[k]);
        g_ovl_file[k] = NULL;
        g_ovl_file_len[k] = 0;
    }
    memset(g_ovl, 0, sizeof g_ovl);
    g_ovl_n = g_ovl_parsed = g_ovl_error = 0;
}

int sim_check_game_folder(const char *exe, const char *dir)
{
    char old_dir[sizeof g_game_dir];
    CPU *old_cpu = g_cpu, cpu;
    cpu_init(&cpu);
    cpu.mem = (uint8_t *)calloc(1, MEM_SIZE);
    if (!cpu.mem) return -1;
    memcpy(old_dir, g_game_dir, sizeof old_dir);
    sim_runtime_set_game_dir(dir);
    overlays_forget();
    int rc = sim_load_image(&cpu, exe);
    /* The EXE lists the overlays, so without it only the rest can be checked. */
    if (rc != 0) g_ovl_parsed = 1;
    if (check_resources() != 0) rc = -1;
    overlays_forget();
    memcpy(g_game_dir, old_dir, sizeof old_dir);
    g_cpu = old_cpu;
    free(cpu.mem);
    return rc;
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

unsigned long runtime_timer_dispatches(void)
{
    return g_timer_dispatches;
}

/* dump helpers used by main/watchdog */
void runtime_report(CPU *cpu)
{
    note_vector_dump();
    video_port_report();
    audio_report();
    fprintf(stderr, "[MOUSE] INT33 funcs:");
    for (int i = 0; i < 0x40; i++) if (g_m_fn[i]) fprintf(stderr, " %02X=%d", i, g_m_fn[i]);
    fprintf(stderr, "\n");
    fprintf(stderr, "[IRQ] timer_dispatches=%lu kbd_events=%lu make=%lu break=%lu "
            "to_bios=%lu consumed=%lu kbd_from_tick=%lu tick_polls=%lu "
            "pic_eoi=%lu eoi_auto=%lu unbalanced=%lu\n",
            g_timer_dispatches, g_kbd_events, g_kbd_makes, g_kbd_breaks,
            g_kbd_to_bios, g_kbd_consumed, g_kbd_from_tick, g_tick_polls,
            g_pic_eoi_count, g_pic_eoi_auto, g_irq_unbalanced);
    {
        uint16_t limit = cpu ? mem_read16(cpu, GUEST_MAIN_STACK_SEG, 0xB652u) : 0;
        int headroom = (g_guest_sp_min == 0xFFFFu || g_guest_sp_min < limit)
                           ? -1
                           : (int)g_guest_sp_min - (int)limit;
        fprintf(stderr, "[STACK] main_ss_min_sp=%04X limit=%04X headroom=%d\n",
                g_guest_sp_min, limit, headroom);
    }
    enhancements_report(cpu);
    (void)cpu;
}

/* platform_next_key_event / platform_wait_key / platform_mouse live in main.c */
