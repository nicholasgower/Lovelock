/*
 * runtime16.h - host runtime surface for the lifted SimEarth DOS code.
 *
 * The lifted C calls these helpers for software interrupts, x86 port I/O,
 * indirect call/jump dispatch, and overlay functions.  Implemented in
 * runtime16.c (DOS/BIOS/mouse/timer/overlay loader) and video.c (EGA/VGA
 * framebuffer + presentation).
 */
#ifndef SIMEARTH_RUNTIME16_H
#define SIMEARTH_RUNTIME16_H

#include "cpu.h"
#include <stdint.h>

/* software interrupts (lift16 lowers INT nn to these) */
void int_handler(CPU *cpu, int vec);
void sim_substitute_resources_cleanup(void);
void dos_int21(CPU *cpu);
void bios_int10(CPU *cpu);
void bios_int16(CPU *cpu);
void mouse_int33(CPU *cpu);

/* Virtual low memory (real-mode IVT 0x000..0x3FF and BDA 0x400..0x4FF).
 * The MZ image is loaded at segment 0 in this host, so the real low-memory
 * area overlaps image bytes; RECOMP_MEM_HOOK redirects guest data accesses
 * there to this backing store. */
/* Virtual clock for repeatable benchmarks (tools/perf_bench.py). */
void runtime_vclock_init(void);
int  runtime_vclock_active(void);
int  runtime_vclock_expired(void);
void runtime_vclock_sleep(unsigned ms);

int  lowmem_read8(CPU *cpu, uint32_t addr, uint8_t *out);
int  lowmem_write8(CPU *cpu, uint32_t addr, uint8_t val);
void runtime_set_bda_ticks(CPU *cpu, unsigned long ticks);

/* Built-in BIOS/ROM vectors are stored in the virtual IVT as F000:E0xx.
 * The generated dispatcher calls this before looking up lifted code so a
 * guest far-call/jmp chain to an old saved vector (e.g. INT 08h/09h) reaches
 * the built-in handler. */
int  runtime_dispatch_builtin(CPU *cpu, unsigned seg, unsigned off);

/* x86 port I/O: EGA/VGA, PIT/PIC, keyboard, audio */
uint8_t  port_in8(CPU *cpu, uint16_t port);
void     port_out8(CPU *cpu, uint16_t port, uint8_t val);
uint16_t port_in16(CPU *cpu, uint16_t port);
void     port_out16(CPU *cpu, uint16_t port, uint16_t val);

/* indirect call/jmp dispatch (generated in recomp_dispatch.c) */
int  recomp_dispatch(CPU *cpu, unsigned seg, unsigned off);
void dispatch_near(CPU *cpu, unsigned seg, unsigned off);
void dispatch_far(CPU *cpu, unsigned seg, unsigned off);
void recomp_dump_misses(const char *path);
void recomp_debug_recent(const char *tag);
const char *runtime_current_fn(void);
/* Add (on = 1) or remove a function called on every main_loop pass, paused or
 * not, while no simulation step is running, so guest state is consistent.  It
 * must only read the guest.  Adding one twice or removing an unknown one does
 * nothing.  Returns -1 when all slots are taken, else 0. */
#define RUNTIME_MAIN_LOOP_HOOKS 8
typedef void (*RuntimeMainLoopHook)(CPU *cpu);
int runtime_set_main_loop_hook(RuntimeMainLoopHook hook, int on);
/* Called when the guest polls or reads the keyboard (INT 16h), outside IRQ
 * handlers.  NULL (the default) = off.  The callback must only read the guest. */
void runtime_set_input_poll_hook(void (*hook)(CPU *cpu));
#define RECOMP_FN_STACK_MAX 4096
extern const char *g_recomp_fn_stack[RECOMP_FN_STACK_MAX];
extern int g_recomp_fn_depth;
extern int g_recomp_track_fn;

/* video.c: scale an 80-byte-row count/offset to the live planar row stride. */
uint16_t recomp_row_bytes(uint16_t n);
/* runtime16.c: plane offset of scanline index2/2, from the guest's line table
 * or computed for rows beyond it. */
uint16_t recomp_row_start(CPU *cpu, uint16_t seg, uint16_t index2);

/* Tail-jump trampoline: lifted guest jmps set a pending target and return so
 * the surrounding call site can run it in a loop instead of growing the host
 * C stack (essential for the game's mutually tail-jumping main/edit loops). */
void recomp_tail_set(CPU *cpu, void (*fn)(CPU *));
void recomp_tail_set_dispatch(CPU *cpu, unsigned seg, unsigned off);
void recomp_run_tail(CPU *cpu);
static inline void recomp_tail_drain(CPU *cpu)
{
    if (cpu->tail_fn || cpu->tail_dispatch) recomp_run_tail(cpu);
}

/* overlay support (consumed by generated thunk overrides + dispatch) */
void overlay_load(CPU *cpu, int idx);
int  recomp_overlay_active(unsigned addr);

/* divide-by-zero from lifted code (current lift16 emits recomp_div0) */
void recomp_div0(const char *kind);
void catz_div0(const char *kind);
/* Run a self-modified 2-byte 8-bit ALU instruction at guest seg:off.  The
 * graphics drivers patch `and r,r` into `not r` (and AND/OR/XOR variants) at
 * run time; the lifter calls this instead of baking the original bytes. */
void recomp_smc_exec8(CPU *cpu, uint16_t seg, uint16_t off);

/* video / platform */
int  video_init(void);
void video_shutdown(void);
void video_set_mode(uint8_t mode);
void video_set_custom_size(int w, int h, int stride);
void video_clear_workspace(void);
uint8_t video_get_mode(void);
uint8_t video_port_in8(CPU *cpu, uint16_t port);
void video_port_out8(CPU *cpu, uint16_t port, uint8_t val);
void video_tick_registers(CPU *cpu);
void video_flush(CPU *cpu);
void video_snapshot(CPU *cpu, const char *path);
void video_render_rgb(CPU *cpu, uint8_t *rgb);
void video_get_size(int *w, int *h);
void video_get_native_size(int *w, int *h);
/* RGB of color indexes 0..15 as the current mode shows them. */
void video_get_palette16(uint8_t rgb[48]);
void runtime_set_virtual_resolution(int w, int h);
void runtime_get_virtual_resolution(int *w, int *h);
void runtime_apply_virtual_resolution(CPU *cpu);
void video_read_indices(CPU *cpu, uint8_t *out);
void video_write_index(CPU *cpu, int x, int y, uint8_t v);
/* Nonzero while a live window drag is repainting: the host keeps showing the
 * last complete frame instead of presenting a half-drawn one. */
int  runtime_present_held(void);
void audio_init(void);
void audio_shutdown(void);
void audio_set_speaker(int on, unsigned freq);
/* Host-side master output gain (0..1) and mute; takes effect at the final
 * mixed PCM boundary without touching guest/PIT/synth state. */
void audio_set_master_volume(float gain);
/* The user's own mute; audio_mixer.h has the other reasons for silence. */
void audio_set_master_mute(int mute);
int  audio_get_master_mute(void);
/* Opt-in reference synth (docs/AUDIO.md section 6); off keeps the default
 * output byte-identical.  Call before audio_init(); not reset by it. */
void audio_set_reference_synth(int on);
int  audio_get_reference_synth(void);
/* Opt-in audio.pcm hook at the final mixed PCM boundary.  fn is invoked once
 * per rendered block after master gain/mute/int16 conversion and may read or
 * modify pcm[0..samples-1] in place; fn==NULL clears the hook.  The pointer
 * swap is atomic, recursive fills skip the hook, and changing the hook while
 * a callback is running returns -1.  With no hook installed the mixed output
 * is byte-identical and the live path adds one null check per block. */
typedef void (*AudioPcmHookFn)(void *user, int16_t *pcm, unsigned samples,
                               int muted, float gain);
int  audio_set_pcm_hook(AudioPcmHookFn fn, void *user);
void audio_report(void);
/* Known sound-card port models (AdLib/OPL2, Covox Sound Master AY, Tandy
 * SN76489); return 1 when the port was handled. */
int  audio_sound_port_in8(uint16_t port, uint8_t *val);
int  audio_sound_port_out8(uint16_t port, uint8_t val);
/* Deterministic offline render/reset hooks used by tools/audio_unit.c. */
void audio_offline_reset(void);
void audio_offline_render(int16_t *buf, unsigned nsamp);
void platform_ui_init(void);
void platform_ui_poll(CPU *cpu);
void video_poll(CPU *cpu);
int  platform_next_key_event(uint16_t *ax);
int  platform_wait_key(void);
void platform_mouse(int *x, int *y, int *buttons);
int  platform_next_wheel_event(int *x, int *y, int *delta);
/* Host queue calls this after enqueueing a wheel event so runtime polls can
 * skip platform_next_wheel_event() entirely while no wheel input is pending. */
void runtime_wheel_notify(void);
/* gx, gy: where the game has its pointer.  hx, hy: what platform_mouse() said last.
 * Returns 1 when the game has moved the pointer itself since, for the arrow keys, with
 * the place in the pixels of platform_mouse(). */
int runtime_key_pointer(int gx, int gy, int hx, int hy, int *x, int *y);
void platform_sleep_ms(unsigned ms);
/* Host native file dialog support: release/restore input around a modal OS
 * dialog, and return the main window handle (HWND on Win32, NULL otherwise). */
void platform_file_dialog_begin(void);
void platform_file_dialog_leave(void);
void *platform_main_window_handle(void);

/* image loading: load SIMEARTH.EXE image at linear 0 with relocations.
 * Paths are UTF-8 (host/host_path.h). */
int  sim_load_image(CPU *cpu, const char *path);
int  sim_validate_resources(void);
/* The checks of sim_load_image() and sim_validate_resources() on any folder,
 * without starting anything.  Problems are recorded in host_error.h and printed
 * as at startup.  For use before the game is loaded.  Returns 0 or -1. */
int  sim_check_game_folder(const char *exe, const char *dir);
void sim_runtime_set_game_dir(const char *dir);
const char *sim_runtime_game_dir(void);
void sim_set_config_sound_policy(int mode, char letter);
void video_port_report(void);
unsigned long sim_int_calls(int vec);
void sim_terminate(int code);
extern int g_sim_exit_active;
extern int g_sim_exit_code;

/* host timing / tracing helpers */
unsigned long host_ms(void);
unsigned long long host_us(void);
unsigned long vga_ticks(void);
unsigned long host_elapsed_ms(void);
unsigned runtime_pit0_divisor(void);            /* 65536 until a driver sets it */
unsigned long runtime_timer_dispatches(void);   /* INT 08h calls so far */
int  trace_enabled(void);
void trace_log(const char *fmt, ...);
#ifdef SIMEARTH_SELFTEST
/* Deterministic clock hooks compiled into runtime16.c only for selftests. */
void runtime_test_set_ms(unsigned long ms);
void runtime_test_reset_timing(void);
#endif

#endif
