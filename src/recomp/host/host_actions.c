/* host_actions.c - host shortcut registry, dispatch, rebinding and profiles.
 * See host_actions.h. */
#include "host_actions.h"
#include "host_gamepad.h"
#include "host_text.h"
#include "../keymap.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define MODS_ALL (HOST_UI_MOD_SHIFT | HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT)
#define EXT HOST_KEY_EXT
#define PAD_PREFIX "Pad:"
#define MOUSE_PREFIX "Mouse:"

enum { ENTRY_MAX = 64, ID_MAX = 32, KEYS_MAX = 160, HELD_MAX = 8 };

/* A profile stores only what differs from the defaults, as text, so entries of
 * actions this build does not have survive a save. */
typedef struct Entry { char id[ID_MAX], keys[KEYS_MAX]; } Entry;
typedef struct Profile {
    char name[HOST_PROFILE_NAME_MAX + 1];
    int n;
    Entry e[ENTRY_MAX];
} Profile;
typedef struct Profiles { int n, active; Profile p[HOST_PROFILES_MAX]; } Profiles;

typedef struct Action {
    const HostActionDef *def;
    HostBinding bind[HOST_ACTION_SLOTS];
} Action;

static HostActionsEnv g_env;
static Action g_act[HOST_ACTIONS_MAX];
static int g_act_n;
static struct { uint8_t kind; uint16_t code; int action; } g_held[HELD_MAX];
static int g_held_n;
static HostCapture g_cap;
static Profiles g_prof, g_undo;
static char g_path[1024];
static int g_file_bad;              /* keep the unusable file as .bad */
static char g_skipped[200];         /* first entry apply_profile() ignored */

static void set_err(char *err, size_t errsz, const char *fmt, ...)
{
    va_list ap;
    if (!err || !errsz) return;
    va_start(ap, fmt);
    vsnprintf(err, errsz, fmt, ap);
    va_end(ap);
}

static void log_line(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    if (!g_env.log) return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_env.log(buf);
}

static int same_text(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) a++, b++;
    return tolower((unsigned char)*a) == tolower((unsigned char)*b);
}

/* ---- keys --------------------------------------------------------------- */

static const struct { uint16_t code; const char *name; } g_keys[] = {
    { 0x01, "Esc" },
    { 0x02, "1" }, { 0x03, "2" }, { 0x04, "3" }, { 0x05, "4" }, { 0x06, "5" },
    { 0x07, "6" }, { 0x08, "7" }, { 0x09, "8" }, { 0x0A, "9" }, { 0x0B, "0" },
    { 0x0C, "Minus" }, { 0x0D, "Equals" }, { 0x0E, "Backspace" }, { 0x0F, "Tab" },
    { 0x10, "Q" }, { 0x11, "W" }, { 0x12, "E" }, { 0x13, "R" }, { 0x14, "T" },
    { 0x15, "Y" }, { 0x16, "U" }, { 0x17, "I" }, { 0x18, "O" }, { 0x19, "P" },
    { 0x1A, "LeftBracket" }, { 0x1B, "RightBracket" }, { 0x1C, "Enter" },
    { 0x1E, "A" }, { 0x1F, "S" }, { 0x20, "D" }, { 0x21, "F" }, { 0x22, "G" },
    { 0x23, "H" }, { 0x24, "J" }, { 0x25, "K" }, { 0x26, "L" },
    { 0x27, "Semicolon" }, { 0x28, "Quote" }, { 0x29, "Backquote" },
    { 0x2B, "Backslash" },
    { 0x2C, "Z" }, { 0x2D, "X" }, { 0x2E, "C" }, { 0x2F, "V" }, { 0x30, "B" },
    { 0x31, "N" }, { 0x32, "M" },
    { 0x33, "Comma" }, { 0x34, "Period" }, { 0x35, "Slash" },
    { 0x39, "Space" }, { 0x56, "ExtraBackslash" },
    { 0x37, "NumMultiply" }, { 0x4A, "NumMinus" }, { 0x4E, "NumPlus" },
    { EXT | 0x35, "NumDivide" }, { 0x53, "NumPeriod" },
    { 0x52, "Num0" }, { 0x4F, "Num1" }, { 0x50, "Num2" }, { 0x51, "Num3" },
    { 0x4B, "Num4" }, { 0x4C, "Num5" }, { 0x4D, "Num6" }, { 0x47, "Num7" },
    { 0x48, "Num8" }, { 0x49, "Num9" },
    { EXT | 0x47, "Home" }, { EXT | 0x48, "Up" }, { EXT | 0x49, "PageUp" },
    { EXT | 0x4B, "Left" }, { EXT | 0x4D, "Right" }, { EXT | 0x4F, "End" },
    { EXT | 0x50, "Down" }, { EXT | 0x51, "PageDown" },
    { EXT | 0x52, "Insert" }, { EXT | 0x53, "Delete" },
    { HOST_KEY_PAUSE, "Pause" }, { EXT | 0x5D, "Menu" },
};

static const char *const g_mouse[] = { "Middle", "Back", "Forward" };
enum { MOUSE_NAMES = sizeof g_mouse / sizeof g_mouse[0] };

uint16_t host_key_f(int n)
{
    if (n >= 1 && n <= 10) return (uint16_t)(0x3B + n - 1);
    if (n == 11 || n == 12) return (uint16_t)(0x57 + n - 11);
    if (n >= 13 && n <= 23) return (uint16_t)(0x64 + n - 13);
    return n == 24 ? 0x76 : 0;
}

static int key_f_number(uint16_t code)
{
    for (int n = 1; code && n <= 24; n++)
        if (host_key_f(n) == code) return n;
    return 0;
}

uint16_t host_key_from_hid(unsigned usage)
{
    if (usage >= 104 && usage <= 115) return host_key_f((int)usage - 104 + 13);
    switch (usage) {
        case 72: return HOST_KEY_PAUSE;
        case 101: return EXT | 0x5D;
        case 227: return EXT | 0x5B;
        case 231: return EXT | 0x5C;
        default: break;
    }
    uint16_t scan = keymap_scan_from_hid(usage);
    int ext = usage == 70 || (usage >= 73 && usage <= 82) || usage == 84 ||
              usage == 228 || usage == 230;
    return (uint16_t)(scan && ext ? scan | EXT : scan);
}

/* Keys that only change the meaning or state of others, and Print Screen,
 * which Windows never reports as a press. */
static int key_is_modifier(uint16_t code)
{
    unsigned low = code & 0xFF;
    return low == 0x2A || low == 0x36 || low == 0x1D || low == 0x38 ||
           code == HOST_KEY_CAPS || low == 0x45 || code == 0x46 ||
           code == (EXT | 0x37) || code == (EXT | 0x5B) || code == (EXT | 0x5C);
}

/* Only keys with a name can be saved. */
static int key_has_name(uint16_t code)
{
    for (size_t i = 0; i < sizeof g_keys / sizeof g_keys[0]; i++)
        if (g_keys[i].code == code) return 1;
    return key_f_number(code) != 0;
}

/* These match with extra modifiers held.  F1 to F8 do not: the game opens its
 * menus with F2 to F8 (menu_key_table), so Shift+F7 is not ours because F7 was
 * assigned.  Neither does F10, which is held down for turbo. */
static int key_is_loose(uint16_t code)
{
    int f = key_f_number(code);
    return code == HOST_KEY_ENTER || f == 9 || f > 10;
}

static int key_types(uint16_t code)
{
    if (code == (EXT | 0x35)) return 1;
    return (code >= 0x02 && code <= 0x0D) || (code >= 0x10 && code <= 0x1B) ||
           (code >= 0x1E && code <= 0x29) || (code >= 0x2B && code <= 0x35) ||
           code == 0x37 || code == 0x39 || (code >= 0x47 && code <= 0x53) ||
           code == 0x56;
}

/* AltGr reports Ctrl and Alt together. */
static int mods_type(unsigned mods)
{
    unsigned m = mods & (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT);
    return m == 0 || m == (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT);
}

HostBinding host_bind_key(uint16_t code, unsigned mods)
{
    HostBinding b = { HOST_BIND_KEY, (uint8_t)(mods & MODS_ALL), code };
    if (!code) b.kind = HOST_BIND_NONE, b.mods = 0;
    return b;
}

HostBinding host_bind_pad(int button)
{
    HostBinding b = { HOST_BIND_PAD, 0, (uint16_t)button };
    if (!host_pad_button_name((HostPadButton)button)) b.kind = HOST_BIND_NONE, b.code = 0;
    return b;
}

HostBinding host_bind_mouse(int button)
{
    HostBinding b = { HOST_BIND_MOUSE, 0, (uint16_t)button };
    if (button < HOST_MOUSE_MIDDLE || button >= HOST_MOUSE_MIDDLE + MOUSE_NAMES)
        b.kind = HOST_BIND_NONE, b.code = 0;
    return b;
}

int host_binding_equal(HostBinding a, HostBinding b)
{
    return a.kind == b.kind &&
           (a.kind == HOST_BIND_NONE || (a.code == b.code && a.mods == b.mods));
}

int host_binding_types(HostBinding b)
{
    return b.kind == HOST_BIND_KEY && key_types(b.code) && mods_type(b.mods);
}

static const char *binding_format(HostBinding b, int local, char *buf,
                                  size_t bufsz)
{
    char key[24];
    if (!bufsz) return "";
    if (b.kind == HOST_BIND_PAD) {
        snprintf(buf, bufsz, PAD_PREFIX "%s",
                 host_pad_button_name((HostPadButton)b.code));
        return buf;
    }
    if (b.kind == HOST_BIND_MOUSE) {
        snprintf(buf, bufsz, MOUSE_PREFIX "%s", g_mouse[b.code - HOST_MOUSE_MIDDLE]);
        return buf;
    }
    if (b.kind != HOST_BIND_KEY) {
        snprintf(buf, bufsz, "%s", local ? host_text("shortcuts.none", "none")
                                         : "none");
        return buf;
    }
    int f = key_f_number(b.code);
    snprintf(key, sizeof key, "0x%03X", b.code);
    if (f) snprintf(key, sizeof key, "F%d", f);
    for (size_t i = 0; i < sizeof g_keys / sizeof g_keys[0]; i++)
        if (g_keys[i].code == b.code)
            snprintf(key, sizeof key, "%s", g_keys[i].name);
    /* Keypad digits keep their names, or they would look like the top row. */
    if (local && g_env.key_char && b.code < 0x37 && key_types(b.code)) {
        uint32_t cp = g_env.key_char(b.code);
        if (cp >= 'a' && cp <= 'z') cp -= 'a' - 'A';
        int n = cp > 0x20 && cp != 0x7F ? hw_utf8_encode(cp, key, sizeof key) : 0;
        if (n > 0) key[n] = '\0';
    }
    snprintf(buf, bufsz, "%s%s%s%s", b.mods & HOST_UI_MOD_CTRL ? "Ctrl+" : "",
             b.mods & HOST_UI_MOD_ALT ? "Alt+" : "",
             b.mods & HOST_UI_MOD_SHIFT ? "Shift+" : "", key);
    return buf;
}

const char *host_binding_text(HostBinding b, char *buf, size_t bufsz)
{
    return binding_format(b, 0, buf, bufsz);
}

const char *host_binding_label(HostBinding b, char *buf, size_t bufsz)
{
    return binding_format(b, 1, buf, bufsz);
}

int host_binding_parse(const char *text, HostBinding *out)
{
    char buf[KEYS_MAX];
    unsigned mods = 0;
    size_t n = strlen(text);
    if (n >= sizeof buf) return -1;
    memcpy(buf, text, n + 1);
    char *s = keymap_trim(buf);
    memset(out, 0, sizeof *out);
    if (same_text(s, "none")) return 0;
    char *colon = strchr(s, ':');
    if (colon) {
        *colon = '\0';
        if (same_text(keymap_trim(s), "Mouse")) {
            for (int i = 0; i < MOUSE_NAMES; i++)
                if (same_text(keymap_trim(colon + 1), g_mouse[i]))
                    *out = host_bind_mouse(HOST_MOUSE_MIDDLE + i);
            return out->kind == HOST_BIND_MOUSE ? 0 : -1;
        }
        if (!same_text(keymap_trim(s), "Pad")) return -1;
        *out = host_bind_pad(host_pad_button_find(keymap_trim(colon + 1)));
        return out->kind == HOST_BIND_PAD ? 0 : -1;
    }
    for (char *plus; (plus = strchr(s, '+')) != NULL; s = plus + 1) {
        *plus = '\0';
        char *m = keymap_trim(s);
        unsigned bit = same_text(m, "Ctrl") ? HOST_UI_MOD_CTRL :
                       same_text(m, "Alt") ? HOST_UI_MOD_ALT :
                       same_text(m, "Shift") ? HOST_UI_MOD_SHIFT : 0;
        if (!bit || (mods & bit)) return -1;
        mods |= bit;
    }
    s = keymap_trim(s);
    uint16_t code = 0;
    for (size_t i = 0; i < sizeof g_keys / sizeof g_keys[0]; i++)
        if (same_text(s, g_keys[i].name)) code = g_keys[i].code;
    for (int f = 1; f <= 24 && !code; f++) {
        char name[8];
        snprintf(name, sizeof name, "F%d", f);
        if (same_text(s, name)) code = host_key_f(f);
    }
    if (!code) return -1;
    *out = host_bind_key(code, mods);
    return 0;
}

/* The slots of a kind of device are first..end - 1. */
typedef struct Slots { int first, end; } Slots;

static Slots kind_slots(int kind)
{
    Slots keys = { 0, HOST_ACTION_KEY_SLOTS };
    Slots pad = { HOST_ACTION_PAD_SLOT, HOST_ACTION_SLOTS };
    return kind == HOST_BIND_PAD ? pad : keys;
}

/* Put b in the first free slot of its kind.  0 if there is none. */
static int slot_add(HostBinding bind[HOST_ACTION_SLOTS], HostBinding b)
{
    Slots k = kind_slots(b.kind);
    for (int s = k.first; s < k.end; s++)
        if (bind[s].kind == HOST_BIND_NONE) {
            bind[s] = b;
            return 1;
        }
    return 0;
}

/* The kinds of device a text says something about, also "none". */
enum { SAYS_KEYS = 1, SAYS_PAD = 2 };

/* "F11, Alt+Enter, Pad:Y" to slots.  Parts that mean nothing to this build go to
 * rest (KEYS_MAX, may be NULL) so that a save can keep them.  *says gets SAYS_*
 * (may be NULL).  Returns how many parts the user should hear about, with the
 * first in bad.  "Wheel:Up" is not one: a prefix with a colon that is unknown
 * here is another kind of device, from a newer build. */
static int bindings_parse(const char *text, HostBinding out[HOST_ACTION_SLOTS],
                          int *says, char *rest, char *bad, size_t badsz)
{
    int skipped = 0;
    if (says) *says = 0;
    size_t used = 0;
    memset(out, 0, sizeof out[0] * HOST_ACTION_SLOTS);
    if (rest) rest[0] = '\0';
    for (const char *s = text, *end; s; s = *end ? end + 1 : NULL) {
        char part[KEYS_MAX];
        HostBinding b;
        end = s + strcspn(s, ",");
        size_t len = (size_t)(end - s);
        if (len >= sizeof part) len = sizeof part - 1;
        memcpy(part, s, len);
        part[len] = '\0';
        char *name = keymap_trim(part);
        if (!*name) continue;
        if (same_text(name, PAD_PREFIX "none")) {
            if (says) *says |= SAYS_PAD;
            continue;
        }
        if (host_binding_parse(name, &b) == 0) {
            if (says) *says |= b.kind == HOST_BIND_PAD ? SAYS_PAD : SAYS_KEYS;
            if (b.kind == HOST_BIND_NONE || slot_add(out, b)) continue;
        } else {
            if (rest) {
                snprintf(rest + used, KEYS_MAX - used, "%s%s", used ? ", " : "",
                         name);
                used = strlen(rest);
            }
            if (strchr(name, ':')) continue;
        }
        if (!skipped++) set_err(bad, badsz, "%s", name);
    }
    return skipped;
}

static void bindings_text(const HostBinding b[HOST_ACTION_SLOTS], int local,
                          char *buf, size_t bufsz)
{
    size_t n = 0;
    if (!bufsz) return;
    buf[0] = '\0';
    for (int i = 0; i < HOST_ACTION_SLOTS; i++) {
        char one[48];
        if (b[i].kind == HOST_BIND_NONE) continue;
        binding_format(b[i], local, one, sizeof one);
        snprintf(buf + n, bufsz - n, "%s%s", n ? ", " : "", one);
        n = strlen(buf);
    }
    if (!n) {
        HostBinding none = { HOST_BIND_NONE, 0, 0 };
        binding_format(none, local, buf, bufsz);
    }
}

/* ---- registry ----------------------------------------------------------- */

static Profile *active_profile(void) { return &g_prof.p[g_prof.active]; }

static Entry *profile_entry(Profile *p, const char *id)
{
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->e[i].id, id)) return &p->e[i];
    return NULL;
}

static void profile_forget(Profile *p, const char *id)
{
    Entry *e = profile_entry(p, id);
    if (!e) return;
    p->n--;
    memmove(e, e + 1, (size_t)(&p->e[p->n] - e) * sizeof *e);
}

/* The --keymap entry that changes b, if any.  An entry covers both keys of a scan
 * code, such as the arrow and the keypad's 8, except that Pause only shares its
 * code with Scroll Lock here and has no name in a keymap. */
static const struct KeyRemapEntry *keymap_entry(HostBinding b)
{
    if (b.kind != HOST_BIND_KEY || b.code == HOST_KEY_PAUSE) return NULL;
    return keymap_find(g_env.keymap, (uint8_t)(b.code & 0x7F));
}

static void default_bindings(int i, HostBinding out[HOST_ACTION_SLOTS])
{
    HostBinding all[HOST_ACTION_SLOTS];
    bindings_parse(g_act[i].def->def, all, NULL, NULL, NULL, 0);
    memset(out, 0, sizeof all);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++)
        if (all[s].kind != HOST_BIND_NONE &&
            (g_act[i].def->overrides_keymap || !keymap_entry(all[s])))
            slot_add(out, all[s]);
}

static int guest_takes(HostBinding b);

static int binding_owner(HostBinding b)
{
    for (int i = 0; i < g_act_n; i++)
        for (int s = 0; s < HOST_ACTION_SLOTS; s++)
            if (b.kind != HOST_BIND_NONE &&
                host_binding_equal(g_act[i].bind[s], b)) return i;
    return -1;
}

static int binding_is_recovery(HostBinding b)
{
    const unsigned need = HOST_UI_MOD_CTRL | HOST_UI_MOD_SHIFT;
    return b.kind == HOST_BIND_KEY && b.code == HOST_KEY_F9 &&
           (b.mods & need) == need;
}

static const char *unnamed_refusal(void)
{
    return host_text("shortcuts.refuse.unknown",
                     "Lovelock cannot use this key as a shortcut.");
}

/* NULL if b can be used at all, else why not. */
static const char *binding_refusal(HostBinding b)
{
    if (b.kind == HOST_BIND_NONE) return NULL;
    if (b.kind == HOST_BIND_PAD)
        return b.code >= HOST_PAD_UP && b.code <= HOST_PAD_RIGHT ?
            host_text("shortcuts.refuse.dpad",
                      "The directional pad always moves the pointer.") : NULL;
    if (b.kind == HOST_BIND_MOUSE) return NULL;
    if (binding_is_recovery(b))
        return host_text("shortcuts.refuse.recovery",
                         "Ctrl+Shift+F9 always opens the Lovelock menu.");
    if (b.code == HOST_KEY_ESC)
        return host_text("shortcuts.refuse.esc", "Esc is reserved for Cancel.");
    if (key_is_modifier(b.code))
        return host_text("shortcuts.refuse.modifier",
                         "This key cannot be used on its own.");
    if (!key_has_name(b.code)) return unnamed_refusal();
    if ((b.mods & HOST_UI_MOD_ALT) && (b.code == 0x0F || b.code == host_key_f(4)))
        return host_text("shortcuts.refuse.system",
                         "The operating system uses this shortcut.");
    return NULL;
}

/* Give action i the bindings in want that are free, besides those it has.  Returns the first one it
 * could not have, or a HOST_BIND_NONE binding. */
static HostBinding take_bindings(int i, const HostBinding want[HOST_ACTION_SLOTS])
{
    HostBinding lost = { HOST_BIND_NONE, 0, 0 };
    for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
        if (want[s].kind == HOST_BIND_NONE) continue;
        if (binding_owner(want[s]) < 0 && !binding_refusal(want[s]))
            slot_add(g_act[i].bind, want[s]);
        else if (lost.kind == HOST_BIND_NONE)
            lost = want[s];
    }
    return lost;
}

/* Work out every binding from the active profile.  Saved choices go first, so a
 * default added by an update never takes a key the user has assigned. */
static void apply_profile(void)
{
    HostBinding want[HOST_ACTION_SLOTS];
    char bad[48];
    int says[HOST_ACTIONS_MAX];
    g_skipped[0] = '\0';
    for (int i = 0; i < g_act_n; i++)
        memset(g_act[i].bind, 0, sizeof g_act[i].bind);
    for (int i = 0; i < g_act_n; i++) {
        const Entry *e = profile_entry(active_profile(), g_act[i].def->id);
        says[i] = 0;
        if (!e) continue;
        int skipped = bindings_parse(e->keys, want, &says[i], NULL, bad, sizeof bad);
        if (skipped && want[0].kind == HOST_BIND_NONE)
            says[i] &= ~SAYS_KEYS;      /* nothing usable */
        HostBinding lost = take_bindings(i, want);
        if (!skipped && lost.kind == HOST_BIND_NONE) continue;
        if (!skipped) host_binding_text(lost, bad, sizeof bad);
        if (!g_skipped[0])
            snprintf(g_skipped, sizeof g_skipped,
                     host_text("shortcuts.skipped", "%s: cannot use '%s'"),
                     e->id, bad);
    }
    /* An entry can be about the keys only, as those of older builds are. */
    for (int i = 0; i < g_act_n; i++) {
        default_bindings(i, want);
        for (int s = 0; s < HOST_ACTION_SLOTS; s++)
            if (says[i] & (s == HOST_ACTION_PAD_SLOT ? SAYS_PAD : SAYS_KEYS))
                want[s].kind = HOST_BIND_NONE;
        take_bindings(i, want);
    }
}

void host_actions_init(const HostActionsEnv *env)
{
    memset(&g_env, 0, sizeof g_env);
    if (env) g_env = *env;
    memset(g_act, 0, sizeof g_act);
    g_act_n = g_held_n = 0;
    memset(&g_cap, 0, sizeof g_cap);
    memset(&g_prof, 0, sizeof g_prof);
    g_prof.n = 1;
    snprintf(g_prof.p[0].name, sizeof g_prof.p[0].name, HOST_PROFILE_DEFAULT);
    g_path[0] = g_skipped[0] = '\0';
    g_file_bad = 0;
}

int host_action_register(const HostActionDef *def, char *err, size_t errsz)
{
    HostBinding want[HOST_ACTION_SLOTS], other[HOST_ACTION_SLOTS];
    const char *id = def && def->id ? def->id : "";
    size_t n = strlen(id);
    if (!n || n >= ID_MAX ||
        strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_") != n ||
        !def->label || !def->press || host_action_find(id) >= 0) {
        set_err(err, errsz, "bad or duplicate action '%s'", id);
        return -1;
    }
    if (g_act_n == HOST_ACTIONS_MAX) {
        set_err(err, errsz, "too many actions for '%s'", id);
        return -1;
    }
    char bad[48], rest[KEYS_MAX] = "";
    if (!def->def || bindings_parse(def->def, want, NULL, rest, NULL, 0) || rest[0]) {
        set_err(err, errsz, "action '%s': bad default", id);
        return -1;
    }
    for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
        if (want[s].kind == HOST_BIND_NONE) continue;
        host_binding_text(want[s], bad, sizeof bad);
        if (binding_refusal(want[s])) {
            set_err(err, errsz, "action '%s': %s is reserved", id, bad);
            return -1;
        }
        for (int i = 0; i < g_act_n; i++) {
            default_bindings(i, other);
            for (int o = 0; o < HOST_ACTION_SLOTS; o++)
                if (host_binding_equal(other[o], want[s])) {
                    set_err(err, errsz, "action '%s': %s belongs to '%s'", id,
                            bad, g_act[i].def->id);
                    return -1;
                }
        }
    }
    g_act[g_act_n].def = def;
    g_act_n++;
    default_bindings(g_act_n - 1, other);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
        char name[48];
        if (want[s].kind != HOST_BIND_NONE &&
            !host_binding_equal(want[s], other[0]) &&
            !host_binding_equal(want[s], other[1]) && want[s].kind == HOST_BIND_KEY)
            log_line("[HOST] shortcut default %s of '%s' is left to the keymap",
                     host_binding_text(want[s], name, sizeof name), id);
        else if (guest_takes(want[s]))
            log_line("[HOST] shortcut default %s of '%s' is a key of the game",
                     host_binding_text(want[s], name, sizeof name), id);
    }
    apply_profile();
    return g_act_n - 1;
}

int host_action_count(void) { return g_act_n; }

const HostActionDef *host_action(int index)
{
    return index >= 0 && index < g_act_n ? g_act[index].def : NULL;
}

int host_action_find(const char *id)
{
    for (int i = 0; id && i < g_act_n; i++)
        if (!strcmp(g_act[i].def->id, id)) return i;
    return -1;
}

const char *host_action_label(int index)
{
    char key[ID_MAX + 16];
    const HostActionDef *d = host_action(index);
    if (!d) return "";
    snprintf(key, sizeof key, "action.%s", d->id);
    return host_text(key, d->label);
}

HostBinding host_action_binding(int index, int slot)
{
    HostBinding none = { HOST_BIND_NONE, 0, 0 };
    return host_action(index) && slot >= 0 && slot < HOST_ACTION_SLOTS ?
        g_act[index].bind[slot] : none;
}

const char *host_action_text(int index, char *buf, size_t bufsz)
{
    HostBinding none[HOST_ACTION_SLOTS];
    memset(none, 0, sizeof none);
    bindings_text(host_action(index) ? g_act[index].bind : none, 1, buf, bufsz);
    return buf;
}

int host_action_is_default(int index)
{
    HostBinding def[HOST_ACTION_SLOTS];
    if (!host_action(index)) return 0;
    default_bindings(index, def);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++)
        if (!host_binding_equal(def[s], g_act[index].bind[s])) return 0;
    return 1;
}

/* ---- conflicts ---------------------------------------------------------- */

/* The guest's INT 09h handler (int09_scancode_handler) looks a scan code up in
 * hotkey_lookup_table and jumps to a per-entry arm.  The arms test the shift
 * flags at 0040:0417 as described here; the table itself has no modifiers. */
static int guest_hotkey(uint8_t scan, unsigned mods)
{
    size_t n = g_env.guest_hotkeys ? g_env.guest_hotkey_n : 0;
    if (n > HOST_GUEST_HOTKEYS) n = HOST_GUEST_HOTKEYS;
    for (size_t i = 0; i < n; i++) {
        if (!scan || g_env.guest_hotkeys[i] != scan) continue;
        if (i < 4)                          /* arrows */
            return !(mods & (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT));
        if (i < 13) return 1;               /* pointer keys, Space, F1 */
        if (i == 14 || i == 15)             /* keypad + and - */
            return !(mods & (HOST_UI_MOD_SHIFT | HOST_UI_MOD_ALT));
        return mods == HOST_UI_MOD_CTRL;    /* P, A, Z */
    }
    return 0;
}

/* The character a key types without modifiers, 0 if none. */
static uint32_t key_plain_char(uint16_t code)
{
    uint32_t c = g_env.key_char ? g_env.key_char(code) : 0;
    if (code == HOST_KEY_ENTER) return 0x0D;
    if (code == 0x0E) return 0x08;
    for (size_t i = 0; !c && i < sizeof g_keys / sizeof g_keys[0]; i++)
        if (g_keys[i].code == code && !g_keys[i].name[1])
            c = (unsigned char)g_keys[i].name[0];
    return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c;
}

/* What key_get_ext would return for b, in the terms of menu_key_table: a
 * character, or 0x800 | scan code for a key without one.  0 = neither. */
static unsigned guest_key_code(HostBinding b)
{
    uint8_t scan = (uint8_t)(b.code & 0x7F);
    const struct KeyRemapEntry *r = keymap_entry(b);
    int ctrl = (b.mods & HOST_UI_MOD_CTRL) != 0;
    int alt = (b.mods & HOST_UI_MOD_ALT) != 0;
    if (r) return r->guest_ax & 0xFF ? r->guest_ax & 0xFFu
                                     : 0x800u | r->guest_ax >> 8;
    /* The BIOS gives F-keys other scan codes with a modifier. */
    if (key_f_number(b.code)) return b.mods ? 0 : 0x800u | scan;
    if (!key_types(b.code) && b.code != HOST_KEY_ENTER && b.code != 0x0E)
        return 0;
    uint32_t c = key_plain_char(b.code);
    if (alt && !ctrl) return 0x800u | scan;
    if (ctrl && !alt) return c >= 'A' && c <= 'Z' ? c - 'A' + 1 : 0;
    return c < 0x100 ? c : 0;
}

/* The event loop looks each key up in menu_key_table: words key, target. */
static int guest_menu_key(HostBinding b)
{
    unsigned code = guest_key_code(b);
    const uint8_t *t = g_env.guest_menu_keys;
    for (size_t i = 0; code && t && i < g_env.guest_menu_key_n; i++, t += 4) {
        unsigned key = t[0] | (unsigned)t[1] << 8;
        if (!key) break;
        if (key == code) return 1;
    }
    return 0;
}

static int guest_takes(HostBinding b)
{
    uint8_t scan = (uint8_t)(b.code & 0x7F);
    if (b.kind != HOST_BIND_KEY) return 0;
    const struct KeyRemapEntry *r = keymap_entry(b);
    if (r) scan = (uint8_t)(r->guest_ax >> 8);
    return guest_hotkey(scan, b.mods) || guest_menu_key(b);
}

/* What the game loses if a host action has b. */
static HostConflict guest_conflict(HostBinding b, char *msg, size_t msgsz)
{
    char name[48];
    host_binding_label(b, name, sizeof name);
    if (b.kind != HOST_BIND_KEY) return HOST_CONFLICT_NONE;
    if (guest_takes(b)) {
        set_err(msg, msgsz, host_text("shortcuts.conflict.hotkey",
                "%s is one of the game's own hotkeys and would stop working "
                "there."), name);
        return HOST_CONFLICT_GUEST_HOTKEY;
    }
    if (host_binding_types(b) ||
        (!key_f_number(b.code) &&
         !(b.mods & (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT)))) {
        set_err(msg, msgsz, host_text("shortcuts.conflict.typing",
                "The game reads %s for typing or menus and would no longer see "
                "it."), name);
        return HOST_CONFLICT_GUEST_KEY;
    }
    return HOST_CONFLICT_NONE;
}

HostConflict host_action_check(int action, HostBinding b, int *other,
                               char *msg, size_t msgsz)
{
    char name[48];
    const char *why = binding_refusal(b);
    int owner = binding_owner(b);
    if (other) *other = -1;
    set_err(msg, msgsz, "%s", "");
    host_binding_label(b, name, sizeof name);
    if (why) {
        set_err(msg, msgsz, "%s", why);
        return HOST_CONFLICT_REFUSED;
    }
    if (owner >= 0 && owner != action) {
        if (other) *other = owner;
        set_err(msg, msgsz, host_text("shortcuts.conflict.action",
                "%s is already used for: %s."), name, host_action_label(owner));
        return HOST_CONFLICT_ACTION;
    }
    return guest_conflict(b, msg, msgsz);
}

/* ---- dispatch ----------------------------------------------------------- */

int host_actions_match(HostBinding b)
{
    int best = -1, best_score = -1;
    if (b.kind == HOST_BIND_NONE) return -1;
    if (binding_is_recovery(b)) return host_action_find(HOST_ACTION_OVERLAY);
    for (int i = 0; i < g_act_n; i++) {
        for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
            HostBinding a = g_act[i].bind[s];
            if (a.kind != b.kind || a.code != b.code) continue;
            if (a.mods == b.mods) return i;
            if (a.kind != HOST_BIND_KEY || !key_is_loose(a.code) ||
                (a.mods & ~b.mods)) continue;
            /* Most modifiers wins, then Ctrl over Alt over Shift. */
            int ctrl = (a.mods & HOST_UI_MOD_CTRL) != 0;
            int alt = (a.mods & HOST_UI_MOD_ALT) != 0;
            int shift = (a.mods & HOST_UI_MOD_SHIFT) != 0;
            int score = (ctrl + alt + shift) * 8 + ctrl * 4 + alt * 2 + shift;
            if (score > best_score) best_score = score, best = i;
        }
    }
    return best;
}

static int action_held(int action)
{
    for (int i = 0; i < g_held_n; i++)
        if (g_held[i].action == action) return 1;
    return 0;
}

/* Drop held entry h; the last key of an action releases it. */
static void release_held(int h)
{
    int action = g_held[h].action;
    const HostActionDef *d = g_act[action].def;
    g_held[h] = g_held[--g_held_n];
    if (d->release && !action_held(action)) d->release(d->user);
}

static int held_index(HostBinding b)
{
    for (int i = 0; i < g_held_n; i++)
        if (g_held[i].kind == b.kind && g_held[i].code == b.code) return i;
    return -1;
}

static void capture_key(HostBinding b, int down, int repeat);

int host_actions_key(HostBinding b, int down, int repeat)
{
    if (g_cap.state != HOST_CAPTURE_OFF) {
        capture_key(b, down, repeat);
        return 1;
    }
    if (b.kind == HOST_BIND_NONE) return 0;
    int h = held_index(b);
    if (!down) {
        /* By key only: the modifiers may have been let go first. */
        if (h >= 0) release_held(h);
        return h >= 0;
    }
    if (repeat && h >= 0) return 1;
    int i = host_actions_match(b);
    if (i < 0) return 0;
    if (repeat) return 1;
    if (h >= 0) release_held(h);        /* its release never arrived */
    const HostActionDef *d = g_act[i].def;
    int already = action_held(i);       /* by its other shortcut */
    int tracked = g_held_n < HELD_MAX;
    /* Note it first: press may open an overlay, which releases it again. */
    if (tracked) {
        g_held[g_held_n].kind = b.kind;
        g_held[g_held_n].code = b.code;
        g_held[g_held_n++].action = i;
    }
    if (already) return 1;
    log_line("[HOST] action id=%s", d->id);
    d->press(d->user);
    if (!tracked && d->release) d->release(d->user);
    return 1;
}

void host_actions_release_all(void)
{
    while (g_held_n) release_held(g_held_n - 1);
    host_capture_cancel();
}

/* ---- changing bindings -------------------------------------------------- */

static int profiles_save(char *err, size_t errsz);

/* Mutators edit g_prof between begin and commit; a failed save undoes them. */
static void change_begin(void)
{
    while (g_held_n) release_held(g_held_n - 1);
    g_undo = g_prof;
}

static int change_commit(char *err, size_t errsz)
{
    if (g_path[0] && profiles_save(err, errsz) != 0) {
        g_prof = g_undo;
        apply_profile();
        return -1;
    }
    apply_profile();
    return 0;
}

/* Record an action's bindings; the defaults need no entry.  Parts of the old
 * entry that this build does not know stay. */
static int store_bindings(int i, const HostBinding want[HOST_ACTION_SLOTS])
{
    HostBinding tidy[HOST_ACTION_SLOTS], def[HOST_ACTION_SLOTS], one[HOST_ACTION_SLOTS];
    char rest[KEYS_MAX] = "", keys[KEYS_MAX] = "", text[2 * KEYS_MAX];
    Profile *p = active_profile();
    const char *id = g_act[i].def->id;
    int keys_def = 1, pad_def, n;
    memset(tidy, 0, sizeof tidy);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++)
        if (want[s].kind != HOST_BIND_NONE) slot_add(tidy, want[s]);
    default_bindings(i, def);
    for (int s = 0; s < HOST_ACTION_KEY_SLOTS; s++)
        if (!host_binding_equal(tidy[s], def[s])) keys_def = 0;
    pad_def = host_binding_equal(tidy[HOST_ACTION_PAD_SLOT],
                                 def[HOST_ACTION_PAD_SLOT]);
    Entry *e = profile_entry(p, id);
    if (e) {
        HostBinding old[HOST_ACTION_SLOTS];
        bindings_parse(e->keys, old, NULL, rest, NULL, 0);
    }
    if (keys_def && pad_def && !rest[0]) {
        profile_forget(p, id);
        return 0;
    }
    /* The keys always, because an older build takes no keys for "none".  The
     * button only if it is not the default. */
    memcpy(one, tidy, sizeof one);
    one[HOST_ACTION_PAD_SLOT].kind = HOST_BIND_NONE;
    bindings_text(one, 0, keys, sizeof keys);
    n = (int)strlen(keys);
    if (!pad_def) {
        char pad[48];
        host_binding_text(tidy[HOST_ACTION_PAD_SLOT], pad, sizeof pad);
        snprintf(keys + n, sizeof keys - n, ", %s%s",
                 tidy[HOST_ACTION_PAD_SLOT].kind == HOST_BIND_NONE ? PAD_PREFIX : "",
                 pad);
    }
    snprintf(text, sizeof text, "%s%s%s", keys, keys[0] && rest[0] ? ", " : "",
             rest);
    if (strlen(text) >= sizeof e->keys) return -1;
    if (!e) {
        if (p->n == ENTRY_MAX) return -1;
        e = &p->e[p->n++];
        snprintf(e->id, sizeof e->id, "%s", id);
    }
    memcpy(e->keys, text, strlen(text) + 1);
    return 0;
}

int host_action_assign(int action, int slot, HostBinding b,
                       char *err, size_t errsz)
{
    HostBinding want[HOST_ACTION_SLOTS];
    const char *why = binding_refusal(b);
    Slots k = kind_slots(b.kind);
    int fits = b.kind == HOST_BIND_NONE || (slot >= k.first && slot < k.end);
    if (!host_action(action) || slot < 0 || slot >= HOST_ACTION_SLOTS || !fits ||
        why) {
        set_err(err, errsz, "%s", why ? why : "no such action or slot");
        return -1;
    }
    int owner = binding_owner(b), rc = 0;
    change_begin();
    if (owner >= 0 && owner != action) {
        memcpy(want, g_act[owner].bind, sizeof want);
        for (int s = 0; s < HOST_ACTION_SLOTS; s++)
            if (host_binding_equal(want[s], b)) want[s].kind = HOST_BIND_NONE;
        rc = store_bindings(owner, want);
    }
    memcpy(want, g_act[action].bind, sizeof want);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++)
        if (host_binding_equal(want[s], b)) want[s].kind = HOST_BIND_NONE;
    want[slot] = b;
    if (rc == 0) rc = store_bindings(action, want);
    if (rc != 0) {
        g_prof = g_undo;
        set_err(err, errsz, "%s", host_text("shortcuts.error.full",
                "This profile has no room for another shortcut."));
        return -1;
    }
    return change_commit(err, errsz);
}

int host_action_reset(int action, char *err, size_t errsz)
{
    HostBinding def[HOST_ACTION_SLOTS];
    char name[48];
    if (!host_action(action)) {
        set_err(err, errsz, "no such action");
        return -1;
    }
    change_begin();
    profile_forget(active_profile(), g_act[action].def->id);
    if (change_commit(err, errsz) != 0) return -1;
    if (host_action_is_default(action)) return 0;
    default_bindings(action, def);
    for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
        int owner = binding_owner(def[s]);
        if (owner < 0 || owner == action) continue;
        host_binding_label(def[s], name, sizeof name);
        set_err(err, errsz, host_text("shortcuts.reset.kept",
                "%s stays with: %s."), name, host_action_label(owner));
    }
    return 1;
}

int host_actions_reset_all(char *err, size_t errsz)
{
    change_begin();
    for (int i = 0; i < g_act_n; i++)
        profile_forget(active_profile(), g_act[i].def->id);
    return change_commit(err, errsz);
}

/* ---- capture ------------------------------------------------------------ */

const HostCapture *host_capture(void) { return &g_cap; }

int host_capture_start(int action, int slot)
{
    if (!host_action(action) || slot < 0 || slot >= HOST_ACTION_SLOTS) return -1;
    memset(&g_cap, 0, sizeof g_cap);
    g_cap.state = HOST_CAPTURE_LISTEN;
    g_cap.action = action;
    g_cap.slot = slot;
    return 0;
}

static void capture_end(int saved, int error)
{
    g_cap.state = HOST_CAPTURE_OFF;
    g_cap.saved = saved;
    g_cap.error = error;
    log_line("[UI] shortcut id=%s %s", g_act[g_cap.action].def->id,
             saved ? "saved" : error ? "failed" : "cancelled");
}

static void capture_commit(void)
{
    char err[sizeof g_cap.message], name[48];
    err[0] = '\0';
    if (host_action_assign(g_cap.action, g_cap.slot, g_cap.pending,
                           err, sizeof err) != 0) {
        snprintf(g_cap.message, sizeof g_cap.message, "%s", err);
        capture_end(0, 1);
        return;
    }
    host_binding_label(g_cap.pending, name, sizeof name);
    snprintf(g_cap.message, sizeof g_cap.message, "%s: %s",
             host_action_label(g_cap.action), name);
    capture_end(1, 0);
}

void host_capture_accept(void)
{
    if (g_cap.state == HOST_CAPTURE_ASK) capture_commit();
}

void host_capture_cancel(void)
{
    if (g_cap.state == HOST_CAPTURE_OFF) return;
    snprintf(g_cap.message, sizeof g_cap.message, "%s",
             host_text("shortcuts.cancelled", "Shortcut not changed"));
    capture_end(0, 0);
}

static void capture_key(HostBinding b, int down, int repeat)
{
    g_cap.mods = b.mods;
    /* The key that started the capture may still be down and repeating. */
    if (!down || repeat) return;
    int pad_slot = g_cap.slot == HOST_ACTION_PAD_SLOT;
    if (g_cap.state == HOST_CAPTURE_ASK ? b.kind == HOST_BIND_PAD :
        !pad_slot && b.kind == HOST_BIND_PAD) {
        if (b.code == HOST_PAD_B) host_capture_cancel();
        else if (g_cap.state == HOST_CAPTURE_ASK && b.code == HOST_PAD_A) capture_commit();
        return;
    }
    if (pad_slot && b.kind != HOST_BIND_PAD &&
        !(b.kind == HOST_BIND_KEY && b.code == HOST_KEY_ESC) &&
        g_cap.state == HOST_CAPTURE_LISTEN) {
        snprintf(g_cap.message, sizeof g_cap.message, "%s",
                 host_text("shortcuts.refuse.not_pad",
                           "Press a button on the gamepad, or Esc to cancel."));
        g_cap.error = 1;
        return;
    }
    /* It cannot be bound, so it is the way out for a player without a keyboard. */
    if (pad_slot && b.code >= HOST_PAD_UP && b.code <= HOST_PAD_RIGHT &&
        b.kind == HOST_BIND_PAD) {
        host_capture_cancel();
        return;
    }
    if (b.kind == HOST_BIND_NONE) {     /* SDL has no scan code for it */
        if (g_cap.state != HOST_CAPTURE_LISTEN) return;
        snprintf(g_cap.message, sizeof g_cap.message, "%s", unnamed_refusal());
        g_cap.error = 1;
        return;
    }
    if (b.kind == HOST_BIND_KEY && b.code == HOST_KEY_ESC) {
        host_capture_cancel();
        return;
    }
    if (g_cap.state == HOST_CAPTURE_ASK) {
        if (b.kind == HOST_BIND_KEY && b.code == HOST_KEY_ENTER) capture_commit();
        return;
    }
    g_cap.message[0] = '\0';
    g_cap.error = 0;
    if (b.kind == HOST_BIND_KEY && key_is_modifier(b.code) && b.mods)
        return;                                     /* start of a chord */
    HostConflict c = host_action_check(g_cap.action, b, NULL, g_cap.message,
                                       sizeof g_cap.message);
    if (c == HOST_CONFLICT_REFUSED) {
        g_cap.error = 1;                            /* keep listening */
        return;
    }
    g_cap.pending = b;
    g_cap.conflict = c;
    if (c == HOST_CONFLICT_NONE) capture_commit();
    else g_cap.state = HOST_CAPTURE_ASK;
}

/* ---- profiles and the shortcuts file ------------------------------------ */

int host_profile_count(void) { return g_prof.n; }
int host_profile_active(void) { return g_prof.active; }

const char *host_profile_name(int index)
{
    return index >= 0 && index < g_prof.n ? g_prof.p[index].name : NULL;
}

static int profile_find(const Profiles *ps, const char *name)
{
    for (int i = 0; i < ps->n; i++)
        if (same_text(ps->p[i].name, name)) return i;
    return -1;
}

static int profile_name_ok(const char *name)
{
    size_t n = strlen(name);
    if (!n || n > HOST_PROFILE_NAME_MAX || name[0] == ' ' || name[n - 1] == ' ')
        return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 0x80 || (!isalnum(c) && c != ' ' && c != '-' && c != '_'))
            return 0;
    }
    return 1;
}

int host_profile_select(int index, char *err, size_t errsz)
{
    if (!host_profile_name(index)) {
        set_err(err, errsz, "no such profile");
        return -1;
    }
    change_begin();
    g_prof.active = index;
    return change_commit(err, errsz);
}

int host_profile_create(const char *name, char *err, size_t errsz)
{
    if (!name || !profile_name_ok(name)) {
        set_err(err, errsz, host_text("shortcuts.error.name",
                "Use 1 to %d letters, digits, spaces, - or _."),
                HOST_PROFILE_NAME_MAX);
        return -1;
    }
    if (profile_find(&g_prof, name) >= 0) {
        set_err(err, errsz, host_text("shortcuts.error.exists",
                "A profile named '%s' already exists."), name);
        return -1;
    }
    if (g_prof.n == HOST_PROFILES_MAX) {
        set_err(err, errsz, host_text("shortcuts.error.profiles",
                "There can be at most %d profiles."), HOST_PROFILES_MAX);
        return -1;
    }
    change_begin();
    Profile *p = &g_prof.p[g_prof.n];
    *p = *active_profile();
    snprintf(p->name, sizeof p->name, "%s", name);
    g_prof.active = g_prof.n++;
    return change_commit(err, errsz);
}

int host_profile_check(const char *name, const HostShortcut *list, int n, int *at,
                       char *err, size_t errsz)
{
    HostBinding all[HOST_ACTIONS_MAX][HOST_ACTION_SLOTS];
    char rest[KEYS_MAX], what[48];
    *at = -1;
    if (!profile_name_ok(name) || same_text(name, HOST_PROFILE_DEFAULT)) {
        set_err(err, errsz, host_text("shortcuts.error.name",
                "Use 1 to %d letters, digits, spaces, - or _."),
                HOST_PROFILE_NAME_MAX);
        return -1;
    }
    if (n < 1 || n > HOST_ACTIONS_MAX) {
        set_err(err, errsz, "%s", host_text("shortcuts.error.count",
                "There are no shortcuts, or too many."));
        return -1;
    }
    for (int i = 0; i < n; i++) {
        *at = i;
        if (host_action_find(list[i].id) < 0) {
            set_err(err, errsz, host_text("shortcuts.error.unknown_action",
                    "This Lovelock has no function '%s'."), list[i].id);
            return -1;
        }
        for (int k = 0; k < i; k++)
            if (!strcmp(list[k].id, list[i].id)) {
                set_err(err, errsz, host_text("shortcuts.error.twice",
                        "'%s' is there twice."), list[i].id);
                return -1;
            }
        what[0] = '\0';
        if (strlen(list[i].keys) >= KEYS_MAX ||
            bindings_parse(list[i].keys, all[i], NULL, rest, what, sizeof what) || rest[0]) {
            set_err(err, errsz, host_text("shortcuts.error.keys",
                    "Cannot use '%s' as a shortcut."), what[0] ? what : list[i].id);
            return -1;
        }
        for (int s = 0; s < HOST_ACTION_SLOTS; s++) {
            const char *why = binding_refusal(all[i][s]);
            if (all[i][s].kind == HOST_BIND_NONE) continue;
            if (why) {
                set_err(err, errsz, "%s", why);
                return -1;
            }
            /* A default, such as Pause, takes nothing away that is not taken already. */
            HostBinding def[HOST_ACTION_SLOTS];
            int own = 0;
            default_bindings(host_action_find(list[i].id), def);
            for (int k = 0; k < HOST_ACTION_SLOTS; k++)
                if (host_binding_equal(def[k], all[i][s])) own = 1;
            if (!own && guest_conflict(all[i][s], err, errsz) != HOST_CONFLICT_NONE)
                return -1;
            for (int k = 0; k < i * HOST_ACTION_SLOTS + s; k++)
                if (host_binding_equal(all[k / HOST_ACTION_SLOTS][k % HOST_ACTION_SLOTS],
                                       all[i][s])) {
                    host_binding_text(all[i][s], what, sizeof what);
                    set_err(err, errsz, host_text("shortcuts.error.twice",
                            "'%s' is there twice."), what);
                    return -1;
                }
        }
    }
    *at = -1;
    return 0;
}

int host_profile_add(const char *name, const HostShortcut *list, int n,
                     char *err, size_t errsz)
{
    int at, i;
    if (host_profile_check(name, list, n, &at, err, errsz) != 0) return -1;
    if ((i = profile_find(&g_prof, name)) >= 0)
        return host_profile_select(i, err, errsz) == 0 ? 1 : -1;
    if (g_prof.n == HOST_PROFILES_MAX) {
        set_err(err, errsz, host_text("shortcuts.error.profiles",
                "There can be at most %d profiles."), HOST_PROFILES_MAX);
        return -1;
    }
    change_begin();
    Profile *p = &g_prof.p[g_prof.n];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    g_prof.active = g_prof.n++;
    apply_profile();                    /* start from the defaults */
    for (i = 0; i < n; i++) {
        HostBinding want[HOST_ACTION_SLOTS], def[HOST_ACTION_SLOTS];
        int action = host_action_find(list[i].id), says;
        bindings_parse(list[i].keys, want, &says, NULL, NULL, 0);
        /* A list that only names keys leaves the gamepad alone, and the reverse. */
        default_bindings(action, def);
        for (int s = 0; s < HOST_ACTION_SLOTS; s++)
            if (!(says & (s == HOST_ACTION_PAD_SLOT ? SAYS_PAD : SAYS_KEYS)))
                want[s] = def[s];
        (void)store_bindings(action, want);  /* it fits */
    }
    return change_commit(err, errsz);
}

int host_profile_delete(int index, char *err, size_t errsz)
{
    if (index <= 0 || index >= g_prof.n) {      /* default is always first */
        set_err(err, errsz, "%s", host_text("shortcuts.error.keep_default",
                "The default profile cannot be deleted."));
        return -1;
    }
    change_begin();
    g_prof.n--;
    for (int i = index; i < g_prof.n; i++) g_prof.p[i] = g_prof.p[i + 1];
    if (g_prof.active == index) g_prof.active = 0;
    else if (g_prof.active > index) g_prof.active--;
    return change_commit(err, errsz);
}

static int replace_file(const char *from, const char *to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING |
                                 MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

/* Did the last replace_file() fail because there was nothing to move? */
static int file_missing(void)
{
#ifdef _WIN32
    return GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    return errno == ENOENT;
#endif
}

static int profiles_save(char *err, size_t errsz)
{
    char temp[sizeof g_path + 8], bad[sizeof g_path + 8];
    snprintf(temp, sizeof temp, "%s.tmp", g_path);
    snprintf(bad, sizeof bad, "%s.bad", g_path);
    FILE *f = fopen(temp, "wb");
    int ok = f != NULL;
    if (f) {
        fprintf(f, "# Lovelock host shortcuts.  Lovelock rewrites this file; "
                   "see docs/QOL.md.\nversion = %d\nprofile = %s\n",
                HOST_SHORTCUTS_VERSION, active_profile()->name);
        for (int i = 0; i < g_prof.n; i++) {
            fprintf(f, "\n[%s]\n", g_prof.p[i].name);
            for (int k = 0; k < g_prof.p[i].n; k++)
                fprintf(f, "%s = %s\n", g_prof.p[i].e[k].id,
                        g_prof.p[i].e[k].keys);
        }
        ok = !ferror(f);
        if (fclose(f) != 0) ok = 0;
    }
    if (ok && g_file_bad) ok = replace_file(g_path, bad) == 0 || file_missing();
    if (ok) ok = replace_file(temp, g_path) == 0;
    if (!ok) {
        remove(temp);
        set_err(err, errsz, host_text("shortcuts.error.save",
                "Not changed: cannot write %s"), g_path);
        return -1;
    }
    g_file_bad = 0;
    return 0;
}

/* One line of the file.  *cur is the open section, or NULL before the first.
 * Returns NULL, or what is wrong. */
static const char *parse_line(char *line, Profiles *ps, Profile **cur,
                              int *version, char active[KEYS_MAX])
{
    char *s = keymap_trim(line);
    size_t n = strlen(s);
    if (!n || *s == '#' || *s == ';') return NULL;
    if (*s != '[') {
        char *eq = strchr(s, '=');
        if (!eq) return "expected name = value";
        *eq = '\0';
        char *key = keymap_trim(s), *val = keymap_trim(eq + 1);
        if (!*key || strlen(key) >= ID_MAX || strlen(val) >= KEYS_MAX)
            return "name or value has a bad length";
        if (*cur) {
            Entry *e = profile_entry(*cur, key);    /* the last one wins */
            if (!e && (*cur)->n == ENTRY_MAX) return "too many shortcuts";
            if (!e) e = &(*cur)->e[(*cur)->n++];
            snprintf(e->id, sizeof e->id, "%s", key);
            snprintf(e->keys, sizeof e->keys, "%s", val);
        } else if (!strcmp(key, "version")) {
            char *end;
            long v = strtol(val, &end, 10);
            if (end == val || *end || v < 1) return "bad version";
            if (v > HOST_SHORTCUTS_VERSION)
                return "written by a newer version of Lovelock";
            *version = (int)v;
        } else if (!strcmp(key, "profile")) {
            snprintf(active, KEYS_MAX, "%s", val);
        } else {
            return "unknown setting";
        }
        return NULL;
    }
    if (!*version) return "missing version";
    if (s[n - 1] != ']') return "expected [profile name]";
    s[n - 1] = '\0';
    s = keymap_trim(s + 1);
    if (!profile_name_ok(s)) return "bad profile name";
    int i = profile_find(ps, s);
    if (i > 0 || (i == 0 && ps->p[0].n)) return "duplicate profile";
    if (i < 0) {
        if (ps->n == HOST_PROFILES_MAX) return "too many profiles";
        i = ps->n++;
        snprintf(ps->p[i].name, sizeof ps->p[i].name, "%s", s);
    }
    *cur = &ps->p[i];
    return NULL;
}

int host_profiles_load(const char *path, char *err, size_t errsz)
{
    char line[512], active[KEYS_MAX] = HOST_PROFILE_DEFAULT;
    int lineno = 0, version = 0;
    const char *bad = NULL;
    Profile *cur = NULL;
    set_err(err, errsz, "%s", "");
    if (!path || !*path || strlen(path) >= sizeof g_path) {
        set_err(err, errsz, "bad shortcuts file name");
        return -1;
    }
    change_begin();
    memset(&g_prof, 0, sizeof g_prof);
    g_prof.n = 1;
    snprintf(g_prof.p[0].name, sizeof g_prof.p[0].name, HOST_PROFILE_DEFAULT);
    snprintf(g_path, sizeof g_path, "%s", path);
    g_file_bad = 0;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f && errno != ENOENT) {
        g_file_bad = 1;                 /* it may hold profiles: keep it */
        set_err(err, errsz, "%s: cannot read %s", strerror(errno), path);
        apply_profile();
        return -1;
    }
    while (f && !bad && fgets(line, sizeof line, f)) {
        lineno++;
        char *s = line;
        if (lineno == 1 && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
        if (strlen(line) == sizeof line - 1) bad = "line too long";
        else bad = parse_line(s, &g_prof, &cur, &version, active);
    }
    if (f) {
        if (!bad && ferror(f)) bad = "read error";
        if (!bad && !version) bad = "missing version";
        fclose(f);
    }
    if (bad) {
        set_err(err, errsz, "line %d: %s in %s", lineno, bad, path);
        memset(&g_prof, 0, sizeof g_prof);
        g_prof.n = 1;
        snprintf(g_prof.p[0].name, sizeof g_prof.p[0].name, HOST_PROFILE_DEFAULT);
        g_file_bad = 1;
        apply_profile();
        return -1;
    }
    int i = profile_find(&g_prof, active);
    g_prof.active = i < 0 ? 0 : i;
    apply_profile();
    if (i < 0) {
        set_err(err, errsz, "no profile named '%s' in %s", active, path);
        return 1;
    }
    if (g_skipped[0]) {
        set_err(err, errsz, "%s in %s", g_skipped, path);
        return 1;
    }
    return 0;
}
