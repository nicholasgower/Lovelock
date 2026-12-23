/* guest_notice.c - decode the game's notices at function entry.  See guest_notice.h. */
#include "guest_notice.h"

#include "recomp_symbols.h"

#include <stdio.h>
#include <string.h>

#define DGROUP SIMEARTH_SYM_UI_WINDOW_STACK_SEGMENT
#define MIN_MEM 0xA0000u        /* everything read here is below the video window */

typedef struct Guest { const uint8_t *mem; uint32_t args; } Guest;

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return at + 1 < MIN_MEM ? (uint16_t)(m[at] | m[at + 1] << 8) : 0;
}

/* Argument word n; the body reads it at [bp+6+2n]. */
static uint16_t arg(const Guest *g, unsigned n)
{
    return rd16(g->mem, g->args + 2 * n);
}

/* The segment the guest keeps in a DGROUP word. */
static uint32_t seg_at(const Guest *g, uint32_t off)
{
    return rd16(g->mem, DGROUP * 16u + off) * 16u;
}

/* Append a guest string to out, with single spaces and none at the ends. */
static void add_string(const Guest *g, uint16_t seg, uint16_t off, char *out,
                       size_t n)
{
    char raw[161], text[161 * 3];
    size_t k = 0, len = strlen(out);
    for (uint32_t at = seg * 16u + off; k + 1 < sizeof raw && at < MIN_MEM; at++) {
        if (!g->mem[at]) break;
        raw[k++] = (char)g->mem[at];
    }
    raw[k] = '\0';
    guest_cp437_to_utf8(raw, text, sizeof text);
    int gap = len > 0;
    for (const char *p = text; *p; ) {
        if (*p == ' ') {
            gap = len > 0;
            p++;
            continue;
        }
        size_t c = 1;           /* one whole character */
        while (((unsigned char)p[c] & 0xC0) == 0x80) c++;
        if (len + (size_t)gap + c >= n) break;
        if (gap) out[len++] = ' ';
        gap = 0;
        memcpy(out + len, p, c);
        len += c;
        p += c;
    }
    out[len] = '\0';
}

/* The same through a far pointer in guest memory. */
static void add_string_at(const Guest *g, uint32_t ptr, char *out, size_t n)
{
    add_string(g, rd16(g->mem, ptr + 2), rd16(g->mem, ptr), out, n);
}

static void add_string_arg(const Guest *g, unsigned a, char *out, size_t n)
{
    add_string(g, arg(g, a + 1), arg(g, a), out, n);
}

/* ---- what is confirmed ------------------------------------------------- */

/* Tidal waves can start without fn_00F08, and types 7 to 15 are wars, plagues and
 * moving storms that go on in many cells at once. */
static int map_event_known(unsigned type)
{
    return type == 0 || (type >= 2 && type <= 6);
}

/* Box texts by the DGROUP offset of their first line. */
static int box_known(uint16_t text)
{
    static const uint16_t known[] = {
        0x006A,     /* ... have evolved. */
        0x044F,     /* the planetary exodus is complete */
        0x04A7,     /* civilization has collapsed */
        0x04F1,     /* back to the Dark Ages */
        0x0510,     /* technology advances */
        0x06A8,     /* the ocean boils off */
        0x08F0,     /* creation of the oceans */
        0x0AE2,     /* ... are now sentient. */
        0x0B3B,     /* multicellular life is extinct */
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i] == text) return 1;
    return 0;
}

/* 1, numerous hurricanes, never came up in a test game. */
static int alert_known(unsigned number)
{
    return (number >= 2 && number <= 4) || (number >= 11 && number <= 22);
}

int guest_notice_decode(const uint8_t *mem, size_t mem_size, const char *fn,
                        uint16_t ss, uint16_t sp, GuestNotice *out)
{
    Guest g = { mem, ss * 16u + (uint16_t)(sp + 4) };
    memset(out, 0, sizeof *out);
    if (!mem || mem_size < MIN_MEM) return 0;
    char *text = out->text;
    size_t n = sizeof out->text;
    if (!strcmp(fn, "fn_00F08")) {
        /* The body does nothing if the cell already has an event. */
        unsigned row = arg(&g, 0), col = arg(&g, 1);
        uint16_t cell = (uint16_t)(((row & ~1u) << 4) + (col >> 1) + 0xB706u);
        uint32_t at = seg_at(&g, 0xC1D6) + cell;
        out->kind = GUEST_NOTICE_MAP;
        out->id = arg(&g, 2);
        out->repeats = 1;
        if (at >= MIN_MEM || (mem[at] & 0x0F) || !map_event_known(out->id)) return 0;
        /* Events still start on the map of a planet that has ended. */
        if (!guest_state_read(mem, mem_size, &out->when)) return 0;
        add_string_at(&g, 0x3B2Du * 16u + 0xFE82u + out->id * 4u, text, n);
    } else if (!strcmp(fn, "fn_022D1")) {
        out->kind = GUEST_NOTICE_ALERT;
        out->id = arg(&g, 0);
        out->repeats = 1;
        if (!alert_known(out->id)) return 0;
        add_string_at(&g, seg_at(&g, 0xC228) + (uint16_t)(0xEBB1 + out->id * 4),
                      text, n);
    } else if (!strcmp(fn, "fn_11FA4")) {
        uint32_t table = seg_at(&g, 0xC78C);
        out->id = arg(&g, 1);
        if (out->id > 0x30 || out->id % 6) return 0;
        /* The game shows its last page again whenever it draws the clock of the
         * planet that has just ended. */
        if (out->id == 0x24 && !guest_state_read(mem, mem_size, &out->when)) return 0;
        add_string_at(&g, table + (uint16_t)(0xFD26 + out->id * 4), text, n);
        for (unsigned i = 1; i <= 5; i++)
            add_string_at(&g, table + (uint16_t)(0xFD26 + (out->id + i) * 4),
                          out->detail, sizeof out->detail);
    } else if (!strcmp(fn, "fn_11C88")) {
        out->id = arg(&g, 0);
        if (!box_known(out->id)) return 0;
        out->repeats = out->id == 0x6A8;    /* the ocean boils off */
        for (unsigned i = 0; i < 6; i += 2) add_string_arg(&g, i, text, n);
    } else if (!strcmp(fn, "fn_11992")) {
        out->id = arg(&g, 3);
        if (!box_known(out->id)) return 0;
        add_string_arg(&g, 1, text, n);
        add_string_arg(&g, 3, text, n);
    } else if (!strcmp(fn, "fn_11A4F")) {
        out->id = arg(&g, 1);
        if (!box_known(out->id)) return 0;
        add_string_arg(&g, 1, text, n);
    } else {
        return 0;
    }
    guest_state_read(mem, mem_size, &out->when);
    return 1;
}

int guest_notice_war(const uint8_t *mem, size_t mem_size, int *wars, GuestNotice *out)
{
    static const struct { uint32_t flag; uint16_t begins, ends; } war[2] = {
        { 0x3B2Du * 16u + 0xEC6Cu, 0x3C0, 0x3D2 },
        { 0x3B2Du * 16u + 0xEC6Bu, 0x3E2, 0x3F6 },
    };
    Guest g = { mem, 0 };
    if (!mem || mem_size < MIN_MEM) return 0;
    if (*wars < 0) *wars = (mem[war[0].flag] != 0) | (mem[war[1].flag] != 0) << 1;
    for (int i = 0; i < 2; i++) {
        int on = mem[war[i].flag] != 0;
        if (on == (*wars >> i & 1)) continue;
        *wars ^= 1 << i;
        memset(out, 0, sizeof *out);
        out->kind = GUEST_NOTICE_WAR;
        out->id = on ? war[i].begins : war[i].ends;
        add_string(&g, DGROUP, out->id, out->text, sizeof out->text);
        guest_state_read(mem, mem_size, &out->when);
        return 1;
    }
    return 0;
}
