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
void dos_int21(CPU *cpu);
void bios_int10(CPU *cpu);
void bios_int16(CPU *cpu);
void mouse_int33(CPU *cpu);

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

/* overlay support (consumed by generated thunk overrides + dispatch) */
void overlay_load(CPU *cpu, int idx);
int  recomp_overlay_active(unsigned addr);

/* divide-by-zero from lifted code (current lift16 emits recomp_div0) */
void recomp_div0(const char *kind);
void catz_div0(const char *kind);

/* video / platform */
int  video_init(void);
void video_shutdown(void);
void video_set_mode(uint8_t mode);
uint8_t video_get_mode(void);
uint8_t video_port_in8(CPU *cpu, uint16_t port);
void video_port_out8(CPU *cpu, uint16_t port, uint8_t val);
void video_tick_registers(CPU *cpu);
void video_flush(CPU *cpu);
void video_snapshot(CPU *cpu, const char *path);
void video_render_rgb(CPU *cpu, uint8_t *rgb);
void video_get_size(int *w, int *h);
void audio_init(void);
void audio_shutdown(void);
void audio_set_speaker(int on, unsigned freq);
void audio_report(void);
void platform_ui_init(void);
void platform_ui_poll(CPU *cpu);
void video_poll(CPU *cpu);
int  platform_key_pending(void);
int  platform_pop_key(void);
int  platform_wait_key(void);
void platform_mouse(int *x, int *y, int *buttons);

/* image loading: load SIMEARTH.EXE image at linear 0 with relocations */
int  sim_load_image(CPU *cpu, const char *path);
void sim_runtime_set_game_dir(const char *dir);
void video_port_report(void);
unsigned long sim_int_calls(int vec);
void sim_terminate(int code);
extern int g_sim_exit_active;
extern int g_sim_exit_code;

/* host timing / tracing helpers */
unsigned long host_ms(void);
unsigned long vga_ticks(void);
unsigned long host_elapsed_ms(void);
int  trace_enabled(void);
void trace_log(const char *fmt, ...);

#endif
