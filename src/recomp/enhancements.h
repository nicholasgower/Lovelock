/*
 * enhancements.h - opt-in host-owned extension / hook layer (Phase 6.1).
 *
 * The lifted guest and the default host runtime stay untouched when no
 * enhancement is configured: every dispatch helper returns immediately while
 * the layer is inactive, so default behavior/output/saves are unchanged.
 *
 * Features are selected by name (CLI --enhance / SIMEARTH_ENHANCE / host prefs
 * `enhance`, see docs/ENHANCEMENTS.md).  Contributions can also register named
 * typed hooks directly through enhancements_register(); named guest-function
 * hooks resolve their target through the generated semantic symbol metadata
 * (recomp_symbols.h/.c) and can observe or override (skip) the lifted body
 * through RECOMP_ENTER without editing generated C.
 */
#ifndef SIMEARTH_ENHANCEMENTS_H
#define SIMEARTH_ENHANCEMENTS_H

#include "cpu.h"
#include "recomp_symbols.h"
#include <stdint.h>

/* Hook return values.  ENH_HOOK_SKIP_DEFAULT requests an override: for
 * ENH_EVENT_GUEST_FUNCTION the lifted body is skipped after the callback
 * returns (the callback is responsible for leaving return values/memory in
 * the desired state).  Other host boundaries currently treat it as advisory;
 * hooks can still mutate CPU registers/memory through their CPU * argument. */
#define ENH_HOOK_CONTINUE     0
#define ENH_HOOK_SKIP_DEFAULT 1

typedef enum EnhPhase {
    ENH_PHASE_ENTER = 0,
    ENH_PHASE_EXIT  = 1
} EnhPhase;

typedef enum EnhEventKind {
    ENH_EVENT_DOS_INT21 = 0,     /* INT 21h service enter/exit */
    ENH_EVENT_DOS_FILE,          /* file create/open/close/read/write/... */
    ENH_EVENT_BIOS_INT10,        /* INT 10h service enter/exit */
    ENH_EVENT_VIDEO_MODE,        /* INT 10h AH=00 mode set */
    ENH_EVENT_VIDEO_PRESENT,     /* host window presented a frame */
    ENH_EVENT_BIOS_INT16,        /* INT 16h keyboard service enter/exit */
    ENH_EVENT_INPUT_KEYBOARD,    /* normalized key delivered as INT 09h IRQ */
    ENH_EVENT_INPUT_MOUSE,       /* mouse event delivered to INT 33h callback */
    ENH_EVENT_INPUT_INT33,       /* INT 33h mouse service enter/exit */
    ENH_EVENT_INPUT_FOCUS,       /* host window focus lost/gained */
    ENH_EVENT_AUDIO_INIT,        /* host audio init */
    ENH_EVENT_AUDIO_PORT,        /* sound-card port read/write or speaker gate */
    ENH_EVENT_AUDIO_PCM,         /* host PCM output boundary */
    ENH_EVENT_TIMER_TICK,        /* guest INT 08h timer tick dispatch */
    ENH_EVENT_STATE_CHECKPOINT,  /* named runtime/state checkpoint */
    ENH_EVENT_GUEST_FUNCTION,    /* named guest lifted-function entry */
    ENH_EVENT_OVERLAY_LOAD,      /* overlay section loaded/activated */
    ENH_EVENT_COUNT
} EnhEventKind;

typedef enum EnhDosFileOp {
    ENH_DOS_FILE_NONE = 0,
    ENH_DOS_FILE_CREATE,
    ENH_DOS_FILE_OPEN,
    ENH_DOS_FILE_CLOSE,
    ENH_DOS_FILE_READ,
    ENH_DOS_FILE_WRITE,
    ENH_DOS_FILE_DELETE,
    ENH_DOS_FILE_SEEK,
    ENH_DOS_FILE_CHDIR,
    ENH_DOS_FILE_FIND_FIRST,
    ENH_DOS_FILE_FIND_NEXT
} EnhDosFileOp;

typedef struct EnhDosEvent {
    uint8_t phase;      /* ENH_PHASE_* for ENH_EVENT_DOS_INT21 */
    uint8_t ah;         /* INT 21h function */
    uint8_t file_op;    /* EnhDosFileOp for ENH_EVENT_DOS_FILE */
    uint8_t mode;       /* open access (AL) or seek whence (AL) */
    uint8_t ok;         /* nonzero when DOS carry clear */
    uint16_t ax, bx, cx, dx, ds;
    uint16_t handle;
    uint32_t count;
    long result;        /* handle/bytes/position, -1 on failure/unknown */
    const char *path;   /* path argument (or NULL); valid during dispatch */
} EnhDosEvent;

typedef struct EnhVideoEvent {
    uint8_t phase;      /* ENH_PHASE_* for ENH_EVENT_BIOS_INT10 */
    uint8_t ah, al;
    uint8_t old_mode, new_mode;
    uint16_t ax, bx, cx, dx;
    int width, height;
    unsigned long frame;
    int planar;
} EnhVideoEvent;

typedef struct EnhInputEvent {
    uint8_t phase;      /* ENH_PHASE_* for INT16/INT33 events */
    uint8_t scan;       /* scancode without break bit for keyboard */
    uint8_t ascii;
    uint8_t make;       /* 1=make, 0=break */
    uint8_t buttons;
    uint8_t focused;    /* 0=lost, 1=gained for INPUT_FOCUS */
    uint8_t event_mask;
    uint16_t ax, bx, cx, dx;
    int x, y;
    uint16_t handler_seg, handler_off;
    const char *source; /* keyboard source (enter/tick/block/int16/dos/wait) */
} EnhInputEvent;

typedef struct EnhAudioEvent {
    uint8_t is_output;
    uint8_t handled;
    uint8_t speaker_on;
    uint16_t port;
    uint8_t value;
    unsigned freq;
    unsigned samples;
    int muted;
    float gain;
    /* ENH_EVENT_AUDIO_PCM only: writable mixed PCM block valid during the
     * callback; NULL when dispatched through the legacy helper.  When the
     * enhancement layer is active an audio.pcm hook is invoked on the audio
     * thread (cpu == NULL), so it must not touch guest/CPU state. */
    int16_t *pcm;
} EnhAudioEvent;

typedef struct EnhTimerEvent {
    unsigned long tick;      /* timer trampoline sequence for TIMER_TICK */
    const char *checkpoint;  /* checkpoint name for STATE_CHECKPOINT */
    unsigned long long host_ms;
} EnhTimerEvent;

typedef struct EnhGuestEvent {
    const RecompSymbol *symbol; /* generated metadata record, or NULL */
    const char *lifted_name;    /* e.g. fn_261CC */
    const char *symbol_id;      /* catalog id or NULL */
    const char *symbol_name;    /* semantic name or NULL */
    const char *module;         /* module id or NULL */
    uint32_t linear;
    int16_t overlay;
    uint16_t cs;
    uint16_t sp;
} EnhGuestEvent;

typedef struct EnhOverlayEvent {
    int index;
    const char *name;
    unsigned segment;
    uint32_t base_linear;
    unsigned code_len;
} EnhOverlayEvent;

typedef struct EnhEvent {
    EnhEventKind kind;
    const char *event_name;  /* canonical name, filled by dispatch */
    unsigned long sequence;  /* 1-based event dispatch sequence */
    union {
        EnhDosEvent dos;
        EnhVideoEvent video;
        EnhInputEvent input;
        EnhAudioEvent audio;
        EnhTimerEvent timer;
        EnhGuestEvent guest;
        EnhOverlayEvent overlay;
    } u;
} EnhEvent;

typedef int (*EnhHookFn)(void *user, CPU *cpu, const EnhEvent *event);

typedef struct EnhanceHookDesc {
    const char *name;          /* unique hook name, e.g. guest-trace:mz_entry */
    EnhEventKind kind;         /* event category */
    const char *symbol;        /* catalog id or lifted name; required for
                                * ENH_EVENT_GUEST_FUNCTION, must be NULL
                                * otherwise */
    EnhHookFn fn;              /* callback */
    void *user;                /* opaque user pointer */
    int priority;              /* lower runs first; equal keeps registration order */
} EnhanceHookDesc;

/* ---- configuration / lifecycle ---------------------------------------- */

/* Validate a comma/semicolon/space-separated feature list.  Empty, "none",
 * "off" and "0" (case-insensitive) mean no features.  Returns 0 on success,
 * -1 with enhancements_last_error() set on failure; does not mutate state. */
int enhancements_check_spec(const char *spec);

/* Reset the layer and enable exactly the listed features.  With an empty /
 * none spec this leaves the layer completely inactive (default path).  Returns
 * 0 on success, -1 with last_error set on failure (previous state is cleared). */
int enhancements_configure(const char *spec);

int enhancements_enable_feature(const char *name);
int enhancements_feature_enabled(const char *name);
int enhancements_enabled(void);
void enhancements_reset(void);
const char *enhancements_last_error(void);

/* Register/unregister a typed hook.  Registration is independent of features
 * (host extensions may register directly); any active hook makes the layer
 * active.  Guest-function targets must resolve to a cataloged function in the
 * generated symbol metadata. */
int enhancements_register(const EnhanceHookDesc *desc);
int enhancements_unregister(const char *name);

/* Telemetry/log controls.  Generic hook-fire `[ENH] fire ...` lines and the
 * exit summary are emitted when SIMEARTH_ENHANCE_TRACE is truthy or
 * SIMEARTH_TRACE is set.  Feature-specific messages (guest-trace entry lines,
 * mute-focus transitions) are emitted whenever that feature is enabled. */
int  enhancements_trace_enabled(void);
void enhancements_set_trace(int on); /* on=0/1 override; -1 restores auto */
const char *enhancements_event_name(EnhEventKind kind);

/* Generated metadata helpers. */
const RecompSymbol *enhancements_symbol_for_lifted(const char *lifted_name);

/* Hook/event statistics (available to selftests and the exit summary). */
unsigned long enhancements_hook_fires(const char *name);
unsigned long enhancements_event_fires(EnhEventKind kind);
unsigned long enhancements_total_dispatches(void);
unsigned long enhancements_total_hook_fires(void);
unsigned enhancements_hook_count(void);

/* ---- typed boundary dispatch helpers ---------------------------------- */

/* All helpers are no-ops while the layer is inactive. */
void enhancements_dispatch_dos_int21(CPU *cpu, int phase, uint8_t ah);
void enhancements_dispatch_dos_file(CPU *cpu, uint8_t file_op,
                                    const char *path, uint16_t handle,
                                    uint32_t count, long result, int ok,
                                    uint8_t mode);
void enhancements_dispatch_bios_int10(CPU *cpu, int phase);
void enhancements_dispatch_video_mode(CPU *cpu, uint8_t old_mode,
                                      uint8_t new_mode);
void enhancements_dispatch_video_present(CPU *cpu, int width, int height);
void enhancements_dispatch_bios_int16(CPU *cpu, int phase);
void enhancements_dispatch_keyboard(CPU *cpu, uint8_t scan, uint8_t ascii,
                                    int make, const char *source,
                                    uint16_t vec_seg, uint16_t vec_off);
void enhancements_dispatch_mouse(CPU *cpu, int event_mask, int buttons,
                                 int x, int y, uint16_t handler_seg,
                                 uint16_t handler_off);
void enhancements_dispatch_mouse_int33(CPU *cpu, int phase);
void enhancements_dispatch_focus(CPU *cpu, int focused);
void enhancements_dispatch_audio_init(CPU *cpu);
void enhancements_dispatch_audio_port(CPU *cpu, int is_output, uint16_t port,
                                      uint8_t value, int handled);
void enhancements_dispatch_audio_speaker(CPU *cpu, int on, unsigned freq);
/* Legacy metadata-only audio.pcm helper (pcm == NULL). */
void enhancements_dispatch_audio_pcm(CPU *cpu, unsigned samples, int muted,
                                     float gain);
/* Live mixed-PCM dispatch with the writable int16 buffer (audio_fill bridge). */
void enhancements_dispatch_audio_pcm_buffer(CPU *cpu, int16_t *pcm,
                                            unsigned samples, int muted,
                                            float gain);
void enhancements_dispatch_timer_tick(CPU *cpu, unsigned long tick);
void enhancements_checkpoint(CPU *cpu, const char *name);
void enhancements_dispatch_overlay_load(CPU *cpu, int index, const char *name,
                                        unsigned segment, uint32_t base_linear,
                                        unsigned code_len);

/* Generic dispatch for custom/state events and direct selftest use. */
int  enhancements_dispatch(CPU *cpu, EnhEvent *event);

/* Guest lifted-function entry hook used by recomp_enter()/RECOMP_ENTER.
 * Returns nonzero when a guest hook requested ENH_HOOK_SKIP_DEFAULT (body
 * override); 0 otherwise. */
int  enhancements_guest_enter(CPU *cpu, const char *lifted_name);

/* Emit the `[ENH] summary ...` telemetry line (no output when inactive). */
void enhancements_report(CPU *cpu);

#endif /* SIMEARTH_ENHANCEMENTS_H */
