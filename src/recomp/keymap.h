/*
 * keymap.h - pure host-key / guest-key translation and remap helpers.
 *
 * Shared by the Win32/SDL2 input backends in main.c and exercised directly
 * by tools/runtime_selftest.c (no SDL/Win32 headers needed).
 *
 * Guest key events use the BIOS INT 09h/INT 16h AX form:
 *
 *     scan << 8 | ascii
 *
 * where `scan` is an IBM PC/XT set-1 make code (1..0x7F; bit 7 is the break
 * flag used only on releases).  Host keys are normalized to the same set-1
 * physical scan code; the ASCII byte comes from the host keyboard layout /
 * shift / caps / AltGr state (WM_CHAR on Win32, SDL_TEXTINPUT on SDL2),
 * converted to the DOS CP437 code page.  A host keymap entry replaces the
 * entire guest AX word for a physical host scan code.
 */
#ifndef SIMEARTH_KEYMAP_H
#define SIMEARTH_KEYMAP_H

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEYMAP_MAX_ENTRIES 128

struct KeyRemapEntry {
    uint8_t host_scan;   /* set-1 physical scan code, 1..0x7F */
    uint16_t guest_ax;   /* guest make AX word: scan<<8 | ascii */
};

struct KeyMap {
    int count;
    struct KeyRemapEntry entries[KEYMAP_MAX_ENTRIES];
};

static inline void keymap_init(struct KeyMap *km)
{
    if (km) {
        km->count = 0;
        memset(km->entries, 0, sizeof km->entries);
    }
}

static inline const struct KeyRemapEntry *keymap_find(const struct KeyMap *km,
                                                      uint8_t host_scan)
{
    if (!km) return NULL;
    for (int i = 0; i < km->count; i++) {
        if (km->entries[i].host_scan == host_scan)
            return &km->entries[i];
    }
    return NULL;
}

/* Return the remapped guest AX word for a host scan code, or default_ax when
 * the host key is not remapped.  The mapping is applied on makes; callers
 * track the make AX by host-key identity so the matching break uses the same
 * guest scan code. */
static inline uint16_t keymap_apply(const struct KeyMap *km, uint8_t host_scan,
                                    uint16_t default_ax)
{
    const struct KeyRemapEntry *e = keymap_find(km, host_scan);
    return e ? e->guest_ax : default_ax;
}

/* UTF-8 decode of the first code point (returns 0 on empty/invalid). */
static inline uint32_t keymap_utf8_first(const char *s, size_t n)
{
    if (!s || n == 0) return 0;
    const unsigned char *p = (const unsigned char *)s;
    unsigned b0 = p[0];
    if (b0 < 0x80) return b0;
    if ((b0 & 0xE0) == 0xC0 && n >= 2 && (p[1] & 0xC0) == 0x80) {
        unsigned cp = ((b0 & 0x1F) << 6) | (p[1] & 0x3F);
        return cp >= 0x80 ? cp : 0;
    }
    if ((b0 & 0xF0) == 0xE0 && n >= 3 &&
        (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        unsigned cp = ((b0 & 0x0F) << 12) |
                      ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return cp >= 0x800 ? cp : 0;
    }
    if ((b0 & 0xF8) == 0xF0 && n >= 4 &&
        (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        (p[3] & 0xC0) == 0x80) {
        unsigned cp = ((b0 & 0x07) << 18) |
                      ((p[1] & 0x3F) << 12) |
                      ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return cp >= 0x10000 ? cp : 0;
    }
    return 0;
}

/* CP437 printable supplement (0x80..0xFF), sorted by Unicode code point.
 * Generated from the standard CP437 table; excludes control glyphs and NBSP. */
struct KeymapCp437Entry { uint32_t cp; uint8_t dos; };
static const struct KeymapCp437Entry keymap_cp437_table[] = {
    { 0x00A1, 0xAD }, { 0x00A2, 0x9B }, { 0x00A3, 0x9C }, { 0x00A5, 0x9D },
    { 0x00AA, 0xA6 }, { 0x00AB, 0xAE }, { 0x00AC, 0xAA }, { 0x00B0, 0xF8 },
    { 0x00B1, 0xF1 }, { 0x00B2, 0xFD }, { 0x00B5, 0xE6 }, { 0x00B7, 0xFA },
    { 0x00BA, 0xA7 }, { 0x00BB, 0xAF }, { 0x00BC, 0xAC }, { 0x00BD, 0xAB },
    { 0x00BF, 0xA8 }, { 0x00C4, 0x8E }, { 0x00C5, 0x8F }, { 0x00C6, 0x92 },
    { 0x00C7, 0x80 }, { 0x00C9, 0x90 }, { 0x00D1, 0xA5 }, { 0x00D6, 0x99 },
    { 0x00DC, 0x9A }, { 0x00DF, 0xE1 }, { 0x00E0, 0x85 }, { 0x00E1, 0xA0 },
    { 0x00E2, 0x83 }, { 0x00E4, 0x84 }, { 0x00E5, 0x86 }, { 0x00E6, 0x91 },
    { 0x00E7, 0x87 }, { 0x00E8, 0x8A }, { 0x00E9, 0x82 }, { 0x00EA, 0x88 },
    { 0x00EB, 0x89 }, { 0x00EC, 0x8D }, { 0x00ED, 0xA1 }, { 0x00EE, 0x8C },
    { 0x00EF, 0x8B }, { 0x00F1, 0xA4 }, { 0x00F2, 0x95 }, { 0x00F3, 0xA2 },
    { 0x00F4, 0x93 }, { 0x00F6, 0x94 }, { 0x00F7, 0xF6 }, { 0x00F9, 0x97 },
    { 0x00FA, 0xA3 }, { 0x00FB, 0x96 }, { 0x00FC, 0x81 }, { 0x00FF, 0x98 },
    { 0x0192, 0x9F }, { 0x0393, 0xE2 }, { 0x0398, 0xE9 }, { 0x03A3, 0xE4 },
    { 0x03A6, 0xE8 }, { 0x03A9, 0xEA }, { 0x03B1, 0xE0 }, { 0x03B4, 0xEB },
    { 0x03B5, 0xEE }, { 0x03C0, 0xE3 }, { 0x03C3, 0xE5 }, { 0x03C4, 0xE7 },
    { 0x03C6, 0xED }, { 0x207F, 0xFC }, { 0x20A7, 0x9E }, { 0x2219, 0xF9 },
    { 0x221A, 0xFB }, { 0x221E, 0xEC }, { 0x2229, 0xEF }, { 0x2248, 0xF7 },
    { 0x2261, 0xF0 }, { 0x2264, 0xF3 }, { 0x2265, 0xF2 }, { 0x2310, 0xA9 },
    { 0x2320, 0xF4 }, { 0x2321, 0xF5 }, { 0x2500, 0xC4 }, { 0x2502, 0xB3 },
    { 0x250C, 0xDA }, { 0x2510, 0xBF }, { 0x2514, 0xC0 }, { 0x2518, 0xD9 },
    { 0x251C, 0xC3 }, { 0x2524, 0xB4 }, { 0x252C, 0xC2 }, { 0x2534, 0xC1 },
    { 0x253C, 0xC5 }, { 0x2550, 0xCD }, { 0x2551, 0xBA }, { 0x2552, 0xD5 },
    { 0x2553, 0xD6 }, { 0x2554, 0xC9 }, { 0x2555, 0xB8 }, { 0x2556, 0xB7 },
    { 0x2557, 0xBB }, { 0x2558, 0xD4 }, { 0x2559, 0xD3 }, { 0x255A, 0xC8 },
    { 0x255B, 0xBE }, { 0x255C, 0xBD }, { 0x255D, 0xBC }, { 0x255E, 0xC6 },
    { 0x255F, 0xC7 }, { 0x2560, 0xCC }, { 0x2561, 0xB5 }, { 0x2562, 0xB6 },
    { 0x2563, 0xB9 }, { 0x2564, 0xD1 }, { 0x2565, 0xD2 }, { 0x2566, 0xCB },
    { 0x2567, 0xCF }, { 0x2568, 0xD0 }, { 0x2569, 0xCA }, { 0x256A, 0xD8 },
    { 0x256B, 0xD7 }, { 0x256C, 0xCE }, { 0x2580, 0xDF }, { 0x2584, 0xDC },
    { 0x2588, 0xDB }, { 0x258C, 0xDD }, { 0x2590, 0xDE }, { 0x2591, 0xB0 },
    { 0x2592, 0xB1 }, { 0x2593, 0xB2 }, { 0x25A0, 0xFE },
};

/* Host Unicode text code point -> guest DOS ASCII/CP437 byte.
 * ASCII printable characters are unchanged; common Latin-1 accented letters,
 * symbols and the standard CP437 graphic characters map to their CP437 byte.
 * Common typographic punctuation is folded to ASCII quotes/dashes; unknown
 * printable characters fall back to '?' so typing never injects a misleading
 * CP437 glyph.  Control bytes pass through; combining marks return 0. */
static inline uint8_t keymap_unicode_to_dos(uint32_t cp)
{
    if (cp == 0) return 0;
    if (cp < 0x20) return (uint8_t)cp;
    if (cp >= 0x20 && cp <= 0x7E) return (uint8_t)cp;
    if (cp == 0x7F) return 0;
    if (cp == 0x00A0) return 0x20;             /* NBSP -> space */
    if (cp >= 0x0300 && cp <= 0x036F) return 0; /* combining marks */
    if (cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x201B ||
        cp == 0x2032)
        return 0x27;                           /* curly apostrophes */
    if (cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x201F ||
        cp == 0x2033)
        return 0x22;                           /* curly double quotes */
    if ((cp >= 0x2010 && cp <= 0x2015) || cp == 0x2212)
        return 0x2D;                           /* dashes/minus */
    if (cp == 0x2022 || cp == 0x00B7) return 0x2A; /* bullet */
    if (cp == 0x2026) return 0x2E;             /* ellipsis */
    if (cp == 0x20AC) return 0x3F;             /* euro not in CP437 */
    if (cp == 0x0152) return 0x4F;             /* OE -> O */
    if (cp == 0x0153) return 0x6F;             /* oe -> o */
    if (cp == 0x0160) return 0x53;             /* S caron -> S */
    if (cp == 0x0161) return 0x73;             /* s caron -> s */
    if (cp == 0x017D) return 0x5A;             /* Z caron -> Z */
    if (cp == 0x017E) return 0x7A;             /* z caron -> z */
    if (cp == 0x0178) return 0x59;             /* Y diaeresis -> Y */
    if (cp >= 0x0080) {
        size_t lo = 0, hi = sizeof keymap_cp437_table /
                            sizeof keymap_cp437_table[0];
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            uint32_t t = keymap_cp437_table[mid].cp;
            if (t == cp) return keymap_cp437_table[mid].dos;
            if (t < cp) lo = mid + 1;
            else hi = mid;
        }
        /* Fold remaining Latin-1 letters missing from CP437 to their base
         * ASCII letter; other unknown printable characters use '?'. */
        if (cp >= 0x00C0 && cp <= 0x00C5) return 'A';
        if (cp == 0x00C7) return 'C';
        if (cp >= 0x00C8 && cp <= 0x00CB) return 'E';
        if (cp >= 0x00CC && cp <= 0x00CF) return 'I';
        if (cp == 0x00D0) return 'D';
        if (cp >= 0x00D2 && cp <= 0x00D6) return 'O';
        if (cp == 0x00D8) return 'O';
        if (cp >= 0x00D9 && cp <= 0x00DC) return 'U';
        if (cp == 0x00DD) return 'Y';
        if (cp == 0x00DE) return 'T';
        if (cp == 0x00F0) return 'd';
        if (cp == 0x00F8) return 'o';
        if (cp == 0x00FD) return 'y';
        if (cp == 0x00FE) return 't';
        return 0x3F;
    }
    return (uint8_t)cp;   /* remaining control range 0x20..0x7F handled above */
}

/* USB HID keyboard usage (SDL_Scancode value) -> IBM PC set-1 make code.
 * Returns 0 for unmapped/reserved usages. */
static inline uint8_t keymap_scan_from_hid(unsigned usage)
{
    switch (usage) {
        /* letters (US physical positions) */
        case 4: return 0x1E;   /* A */
        case 5: return 0x30;   /* B */
        case 6: return 0x2E;   /* C */
        case 7: return 0x20;   /* D */
        case 8: return 0x12;   /* E */
        case 9: return 0x21;   /* F */
        case 10: return 0x22;  /* G */
        case 11: return 0x23;  /* H */
        case 12: return 0x17;  /* I */
        case 13: return 0x24;  /* J */
        case 14: return 0x25;  /* K */
        case 15: return 0x26;  /* L */
        case 16: return 0x32;  /* M */
        case 17: return 0x31;  /* N */
        case 18: return 0x18;  /* O */
        case 19: return 0x19;  /* P */
        case 20: return 0x10;  /* Q */
        case 21: return 0x13;  /* R */
        case 22: return 0x1F;  /* S */
        case 23: return 0x14;  /* T */
        case 24: return 0x16;  /* U */
        case 25: return 0x2F;  /* V */
        case 26: return 0x11;  /* W */
        case 27: return 0x2D;  /* X */
        case 28: return 0x15;  /* Y */
        case 29: return 0x2C;  /* Z */
        /* number row */
        case 30: return 0x02;  /* 1 */
        case 31: return 0x03;  /* 2 */
        case 32: return 0x04;  /* 3 */
        case 33: return 0x05;  /* 4 */
        case 34: return 0x06;  /* 5 */
        case 35: return 0x07;  /* 6 */
        case 36: return 0x08;  /* 7 */
        case 37: return 0x09;  /* 8 */
        case 38: return 0x0A;  /* 9 */
        case 39: return 0x0B;  /* 0 */
        /* editing / whitespace */
        case 40: return 0x1C;  /* Enter */
        case 41: return 0x01;  /* Escape */
        case 42: return 0x0E;  /* Backspace */
        case 43: return 0x0F;  /* Tab */
        case 44: return 0x39;  /* Space */
        case 45: return 0x0C;  /* - */
        case 46: return 0x0D;  /* = */
        case 47: return 0x1A;  /* [ */
        case 48: return 0x1B;  /* ] */
        case 49: return 0x2B;  /* \ */
        case 50: return 0x56;  /* non-US # / ~ (ISO extra key) */
        case 51: return 0x27;  /* ; */
        case 52: return 0x28;  /* ' */
        case 53: return 0x29;  /* ` */
        case 54: return 0x33;  /* , */
        case 55: return 0x34;  /* . */
        case 56: return 0x35;  /* / */
        case 57: return 0x3A;  /* CapsLock */
        case 58: return 0x3B;  /* F1 */
        case 59: return 0x3C;  /* F2 */
        case 60: return 0x3D;  /* F3 */
        case 61: return 0x3E;  /* F4 */
        case 62: return 0x3F;  /* F5 */
        case 63: return 0x40;  /* F6 */
        case 64: return 0x41;  /* F7 */
        case 65: return 0x42;  /* F8 */
        case 66: return 0x43;  /* F9 */
        case 67: return 0x44;  /* F10 */
        case 68: return 0x57;  /* F11 */
        case 69: return 0x58;  /* F12 */
        case 70: return 0x37;  /* PrintScreen */
        case 71: return 0x46;  /* ScrollLock */
        case 73: return 0x52;  /* Insert */
        case 74: return 0x47;  /* Home */
        case 75: return 0x49;  /* PageUp */
        case 76: return 0x53;  /* Delete */
        case 77: return 0x4F;  /* End */
        case 78: return 0x51;  /* PageDown */
        case 79: return 0x4D;  /* Right */
        case 80: return 0x4B;  /* Left */
        case 81: return 0x50;  /* Down */
        case 82: return 0x48;  /* Up */
        case 83: return 0x45;  /* NumLock */
        case 84: return 0x35;  /* keypad / */
        case 85: return 0x37;  /* keypad * */
        case 86: return 0x4A;  /* keypad - */
        case 87: return 0x4E;  /* keypad + */
        case 88: return 0x1C;  /* keypad Enter */
        case 89: return 0x4F;  /* keypad 1 */
        case 90: return 0x50;  /* keypad 2 */
        case 91: return 0x51;  /* keypad 3 */
        case 92: return 0x4B;  /* keypad 4 */
        case 93: return 0x4C;  /* keypad 5 */
        case 94: return 0x4D;  /* keypad 6 */
        case 95: return 0x47;  /* keypad 7 */
        case 96: return 0x48;  /* keypad 8 */
        case 97: return 0x49;  /* keypad 9 */
        case 98: return 0x52;  /* keypad 0 */
        case 99: return 0x53;  /* keypad . */
        case 100: return 0x56; /* non-US \ (ISO extra key) */
        case 224: return 0x1D; /* LeftCtrl */
        case 225: return 0x2A; /* LeftShift */
        case 226: return 0x38; /* LeftAlt */
        case 228: return 0x1D; /* RightCtrl */
        case 229: return 0x36; /* RightShift */
        case 230: return 0x38; /* RightAlt */
        default: return 0;
    }
}

/* Well-known PC set-1 scan codes used for host-key remap names. */
static inline int keymap_scan_from_name(const char *tok)
{
    if (!tok || !*tok) return -1;
    char up[32];
    size_t n = strlen(tok);
    if (n >= sizeof up) return -1;
    for (size_t i = 0; i <= n; i++)
        up[i] = (char)toupper((unsigned char)tok[i]);
    /* Key names first so single letters A..F are letters, not hex digits. */
    if (n == 1 && up[0] >= 'A' && up[0] <= 'Z') {
        static const unsigned char az[26] = {
            0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
            0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,
            0x15,0x2C
        };
        return az[up[0] - 'A'];
    }
    if (n == 1 && up[0] >= '0' && up[0] <= '9') {
        if (up[0] == '0') return 0x0B;
        return (up[0] - '1') + 0x02;
    }
    static const struct { const char *name; unsigned char scan; } names[] = {
        { "ENTER", 0x1C }, { "RETURN", 0x1C }, { "ESC", 0x01 },
        { "ESCAPE", 0x01 }, { "SPACE", 0x39 }, { "BACKSPACE", 0x0E },
        { "BKSP", 0x0E }, { "TAB", 0x0F }, { "UP", 0x48 }, { "DOWN", 0x50 },
        { "LEFT", 0x4B }, { "RIGHT", 0x4D }, { "HOME", 0x47 }, { "END", 0x4F },
        { "PGUP", 0x49 }, { "PAGEUP", 0x49 }, { "PGDN", 0x51 },
        { "PAGEDOWN", 0x51 }, { "INSERT", 0x52 }, { "INS", 0x52 },
        { "DELETE", 0x53 }, { "DEL", 0x53 }, { "CAPS", 0x3A },
        { "CAPSLOCK", 0x3A }, { "NUMLOCK", 0x45 }, { "SCROLLLOCK", 0x46 },
        { "LSHIFT", 0x2A }, { "SHIFT", 0x2A }, { "RSHIFT", 0x36 },
        { "LCTRL", 0x1D }, { "CTRL", 0x1D }, { "RCTRL", 0x1D },
        { "LALT", 0x38 }, { "ALT", 0x38 }, { "RALT", 0x38 },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strcmp(up, names[i].name) == 0) return names[i].scan;
    }
    if (n >= 2 && n <= 3 && up[0] == 'F' && isdigit((unsigned char)up[1])) {
        int fnum = atoi(up + 1);
        if (fnum >= 1 && fnum <= 10) return 0x3B + (fnum - 1);
    }
    /* Numeric physical scan: 0xNN or any two hex digits not a name above. */
    const char *h = tok;
    if (n >= 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
    size_t hn = strlen(h);
    if (hn == 0 || hn > 2) return -1;
    for (size_t i = 0; i < hn; i++)
        if (!isxdigit((unsigned char)h[i])) return -1;
    unsigned long v = strtoul(h, NULL, 16);
    if (v < 1 || v > 0x7F) return -1;
    return (int)v;
}

/* Parse a guest AX word: hex SSAA (1..4 hex digits, optional 0x), or
 * "SS:AA" (scan:ascii, both hex), or a bare <=0x7F scan (ascii 0), matching
 * SIMEARTH_KEYS/SIMEARTH_KEY_SCRIPT token semantics.  Returns 0 on error,
 * else make AX with scan 1..0x7F. */
static inline uint16_t keymap_parse_guest_word(const char *tok)
{
    if (!tok || !*tok) return 0;
    while (*tok && isspace((unsigned char)*tok)) tok++;
    char buf[64];
    size_t n = strlen(tok);
    while (n > 0 && isspace((unsigned char)tok[n - 1])) n--;
    if (n == 0 || n >= sizeof buf) return 0;
    memcpy(buf, tok, n);
    buf[n] = '\0';
    char *colon = strchr(buf, ':');
    if (colon) {
        *colon = '\0';
        const char *a = buf, *b = colon + 1;
        if (!*a || !*b || strlen(a) > 2 || strlen(b) > 2) return 0;
        for (const char *p = a; *p; p++)
            if (!isxdigit((unsigned char)*p)) return 0;
        for (const char *p = b; *p; p++)
            if (!isxdigit((unsigned char)*p)) return 0;
        unsigned long sv = strtoul(a, NULL, 16);
        unsigned long av = strtoul(b, NULL, 16);
        if (sv < 1 || sv > 0x7F || av > 0xFF) return 0;
        return (uint16_t)((sv << 8) | av);
    }
    const char *h = buf;
    if (n >= 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
    size_t hn = strlen(h);
    if (hn == 0 || hn > 4) return 0;
    for (size_t i = 0; i < hn; i++)
        if (!isxdigit((unsigned char)h[i])) return 0;
    unsigned long v = strtoul(h, NULL, 16);
    if (hn <= 2) {
        if (v < 1 || v > 0x7F) return 0;
        v <<= 8;
    }
    unsigned scan = (unsigned)((v >> 8) & 0xFF);
    if (scan < 1 || scan > 0x7F) return 0;
    return (uint16_t)v;
}

static inline int keymap_add(struct KeyMap *km, uint8_t host_scan,
                             uint16_t guest_ax)
{
    if (!km || host_scan < 1 || host_scan > 0x7F) return -1;
    for (int i = 0; i < km->count; i++) {
        if (km->entries[i].host_scan == host_scan) {
            km->entries[i].guest_ax = guest_ax;
            return 0;
        }
    }
    if (km->count >= KEYMAP_MAX_ENTRIES) return -1;
    km->entries[km->count].host_scan = host_scan;
    km->entries[km->count].guest_ax = guest_ax;
    km->count++;
    return 0;
}

static inline char *keymap_trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

/* Parse one keymap line.  Expected syntax: `host = guest` with #/; comments
 * and blank lines allowed.  Returns 0 on success, -1 with a message in err. */
static inline int keymap_parse_line(const char *line, int lineno,
                                    const char *path, struct KeyMap *km,
                                    char *err, size_t errsz)
{
    char buf[1024];
    if (!line) return 0;
    if (strlen(line) >= sizeof buf) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: line too long", path ? path : "<keymap>", lineno);
        return -1;
    }
    snprintf(buf, sizeof buf, "%s", line);
    char *s = keymap_trim(buf);
    if (!*s || *s == '#' || *s == ';') return 0;
    char *eq = strchr(s, '=');
    if (!eq) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: expected host = guest",
                     path ? path : "<keymap>", lineno);
        return -1;
    }
    *eq = '\0';
    char *left = keymap_trim(s);
    char *right = keymap_trim(eq + 1);
    if (!*left || !*right) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: expected host = guest",
                     path ? path : "<keymap>", lineno);
        return -1;
    }
    int host_scan = keymap_scan_from_name(left);
    if (host_scan < 1) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: unknown or invalid host key '%s'",
                     path ? path : "<keymap>", lineno, left);
        return -1;
    }
    uint16_t guest_ax = keymap_parse_guest_word(right);
    if (!guest_ax) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: invalid guest AX word '%s' "
                     "(expected SSAA, SS:AA or scan hex, scan 01..7F)",
                     path ? path : "<keymap>", lineno, right);
        return -1;
    }
    if (keymap_add(km, (uint8_t)host_scan, guest_ax) != 0) {
        if (err && errsz)
            snprintf(err, errsz, "%s:%d: too many keymap entries (max %d)",
                     path ? path : "<keymap>", lineno, KEYMAP_MAX_ENTRIES);
        return -1;
    }
    return 0;
}

/* Load a read-only keymap file.  Missing/unreadable files and invalid lines
 * fail with a clear error string; valid files may be empty. */
static inline int keymap_load_file(const char *path, struct KeyMap *km,
                                   char *err, size_t errsz)
{
    if (!path || !*path) {
        if (err && errsz) snprintf(err, errsz, "empty keymap path");
        return -1;
    }
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && errsz)
            snprintf(err, errsz, "cannot read keymap file '%s': %s",
                     path, strerror(errno));
        return -1;
    }
    int lineno = 0, rc = 0, first = 1;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        lineno++;
        size_t len = strlen(line);
        if (len == sizeof(line) - 1 && line[len - 1] != '\n') {
            if (err && errsz)
                snprintf(err, errsz, "%s:%d: line too long", path, lineno);
            rc = -1;
            break;
        }
        char *s = line;
        if (first) {
            first = 0;
            if ((unsigned char)s[0] == 0xEF &&
                (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
                s += 3;
        }
        if (keymap_parse_line(s, lineno, path, km, err, errsz) != 0) {
            rc = -1;
            break;
        }
    }
    if (rc == 0 && ferror(f)) {
        if (err && errsz)
            snprintf(err, errsz, "cannot read keymap file '%s'", path);
        rc = -1;
    }
    fclose(f);
    return rc;
}

/* ---- optional header self-test (cc -DKEYMAP_SELFTEST -x c keymap.h) --- */
#ifdef KEYMAP_SELFTEST
#include <assert.h>
int main(void)
{
    struct KeyMap km;
    struct { const char *s; uint8_t cp; } u[] = {
        { "A", 0x41 }, { "!", 0x21 }, { "z", 0x7A },
    };
    keymap_init(&km);
    assert(keymap_scan_from_hid(4) == 0x1E);
    assert(keymap_scan_from_hid(20) == 0x10);
    assert(keymap_scan_from_hid(28) == 0x15);
    assert(keymap_scan_from_hid(40) == 0x1C);
    assert(keymap_scan_from_hid(224) == 0x1D);
    assert(keymap_unicode_to_dos(0x00E9) == 0x82);
    assert(keymap_unicode_to_dos(0x00DF) == 0xE1);
    assert(keymap_unicode_to_dos(0x00C9) == 0x90);
    assert(keymap_unicode_to_dos(0x20AC) == 0x3F);
    assert(keymap_utf8_first("\xC3\xA9x", 3) == 0x00E9);
    for (size_t i = 0; i < sizeof u / sizeof u[0]; i++)
        assert(keymap_utf8_first(u[i].s, strlen(u[i].s)) == u[i].cp);
    assert(keymap_parse_guest_word("1C0D") == 0x1C0D);
    assert(keymap_parse_guest_word("1C:0D") == 0x1C0D);
    assert(keymap_parse_guest_word("39") == 0x3900);
    assert(keymap_parse_guest_word("0") == 0);
    assert(keymap_parse_guest_word("801C") == 0);
    keymap_parse_line("a = 1C0D", 1, "t", &km, NULL, 0);
    keymap_parse_line("0x2C = 1C:0D", 2, "t", &km, NULL, 0);
    assert(km.count == 2);
    assert(keymap_apply(&km, 0x1E, 0x1E61) == 0x1C0D);
    assert(keymap_apply(&km, 0x2C, 0x2C7A) == 0x1C0D);
    assert(keymap_apply(&km, 0x1F, 0x1F73) == 0x1F73);
    puts("keymap: ok");
    return 0;
}
#endif
#endif
