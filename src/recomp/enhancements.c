/*
 * enhancements.c - opt-in host-owned extension / hook layer (Phase 6.1).
 *
 * Default-off: when no feature/hook is active every dispatch helper returns
 * immediately; no logging, no allocations, no file or guest-state changes.
 * See docs/ENHANCEMENTS.md for the API, events, features and fidelity notes.
 */
#include "enhancements.h"
#include "log_line.h"
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

#define ENH_MAX_HOOKS 128
#define ENH_MAX_FEATURES 16
#define ENH_NAME_LEN 64
#define ENH_TOKEN_LEN 64
#define ENH_ERR_LEN 256

typedef struct EnhHook {
    int used;
    int owner;              /* feature index or -1 for direct registration */
    char name[ENH_NAME_LEN];
    EnhEventKind kind;
    EnhHookFn fn;
    void *user;
    int priority;
    const RecompSymbol *symbol; /* guest.function only */
    const char *lifted_name;    /* symbol->lifted_name or NULL */
    unsigned long fires;
} EnhHook;

typedef struct EnhFeatureDesc {
    const char *id;
    const char *summary;
    int (*enable)(int owner);
    void (*disable)(void);
} EnhFeatureDesc;

static EnhHook g_hooks[ENH_MAX_HOOKS];
static unsigned g_hook_count;
static unsigned g_guest_hook_count;

static char g_last_error[ENH_ERR_LEN];

static unsigned long g_dispatch_total;
static unsigned long g_hook_fire_total;
static unsigned long g_event_fires[ENH_EVENT_COUNT];

static int g_enh_active;
static int g_trace_override = -1;
static int g_trace_cached = -1;

static int feature_enable_guest_trace(int owner);
static int feature_enable_mute_focus(int owner);
static void feature_disable_mute_focus(void);
static int feature_enable_menu_es(int owner);
static int feature_enable_reference_audio(int owner);
static void feature_disable_reference_audio(void);
static int enh_has_pcm_hooks(void);
static void enh_sync_audio_pcm_hook(void);
static void enhancements_pcm_bridge(void *user, int16_t *pcm, unsigned samples,
                                    int muted, float gain);
static volatile int g_pcm_bridge_busy;

/* Counter increments may run on the audio thread (audio.pcm) while the main
 * thread dispatches other events, so keep the shared counters single-word
 * atomic instead of plain read-modify-write. */
#if defined(_MSC_VER)
static unsigned long enh_atomic_inc(unsigned long *p)
{
    return (unsigned long)_InterlockedIncrement((volatile long *)p);
}
#else
static unsigned long enh_atomic_inc(unsigned long *p)
{
    return __atomic_add_fetch(p, 1UL, __ATOMIC_RELAXED);
}
#endif

static const EnhFeatureDesc g_features[] = {
    {
        "guest-trace",
        "trace named curated guest-function entries (generated symbol metadata)",
        feature_enable_guest_trace,
        NULL
    },
    {
        "mute-focus",
        "mute host audio while the window is unfocused, restore on focus gain",
        feature_enable_mute_focus,
        feature_disable_mute_focus
    },
    {
        "menu-es",
        "research prototype: Spanish menu bar, File and Options labels",
        feature_enable_menu_es,
        NULL
    },
    {
        "reference-audio",
        "closer AdLib, Covox and Tandy synthesis (docs/AUDIO.md)",
        feature_enable_reference_audio,
        feature_disable_reference_audio
    },
};
static const unsigned g_feature_count =
    (unsigned)(sizeof g_features / sizeof g_features[0]);

static int g_feature_enabled[ENH_MAX_FEATURES];

static const char *const g_event_names[ENH_EVENT_COUNT] = {
    "dos.int21",
    "dos.file",
    "bios.int10",
    "video.mode",
    "video.present",
    "bios.int16",
    "input.keyboard",
    "input.mouse",
    "input.int33",
    "input.focus",
    "audio.init",
    "audio.port",
    "audio.pcm",
    "timer.tick",
    "state.checkpoint",
    "guest.function",
    "overlay.load",
};

/* ---- small helpers ------------------------------------------------------ */

static void enh_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
}

static void enh_clear_error(void)
{
    g_last_error[0] = '\0';
}

static int enh_truthy(const char *s)
{
    if (!s || !*s) return 0;
    if (!strcmp(s, "0") || !strcmp(s, "false") || !strcmp(s, "no") ||
        !strcmp(s, "off"))
        return 0;
    return 1;
}

static void enh_norm_name(const char *in, char *out, size_t outsz)
{
    size_t j = 0;
    if (!outsz) return;
    for (; in && *in && j + 1 < outsz; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '_') c = '-';
        else c = (unsigned char)tolower(c);
        out[j++] = (char)c;
    }
    out[j] = '\0';
}

static int enh_find_feature(const char *token)
{
    char norm[ENH_NAME_LEN];
    if (!token || !*token) return -1;
    enh_norm_name(token, norm, sizeof norm);
    for (unsigned i = 0; i < g_feature_count; i++) {
        char fid[ENH_NAME_LEN];
        enh_norm_name(g_features[i].id, fid, sizeof fid);
        if (!strcmp(norm, fid)) return (int)i;
    }
    return -1;
}

static void enh_update_active(void)
{
    int active = g_hook_count > 0;
    for (unsigned i = 0; i < g_feature_count; i++)
        if (g_feature_enabled[i]) active = 1;
    g_enh_active = active;
}

static void enh_remove_owner_hooks(int owner)
{
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        EnhHook *h = &g_hooks[i];
        if (!h->used || h->owner != owner) continue;
        if (h->kind == ENH_EVENT_GUEST_FUNCTION && g_guest_hook_count)
            g_guest_hook_count--;
        if (g_hook_count) g_hook_count--;
        memset(h, 0, sizeof *h);
    }
    enh_update_active();
    enh_sync_audio_pcm_hook();
}

static const RecompSymbol *enh_resolve_guest_symbol(const char *target)
{
    if (!target || !*target) return NULL;
    const RecompSymbol *s = recomp_symbol_lookup_id(target);
    if (s && s->section == RECOMP_SYMBOL_FUNCTION) return s;
    for (unsigned i = 0; i < g_recomp_symbol_count; i++) {
        const RecompSymbol *c = &g_recomp_symbols[i];
        if (c->section != RECOMP_SYMBOL_FUNCTION) continue;
        if (c->lifted_name && !strcmp(c->lifted_name, target)) return c;
        if (c->name && !strcmp(c->name, target)) return c;
    }
    return NULL;
}

const RecompSymbol *enhancements_symbol_for_lifted(const char *lifted_name)
{
    if (!lifted_name || !*lifted_name) return NULL;
    for (unsigned i = 0; i < g_recomp_symbol_count; i++) {
        const RecompSymbol *c = &g_recomp_symbols[i];
        if (c->section == RECOMP_SYMBOL_FUNCTION && c->lifted_name &&
            !strcmp(c->lifted_name, lifted_name))
            return c;
    }
    return NULL;
}

static void enh_trace_log(const char *fmt, ...)
{
    if (!enhancements_trace_enabled()) return;
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

static void enh_feature_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

/* ---- registration ------------------------------------------------------- */

static int enh_register_owned(int owner, const EnhanceHookDesc *desc)
{
    if (!desc || !desc->name || !*desc->name || !desc->fn) {
        enh_set_error("invalid hook descriptor");
        return -1;
    }
    if (desc->kind < 0 || desc->kind >= ENH_EVENT_COUNT) {
        enh_set_error("invalid hook event kind %d", (int)desc->kind);
        return -1;
    }
    if (strlen(desc->name) >= ENH_NAME_LEN) {
        enh_set_error("hook name too long");
        return -1;
    }
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        if (g_hooks[i].used && !strcmp(g_hooks[i].name, desc->name)) {
            enh_set_error("duplicate hook name '%s'", desc->name);
            return -1;
        }
    }
    const RecompSymbol *sym = NULL;
    const char *lifted = NULL;
    if (desc->kind == ENH_EVENT_GUEST_FUNCTION) {
        if (!desc->symbol || !*desc->symbol) {
            enh_set_error("guest.function hook '%s' requires a symbol target",
                          desc->name);
            return -1;
        }
        sym = enh_resolve_guest_symbol(desc->symbol);
        if (!sym || !sym->lifted_name) {
            enh_set_error("unknown guest function symbol '%s'", desc->symbol);
            return -1;
        }
        lifted = sym->lifted_name;
    } else if (desc->symbol && *desc->symbol) {
        enh_set_error("symbol target is only valid for guest.function hooks");
        return -1;
    }
    EnhHook *slot = NULL;
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        if (!g_hooks[i].used) { slot = &g_hooks[i]; break; }
    }
    if (!slot) {
        enh_set_error("hook table full (%d hooks)", ENH_MAX_HOOKS);
        return -1;
    }
    memset(slot, 0, sizeof *slot);
    slot->used = 1;
    slot->owner = owner;
    snprintf(slot->name, sizeof slot->name, "%s", desc->name);
    slot->kind = desc->kind;
    slot->fn = desc->fn;
    slot->user = desc->user;
    slot->priority = desc->priority;
    slot->symbol = sym;
    slot->lifted_name = lifted;
    g_hook_count++;
    if (desc->kind == ENH_EVENT_GUEST_FUNCTION) g_guest_hook_count++;
    enh_update_active();
    enh_sync_audio_pcm_hook();
    return 0;
}

int enhancements_register(const EnhanceHookDesc *desc)
{
    return enh_register_owned(-1, desc);
}

int enhancements_unregister(const char *name)
{
    if (!name || !*name) return -1;
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        EnhHook *h = &g_hooks[i];
        if (!h->used || strcmp(h->name, name) != 0) continue;
        if (h->kind == ENH_EVENT_GUEST_FUNCTION && g_guest_hook_count)
            g_guest_hook_count--;
        if (g_hook_count) g_hook_count--;
        memset(h, 0, sizeof *h);
        enh_update_active();
        enh_sync_audio_pcm_hook();
        return 0;
    }
    return -1;
}

/* ---- configuration ------------------------------------------------------ */

static int enh_parse_spec(const char *spec, int *out_indices, int *out_count)
{
    int count = 0;
    int saw_none = 0;
    if (!spec) spec = "";
    const char *p = spec;
    while (*p) {
        while (*p == ',' || *p == ';' || isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char token[ENH_TOKEN_LEN];
        size_t n = 0;
        while (*p && *p != ',' && *p != ';' && !isspace((unsigned char)*p)) {
            if (n + 1 >= sizeof token) {
                enh_set_error("enhancement name too long");
                return -1;
            }
            token[n++] = *p++;
        }
        token[n] = '\0';
        char norm[ENH_NAME_LEN];
        enh_norm_name(token, norm, sizeof norm);
        if (!strcmp(norm, "none") || !strcmp(norm, "off") ||
            !strcmp(norm, "0")) {
            saw_none = 1;
            continue;
        }
        int idx = enh_find_feature(token);
        if (idx < 0) {
            char known[ENH_MAX_FEATURES * ENH_NAME_LEN];
            known[0] = '\0';
            for (unsigned i = 0; i < g_feature_count; i++) {
                if (i) strncat(known, ", ", sizeof known - strlen(known) - 1);
                strncat(known, g_features[i].id,
                        sizeof known - strlen(known) - 1);
            }
            enh_set_error("unknown enhancement '%s' (known: %s)", token, known);
            return -1;
        }
        int dup = 0;
        for (int i = 0; i < count; i++) {
            if (out_indices[i] == idx) { dup = 1; break; }
        }
        if (!dup) {
            if (count >= ENH_MAX_FEATURES) {
                enh_set_error("too many enhancements");
                return -1;
            }
            out_indices[count++] = idx;
        }
    }
    if (saw_none) {
        if (count > 0) {
            enh_set_error("'none'/'off' cannot be combined with feature names");
            return -1;
        }
        count = 0;
    }
    *out_count = count;
    return 0;
}

int enhancements_check_spec(const char *spec)
{
    int indices[ENH_MAX_FEATURES];
    int count = 0;
    enh_clear_error();
    return enh_parse_spec(spec, indices, &count);
}

static void enh_log_enabled_features(void)
{
    if (!g_enh_active) return;
    char list[256];
    list[0] = '\0';
    for (unsigned i = 0; i < g_feature_count; i++) {
        if (!g_feature_enabled[i]) continue;
        if (list[0]) strncat(list, ",", sizeof list - strlen(list) - 1);
        strncat(list, g_features[i].id, sizeof list - strlen(list) - 1);
    }
    if (!list[0]) snprintf(list, sizeof list, "hooks-only");
    fprintf(stderr, "[ENH] enabled features=%s\n", list);
}

int enhancements_configure(const char *spec)
{
    int indices[ENH_MAX_FEATURES];
    int count = 0;
    enh_clear_error();
    if (enh_parse_spec(spec, indices, &count) != 0) return -1;
    enhancements_reset();
    for (int i = 0; i < count; i++) {
        int idx = indices[i];
        if (g_feature_enabled[idx]) continue;
        if (g_features[idx].enable &&
            g_features[idx].enable(idx) != 0) {
            char msg[ENH_ERR_LEN];
            snprintf(msg, sizeof msg, "%s", g_last_error);
            enhancements_reset();
            snprintf(g_last_error, sizeof g_last_error, "%s", msg);
            return -1;
        }
        g_feature_enabled[idx] = 1;
    }
    enh_clear_error();
    enh_update_active();
    enh_sync_audio_pcm_hook();
    enh_log_enabled_features();
    return 0;
}

int enhancements_enable_feature(const char *name)
{
    enh_clear_error();
    int idx = enh_find_feature(name);
    if (idx < 0) {
        enh_set_error("unknown enhancement '%s'", name ? name : "");
        return -1;
    }
    if (g_feature_enabled[idx]) return 0;
    if (g_features[idx].enable && g_features[idx].enable(idx) != 0) {
        enh_remove_owner_hooks(idx);
        return -1;
    }
    g_feature_enabled[idx] = 1;
    enh_clear_error();
    enh_update_active();
    enh_sync_audio_pcm_hook();
    enh_log_enabled_features();
    return 0;
}

int enhancements_feature_enabled(const char *name)
{
    int idx = enh_find_feature(name);
    if (idx < 0) return 0;
    return g_feature_enabled[idx] ? 1 : 0;
}

int enhancements_enabled(void)
{
    return g_enh_active;
}

void enhancements_reset(void)
{
    for (unsigned i = 0; i < g_feature_count; i++) {
        if (g_feature_enabled[i] && g_features[i].disable)
            g_features[i].disable();
        g_feature_enabled[i] = 0;
    }
    memset(g_hooks, 0, sizeof g_hooks);
    g_hook_count = 0;
    g_guest_hook_count = 0;
    memset(g_event_fires, 0, sizeof g_event_fires);
    g_dispatch_total = 0;
    g_hook_fire_total = 0;
    g_trace_override = -1;
    g_trace_cached = -1;
    enh_clear_error();
    enh_update_active();
    enh_sync_audio_pcm_hook();
}

const char *enhancements_last_error(void)
{
    return g_last_error;
}

int enhancements_trace_enabled(void)
{
    if (g_trace_override >= 0) return g_trace_override;
    if (g_trace_cached < 0) {
        const char *s = getenv("SIMEARTH_ENHANCE_TRACE");
        int on;
        if (s && *s) on = enh_truthy(s);
        else on = trace_enabled() ? 1 : 0;
        g_trace_cached = on;
    }
    return g_trace_cached;
}

void enhancements_set_trace(int on)
{
    if (on < 0) {
        g_trace_override = -1;
        g_trace_cached = -1;
    } else {
        g_trace_override = on ? 1 : 0;
        g_trace_cached = g_trace_override;
    }
}

const char *enhancements_event_name(EnhEventKind kind)
{
    if (kind < 0 || kind >= ENH_EVENT_COUNT) return "invalid";
    return g_event_names[kind];
}

/* ---- statistics --------------------------------------------------------- */

unsigned long enhancements_hook_fires(const char *name)
{
    if (!name) return 0;
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++)
        if (g_hooks[i].used && !strcmp(g_hooks[i].name, name))
            return g_hooks[i].fires;
    return 0;
}

unsigned long enhancements_event_fires(EnhEventKind kind)
{
    if (kind < 0 || kind >= ENH_EVENT_COUNT) return 0;
    return g_event_fires[kind];
}

unsigned long enhancements_total_dispatches(void) { return g_dispatch_total; }
unsigned long enhancements_total_hook_fires(void) { return g_hook_fire_total; }
unsigned enhancements_hook_count(void) { return g_hook_count; }

/* ---- dispatch ----------------------------------------------------------- */

static int enh_has_pcm_hooks(void)
{
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        if (g_hooks[i].used && g_hooks[i].kind == ENH_EVENT_AUDIO_PCM)
            return 1;
    }
    return 0;
}

static void enh_sync_audio_pcm_hook(void)
{
    if (g_enh_active && enh_has_pcm_hooks())
        (void)audio_set_pcm_hook(enhancements_pcm_bridge, NULL);
    else
        (void)audio_set_pcm_hook(NULL, NULL);
}

static void enhancements_pcm_bridge(void *user, int16_t *pcm, unsigned samples,
                                    int muted, float gain)
{
    (void)user;
    if (!g_enh_active || g_pcm_bridge_busy) return;
    g_pcm_bridge_busy = 1;
    enhancements_dispatch_audio_pcm_buffer(NULL, pcm, samples, muted, gain);
    g_pcm_bridge_busy = 0;
}

int enhancements_dispatch(CPU *cpu, EnhEvent *ev)
{
    if (!g_enh_active || !ev) return 0;
    if (ev->kind < 0 || ev->kind >= ENH_EVENT_COUNT) return 0;
    ev->event_name = g_event_names[ev->kind];
    ev->sequence = enh_atomic_inc(&g_dispatch_total);
    enh_atomic_inc(&g_event_fires[ev->kind]);

    EnhHook *match[ENH_MAX_HOOKS];
    int n = 0;
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        EnhHook *h = &g_hooks[i];
        if (!h->used || h->kind != ev->kind) continue;
        if (ev->kind == ENH_EVENT_GUEST_FUNCTION) {
            if (ev->u.guest.symbol) {
                if (h->symbol != ev->u.guest.symbol) continue;
            } else if (ev->u.guest.lifted_name && h->lifted_name) {
                if (strcmp(ev->u.guest.lifted_name, h->lifted_name) != 0)
                    continue;
            } else {
                continue;
            }
        }
        match[n++] = h;
    }
    /* Stable insertion sort by priority (lower first). */
    for (int i = 1; i < n; i++) {
        EnhHook *key = match[i];
        int j = i - 1;
        while (j >= 0 && match[j]->priority > key->priority) {
            match[j + 1] = match[j];
            j--;
        }
        match[j + 1] = key;
    }
    int skip = 0;
    for (int i = 0; i < n; i++) {
        EnhHook *h = match[i];
        if (!h->used) continue;
        unsigned long fires = enh_atomic_inc(&h->fires);
        enh_atomic_inc(&g_hook_fire_total);
        enh_trace_log("[ENH] fire hook=%s event=%s seq=%lu hook_fires=%lu\n",
                      h->name, ev->event_name, ev->sequence, fires);
        int rc = h->fn(h->user, cpu, ev);
        if (rc == ENH_HOOK_SKIP_DEFAULT) skip = 1;
    }
    return skip;
}

int enhancements_guest_enter(CPU *cpu, const char *lifted_name)
{
    if (!g_enh_active || g_guest_hook_count == 0 || !lifted_name)
        return 0;
    const RecompSymbol *sym = NULL;
    for (unsigned i = 0; i < ENH_MAX_HOOKS; i++) {
        EnhHook *h = &g_hooks[i];
        if (!h->used || h->kind != ENH_EVENT_GUEST_FUNCTION) continue;
        if (h->lifted_name && !strcmp(h->lifted_name, lifted_name)) {
            sym = h->symbol;
            break;
        }
    }
    if (!sym) return 0;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_GUEST_FUNCTION;
    ev.u.guest.symbol = sym;
    ev.u.guest.lifted_name = sym->lifted_name ? sym->lifted_name : lifted_name;
    ev.u.guest.symbol_id = sym->id;
    ev.u.guest.symbol_name = sym->name;
    ev.u.guest.module = recomp_symbol_module_name(sym->module);
    ev.u.guest.linear = sym->linear;
    ev.u.guest.overlay = sym->overlay;
    ev.u.guest.cs = cpu ? cpu->cs : 0;
    ev.u.guest.sp = cpu ? cpu->sp : 0;
    return enhancements_dispatch(cpu, &ev);
}

/* ---- typed dispatch helpers ------------------------------------------- */

void enhancements_dispatch_dos_int21(CPU *cpu, int phase, uint8_t ah)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_DOS_INT21;
    ev.u.dos.phase = (uint8_t)phase;
    ev.u.dos.ah = ah;
    ev.u.dos.ax = cpu ? cpu->ax : 0;
    ev.u.dos.bx = cpu ? cpu->bx : 0;
    ev.u.dos.cx = cpu ? cpu->cx : 0;
    ev.u.dos.dx = cpu ? cpu->dx : 0;
    ev.u.dos.ds = cpu ? cpu->ds : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_dos_file(CPU *cpu, uint8_t file_op,
                                    const char *path, uint16_t handle,
                                    uint32_t count, long result, int ok,
                                    uint8_t mode)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_DOS_FILE;
    ev.u.dos.file_op = file_op;
    ev.u.dos.path = path;
    ev.u.dos.handle = handle;
    ev.u.dos.count = count;
    ev.u.dos.result = result;
    ev.u.dos.ok = ok ? 1 : 0;
    ev.u.dos.mode = mode;
    ev.u.dos.ax = cpu ? cpu->ax : 0;
    ev.u.dos.bx = cpu ? cpu->bx : 0;
    ev.u.dos.cx = cpu ? cpu->cx : 0;
    ev.u.dos.dx = cpu ? cpu->dx : 0;
    ev.u.dos.ds = cpu ? cpu->ds : 0;
    if (cpu) ev.u.dos.ok = (cpu->flags & FLAG_CF) ? 0 : 1;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_bios_int10(CPU *cpu, int phase)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_BIOS_INT10;
    ev.u.video.phase = (uint8_t)phase;
    ev.u.video.ah = cpu ? cpu->ah : 0;
    ev.u.video.al = cpu ? cpu->al : 0;
    ev.u.video.ax = cpu ? cpu->ax : 0;
    ev.u.video.bx = cpu ? cpu->bx : 0;
    ev.u.video.cx = cpu ? cpu->cx : 0;
    ev.u.video.dx = cpu ? cpu->dx : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_video_mode(CPU *cpu, uint8_t old_mode,
                                      uint8_t new_mode)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_VIDEO_MODE;
    ev.u.video.old_mode = old_mode;
    ev.u.video.new_mode = new_mode;
    ev.u.video.ah = cpu ? cpu->ah : 0;
    ev.u.video.al = cpu ? cpu->al : 0;
    ev.u.video.ax = cpu ? cpu->ax : 0;
    ev.u.video.bx = cpu ? cpu->bx : 0;
    ev.u.video.cx = cpu ? cpu->cx : 0;
    ev.u.video.dx = cpu ? cpu->dx : 0;
    if (cpu) ev.u.video.planar = (new_mode == 0x0F || new_mode == 0x10 ||
                                  new_mode == 0x11 || new_mode == 0x12) ? 1 : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_video_present(CPU *cpu, int width, int height)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_VIDEO_PRESENT;
    ev.u.video.width = width;
    ev.u.video.height = height;
    ev.u.video.frame = g_event_fires[ENH_EVENT_VIDEO_PRESENT] + 1;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_bios_int16(CPU *cpu, int phase)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_BIOS_INT16;
    ev.u.input.phase = (uint8_t)phase;
    ev.u.input.ax = cpu ? cpu->ax : 0;
    ev.u.input.bx = cpu ? cpu->bx : 0;
    ev.u.input.cx = cpu ? cpu->cx : 0;
    ev.u.input.dx = cpu ? cpu->dx : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_keyboard(CPU *cpu, uint8_t scan, uint8_t ascii,
                                    int make, const char *source,
                                    uint16_t vec_seg, uint16_t vec_off)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_INPUT_KEYBOARD;
    ev.u.input.scan = scan;
    ev.u.input.ascii = ascii;
    ev.u.input.make = make ? 1 : 0;
    ev.u.input.source = source;
    ev.u.input.handler_seg = vec_seg;
    ev.u.input.handler_off = vec_off;
    ev.u.input.ax = cpu ? cpu->ax : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_mouse(CPU *cpu, int event_mask, int buttons,
                                 int x, int y, uint16_t handler_seg,
                                 uint16_t handler_off)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_INPUT_MOUSE;
    ev.u.input.event_mask = (uint8_t)event_mask;
    ev.u.input.buttons = (uint8_t)buttons;
    ev.u.input.x = x;
    ev.u.input.y = y;
    ev.u.input.handler_seg = handler_seg;
    ev.u.input.handler_off = handler_off;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_mouse_int33(CPU *cpu, int phase)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_INPUT_INT33;
    ev.u.input.phase = (uint8_t)phase;
    ev.u.input.ax = cpu ? cpu->ax : 0;
    ev.u.input.bx = cpu ? cpu->bx : 0;
    ev.u.input.cx = cpu ? cpu->cx : 0;
    ev.u.input.dx = cpu ? cpu->dx : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_focus(CPU *cpu, int focused)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_INPUT_FOCUS;
    ev.u.input.focused = focused ? 1 : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_audio_init(CPU *cpu)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_AUDIO_INIT;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_audio_port(CPU *cpu, int is_output, uint16_t port,
                                      uint8_t value, int handled)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_AUDIO_PORT;
    ev.u.audio.is_output = is_output ? 1 : 0;
    ev.u.audio.port = port;
    ev.u.audio.value = value;
    ev.u.audio.handled = handled ? 1 : 0;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_audio_speaker(CPU *cpu, int on, unsigned freq)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_AUDIO_PORT;
    ev.u.audio.is_output = 1;
    ev.u.audio.handled = 1;
    ev.u.audio.port = 0x61;
    ev.u.audio.value = (uint8_t)(on ? 1 : 0);
    ev.u.audio.speaker_on = on ? 1 : 0;
    ev.u.audio.freq = freq;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_audio_pcm(CPU *cpu, unsigned samples, int muted,
                                     float gain)
{
    enhancements_dispatch_audio_pcm_buffer(cpu, NULL, samples, muted, gain);
}

void enhancements_dispatch_audio_pcm_buffer(CPU *cpu, int16_t *pcm,
                                            unsigned samples, int muted,
                                            float gain)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_AUDIO_PCM;
    ev.u.audio.samples = samples;
    ev.u.audio.muted = muted;
    ev.u.audio.gain = gain;
    ev.u.audio.pcm = pcm;
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_timer_tick(CPU *cpu, unsigned long tick)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_TIMER_TICK;
    ev.u.timer.tick = tick;
    ev.u.timer.host_ms = (unsigned long long)host_ms();
    enhancements_dispatch(cpu, &ev);
}

void enhancements_checkpoint(CPU *cpu, const char *name)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_STATE_CHECKPOINT;
    ev.u.timer.checkpoint = name ? name : "";
    ev.u.timer.host_ms = (unsigned long long)host_ms();
    enhancements_dispatch(cpu, &ev);
}

void enhancements_dispatch_overlay_load(CPU *cpu, int index, const char *name,
                                        unsigned segment, uint32_t base_linear,
                                        unsigned code_len)
{
    if (!g_enh_active) return;
    EnhEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = ENH_EVENT_OVERLAY_LOAD;
    ev.u.overlay.index = index;
    ev.u.overlay.name = name;
    ev.u.overlay.segment = segment;
    ev.u.overlay.base_linear = base_linear;
    ev.u.overlay.code_len = code_len;
    enhancements_dispatch(cpu, &ev);
}

/* ---- pilot feature: guest-trace ---------------------------------------- */

static const char *const g_guest_trace_defaults[] = {
    "mz_entry",
    "overlay_manager_init",
    "crt_startup",
    "config_file_parser",
    "copyprotect_answer_compare",
    "ui_quit_command",
    "audio_play_start",
    "audio_mode_init",
    "audio_mode_reset",
};

static int guest_trace_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user;
    (void)cpu;
    const EnhGuestEvent *g = &ev->u.guest;
    enh_feature_log("[ENH] guest id=%s name=%s lifted=%s linear=%05X "
                    "module=%s overlay=%d cs=%04X sp=%04X\n",
                    g->symbol_id ? g->symbol_id : "?",
                    g->symbol_name ? g->symbol_name : "?",
                    g->lifted_name ? g->lifted_name : "?",
                    (unsigned)g->linear,
                    g->module ? g->module : "?",
                    (int)g->overlay, (unsigned)g->cs, (unsigned)g->sp);
    return ENH_HOOK_CONTINUE;
}

static int guest_trace_register_symbol(int owner, const RecompSymbol *sym)
{
    if (!sym || !sym->id) return -1;
    char hname[ENH_NAME_LEN];
    snprintf(hname, sizeof hname, "guest-trace:%s", sym->id);
    EnhanceHookDesc desc;
    memset(&desc, 0, sizeof desc);
    desc.name = hname;
    desc.kind = ENH_EVENT_GUEST_FUNCTION;
    desc.symbol = sym->id;
    desc.fn = guest_trace_hook;
    desc.priority = 0;
    return enh_register_owned(owner, &desc);
}

static int feature_enable_guest_trace(int owner)
{
    const RecompSymbol *seen[ENH_MAX_HOOKS];
    int seen_n = 0;
    const char *env = getenv("SIMEARTH_ENHANCE_GUEST");
    if (env && *env) {
        const char *p = env;
        while (*p) {
            while (*p == ',' || *p == ';' || isspace((unsigned char)*p)) p++;
            if (!*p) break;
            char token[ENH_TOKEN_LEN];
            size_t n = 0;
            while (*p && *p != ',' && *p != ';' &&
                   !isspace((unsigned char)*p)) {
                if (n + 1 >= sizeof token) {
                    enh_set_error("guest symbol name too long");
                    enh_remove_owner_hooks(owner);
                    return -1;
                }
                token[n++] = *p++;
            }
            token[n] = '\0';
            const RecompSymbol *sym = enh_resolve_guest_symbol(token);
            if (!sym) {
                enh_set_error("unknown guest function symbol '%s' "
                              "(SIMEARTH_ENHANCE_GUEST)", token);
                enh_remove_owner_hooks(owner);
                return -1;
            }
            int dup = 0;
            for (int i = 0; i < seen_n; i++)
                if (seen[i] == sym) { dup = 1; break; }
            if (dup) continue;
            if (seen_n >= ENH_MAX_HOOKS ||
                guest_trace_register_symbol(owner, sym) != 0) {
                enh_remove_owner_hooks(owner);
                return -1;
            }
            seen[seen_n++] = sym;
        }
    } else {
        for (unsigned i = 0;
             i < (unsigned)(sizeof g_guest_trace_defaults /
                            sizeof g_guest_trace_defaults[0]); i++) {
            const RecompSymbol *sym =
                enh_resolve_guest_symbol(g_guest_trace_defaults[i]);
            if (!sym) {
                enh_set_error("guest-trace: missing catalog symbol '%s'",
                              g_guest_trace_defaults[i]);
                enh_remove_owner_hooks(owner);
                return -1;
            }
            int dup = 0;
            for (int k = 0; k < seen_n; k++)
                if (seen[k] == sym) { dup = 1; break; }
            if (dup) continue;
            if (guest_trace_register_symbol(owner, sym) != 0) {
                enh_remove_owner_hooks(owner);
                return -1;
            }
            seen[seen_n++] = sym;
        }
    }
    return 0;
}

/* ---- pilot feature: mute-focus ----------------------------------------- */

static int g_mf_focused = 1;
static int g_mf_muted;
static int g_mf_saved_mute;

static int mute_focus_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user;
    (void)cpu;
    int focused = ev->u.input.focused ? 1 : 0;
    g_mf_focused = focused;
    if (!focused) {
        if (!g_mf_muted) {
            g_mf_saved_mute = audio_get_master_mute();
            g_mf_muted = 1;
            audio_set_master_mute(1);
            enh_feature_log("[ENH] mute-focus focus=lost muted=1 saved=%d\n",
                            g_mf_saved_mute);
        }
    } else if (g_mf_muted) {
        g_mf_muted = 0;
        audio_set_master_mute(g_mf_saved_mute);
        enh_feature_log("[ENH] mute-focus focus=gained muted=%d\n",
                        g_mf_saved_mute);
    }
    return ENH_HOOK_CONTINUE;
}

static int feature_enable_mute_focus(int owner)
{
    g_mf_focused = 1;
    g_mf_muted = 0;
    g_mf_saved_mute = 0;
    EnhanceHookDesc desc;
    memset(&desc, 0, sizeof desc);
    desc.name = "mute-focus";
    desc.kind = ENH_EVENT_INPUT_FOCUS;
    desc.fn = mute_focus_hook;
    desc.priority = 0;
    return enh_register_owned(owner, &desc);
}

static void feature_disable_mute_focus(void)
{
    if (g_mf_muted) {
        g_mf_muted = 0;
        audio_set_master_mute(g_mf_saved_mute);
    }
    g_mf_focused = 1;
}

/* ---- research prototype: menu-es --------------------------------------- *
 * Spanish labels for the menu bar, File and Options (docs/GUEST_TEXT.md).
 * The guest's menu loader calls ui_menu_bar_draw before it lays out titles,
 * so repointing the labels there lets the guest measure, draw, hit-test and
 * check-mark the translated text itself.  The English strings are not
 * modified, and command numbers come from positions, not text. */

#define MENU_ES_DGROUP      0x5169u
#define MENU_ES_ROOT_PTR    0xA394u  /* ui_menu_root_ptr */
#define MENU_ES_FONT_PTR    0x7FCEu  /* text_font_ptr */
#define MENU_ES_FONT_STRIDE 0x7FD2u
#define MENU_ES_LINE_H      0x7FD4u
#define MENU_ES_CHAR_W      0x7FD6u
#define MENU_ES_SCREEN_W    0x7FAAu
/* Scratch RAM next to the host Speed menu table (E000:0000..0059). */
#define MENU_ES_SCRATCH_SEG 0xE000u
#define MENU_ES_SCRATCH_OFF 0x0100u
#define MENU_ES_SCRATCH_END 0x0400u

typedef struct MenuEsLabel {
    uint8_t list;           /* menu root entry: 0 titles, 1 File, 5 Options */
    uint8_t item;
    const char *en;         /* expected text, without the check-mark byte */
    const char *es;         /* CP437; no '%': the guest draws it as a format */
} MenuEsLabel;

static const MenuEsLabel g_menu_es[] = {
    { 0, 0, "File",                   "Archivo" },
    { 0, 1, "Windows",                "Ventanas" },
    { 0, 2, "Models",                 "Modelos" },
    { 0, 3, "Graphs",                 "Gr\240ficos" },
    { 0, 4, "Options",                "Opciones" },
    { 0, 5, "Speed",                  "Velocidad" },
    { 0, 6, "DataSound",              "Sonido" },
    { 1, 0, "New Planet",             "Nuevo planeta" },
    { 1, 1, "Load Planet",            "Cargar planeta" },
    { 1, 2, "Save Planet",            "Guardar planeta" },
    { 1, 3, "Save As...",             "Guardar como..." },
    { 1, 5, "Snapshot",               "Instant\240nea" },
    { 1, 7, "Quit",                   "Salir" },
    { 5, 0, "Goto Events",            "Ir a los eventos" },
    { 5, 1, "Update Background",      "Actualizar en segundo plano" },
    { 5, 2, "Compress Edit Screen",   "Comprimir pantalla de edici\242n" },
    { 5, 3, "Music",                  "M\243sica" },
    { 5, 4, "Sound Effects",          "Efectos de sonido" },
    { 5, 5, "Messages",               "Mensajes" },
    { 5, 6, "Autoscroll",             "Desplazamiento autom\240tico" },
    { 5, 8, "Save Options & Windows", "Guardar opciones y ventanas" },
};
#define MENU_ES_COUNT ((unsigned)(sizeof g_menu_es / sizeof g_menu_es[0]))

static int g_menu_es_reported;

/* Address of the far pointer to one label. */
static void menu_es_slot(CPU *cpu, const MenuEsLabel *l,
                         uint16_t *seg, uint16_t *off)
{
    uint16_t ro = mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_ROOT_PTR);
    uint16_t rs = mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_ROOT_PTR + 2u);
    uint16_t lo = mem_read16(cpu, rs, (uint16_t)(ro + l->list * 4u));
    *seg = mem_read16(cpu, rs, (uint16_t)(ro + l->list * 4u + 2u));
    *off = (uint16_t)(lo + l->item * 4u);
}

static int menu_es_text_is(CPU *cpu, uint16_t seg, uint16_t off,
                           const char *want)
{
    for (;; off++, want++) {
        if (mem_read8(cpu, seg, off) != (uint8_t)*want) return 0;
        if (!*want) return 1;
    }
}

/* NULL when the labels can be replaced, otherwise why not. */
static const char *menu_es_blocker(CPU *cpu)
{
    unsigned char_w = mem_read8(cpu, MENU_ES_DGROUP, MENU_ES_CHAR_W);
    unsigned title_cols = 0, titles = 0;
    /* Only the BIOS ROM fonts are known to be complete CP437 tables. */
    if (char_w != 8u ||
        mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_FONT_PTR + 2u) < 0xC000u ||
        mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_FONT_STRIDE) !=
            mem_read8(cpu, MENU_ES_DGROUP, MENU_ES_LINE_H))
        return "font";
    for (unsigned i = 0; i < MENU_ES_COUNT; i++) {
        const MenuEsLabel *l = &g_menu_es[i];
        uint16_t seg, off, ts, to;
        menu_es_slot(cpu, l, &seg, &off);
        to = mem_read16(cpu, seg, off);
        ts = mem_read16(cpu, seg, (uint16_t)(off + 2u));
        if (!menu_es_text_is(cpu, ts, (uint16_t)(to + (l->list ? 1u : 0u)),
                             l->en))
            return "labels";
        if (l->list == 0) {
            title_cols += (unsigned)strlen(l->es);
            titles++;
        }
    }
    /* The guest needs at least one column between titles. */
    if (title_cols + titles - 1u >
        mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_SCREEN_W) / char_w)
        return "width";
    return NULL;
}

static int menu_es_hook(void *user, CPU *cpu, const EnhEvent *ev)
{
    uint16_t seg, off, out = MENU_ES_SCRATCH_OFF;
    const char *why;
    (void)user;
    (void)ev;
    if (!cpu || !cpu->mem) return ENH_HOOK_CONTINUE;
    if (!mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_ROOT_PTR) &&
        !mem_read16(cpu, MENU_ES_DGROUP, MENU_ES_ROOT_PTR + 2u))
        return ENH_HOOK_CONTINUE;           /* menu not loaded yet */
    menu_es_slot(cpu, &g_menu_es[0], &seg, &off);
    if (mem_read16(cpu, seg, (uint16_t)(off + 2u)) == MENU_ES_SCRATCH_SEG)
        return ENH_HOOK_CONTINUE;           /* already translated */
    why = menu_es_blocker(cpu);
    if (why) {
        if (!g_menu_es_reported)
            enh_feature_log("[ENH] menu-es kept English (%s)\n", why);
        g_menu_es_reported = 1;
        return ENH_HOOK_CONTINUE;
    }
    for (unsigned i = 0; i < MENU_ES_COUNT; i++) {
        const MenuEsLabel *l = &g_menu_es[i];
        uint16_t start = out;
        if (out + strlen(l->es) + 2u > MENU_ES_SCRATCH_END) break;
        menu_es_slot(cpu, l, &seg, &off);
        if (l->list) {
            /* Carry the current check mark over. */
            uint16_t to = mem_read16(cpu, seg, off);
            uint16_t ts = mem_read16(cpu, seg, (uint16_t)(off + 2u));
            mem_write8(cpu, MENU_ES_SCRATCH_SEG, out++,
                       mem_read8(cpu, ts, to));
        }
        for (const char *p = l->es; ; p++) {
            mem_write8(cpu, MENU_ES_SCRATCH_SEG, out++, (uint8_t)*p);
            if (!*p) break;
        }
        mem_write16(cpu, seg, off, start);
        mem_write16(cpu, seg, (uint16_t)(off + 2u), MENU_ES_SCRATCH_SEG);
    }
    enh_feature_log("[ENH] menu-es translated %u labels\n", MENU_ES_COUNT);
    return ENH_HOOK_CONTINUE;
}

static int feature_enable_menu_es(int owner)
{
    g_menu_es_reported = 0;
    EnhanceHookDesc desc;
    memset(&desc, 0, sizeof desc);
    desc.name = "menu-es";
    desc.kind = ENH_EVENT_GUEST_FUNCTION;
    desc.symbol = "ui_menu_bar_draw";
    desc.fn = menu_es_hook;
    desc.priority = 0;
    return enh_register_owned(owner, &desc);
}

/* ---- feature: reference-audio ------------------------------------------ */

/* Needs no hook: it selects the synth variant in audio.c before audio_init(). */
static int feature_enable_reference_audio(int owner)
{
    (void)owner;
    audio_set_reference_synth(1);
    enh_feature_log("[ENH] reference-audio synth=reference\n");
    return 0;
}

static void feature_disable_reference_audio(void)
{
    audio_set_reference_synth(0);
}

/* ---- report ------------------------------------------------------------- */

void enhancements_report(CPU *cpu)
{
    if (!g_enh_active) return;
    (void)cpu;
    char list[256];
    list[0] = '\0';
    for (unsigned i = 0; i < g_feature_count; i++) {
        if (!g_feature_enabled[i]) continue;
        if (list[0]) strncat(list, ",", sizeof list - strlen(list) - 1);
        strncat(list, g_features[i].id, sizeof list - strlen(list) - 1);
    }
    if (!list[0]) snprintf(list, sizeof list, "hooks-only");
    fprintf(stderr,
            "[ENH] summary features=%s hooks=%u dispatches=%lu hook_fires=%lu\n",
            list, g_hook_count, g_dispatch_total, g_hook_fire_total);
    int first = 1;
    for (int k = 0; k < ENH_EVENT_COUNT; k++) {
        if (!g_event_fires[k]) continue;
        fprintf(stderr, "%s%s=%lu", first ? "[ENH] events " : " ",
                g_event_names[k], g_event_fires[k]);
        first = 0;
    }
    if (!first) fputc('\n', stderr);
}
