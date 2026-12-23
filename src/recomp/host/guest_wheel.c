/* Mouse wheel over the game's own windows.
 *
 * Text windows scroll through the guest's own scrollbar routine
 * (ui_scrollbar_set_line).  The Edit window switches between its two native
 * map scales by posting the Options -> Compress Edit Screen command, exactly
 * as the menu does.  No scroll position or view scale is written from here.
 *
 * Which windows respond, which do not, and why: docs/GUEST_UI.md section 4. */
#include "guest_wheel.h"

#include "../runtime16.h"
#include "recomp_symbols.h"

#define DGROUP              SIMEARTH_SYM_UI_WINDOW_STACK_SEGMENT
#define WINDOW_SEG_PTR      0xC88Au     /* DGROUP words holding segments */
#define STACK_SEG_PTR       0xC8A0u
#define STACK_MAX           64
#define STACK_END           0x8000u
#define SCREEN_SIZE         0x7FAAu     /* width, height */
#define CLIP_DEPTH          0x9978u     /* number of saved clip states */
#define WINDOW_STRIDE       0x1Du
#define WINDOW_COUNT        35
#define WINDOW_RECT         0x05u

#define OBJ_FLAGS           0x02u
#define OBJ_RECT            0x04u
#define OBJ_TYPE            0x21u
#define OBJ_DATA            0x24u       /* scrollbar line, text pointer, title */
#define OBJ_LINK            0x26u       /* scrollbar: handle of its text pane */
#define OBJ_CLICKABLE       0x0001u
#define OBJ_MODAL           0x0100u     /* on object 0, the frame */
#define TYPE_TITLE          5u
#define TYPE_VSCROLL        7u
#define TYPE_TEXT           8u
#define NO_LINK             0xFFFFu

#define WIN_EDIT            0
#define WIN_TUTORIAL        20
#define WIN_LOAD            23
#define WIN_SAVE            24
#define WIN_HELP            26
#define WIN_QUESTION        30          /* number or word entry */
#define EDIT_MAP_OBJECT     0x17        /* the tile area of the Edit window */

#define CMD_COMPRESS_EDIT   0xFD42u     /* menu command 42 as an event target */
#define NO_OPEN_MENU        0xFFFFu
#define EVENT_QUEUE_SIZE    0xA31Eu     /* DGROUP words: capacity in events */
#define EVENT_QUEUE_READ    0xA324u     /* index of the oldest event */
#define LAST_CLICK_TARGET   0xA428u     /* DGROUP word: target of the last press */
#define EVENT_QUEUE_BASE    0xA32Cu     /* offset of the records */
#define EVENT_STRIDE        0x10u
#define EVENT_TARGET        0x0Cu
#define EVENT_CURRENT       0x0C47u     /* in the window segment */
#define LINES_PER_NOTCH     3

typedef struct { int left, top, right, bottom; } Rect;

static int g_enabled = 1;

void guest_wheel_set_enabled(int on) { g_enabled = on != 0; }
int  guest_wheel_enabled(void) { return g_enabled; }

static uint16_t dg16(CPU *cpu, uint16_t off)
{
    return mem_read16(cpu, DGROUP, off);
}

/* Coordinates are signed: a window can hang off the left or top edge. */
static Rect read_rect(CPU *cpu, uint16_t seg, uint16_t off)
{
    Rect r;
    r.left   = (int16_t)mem_read16(cpu, seg, off);
    r.top    = (int16_t)mem_read16(cpu, seg, (uint16_t)(off + 2));
    r.right  = (int16_t)mem_read16(cpu, seg, (uint16_t)(off + 4));
    r.bottom = (int16_t)mem_read16(cpu, seg, (uint16_t)(off + 6));
    return r;
}

static int inside(Rect r, int x, int y)
{
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

static uint16_t window_record(int win)
{
    return (uint16_t)(SIMEARTH_SYM_UI_WINDOW_TABLE_OFFSET +
                      win * WINDOW_STRIDE);
}

/* Find an object's record.  Returns the window's object count, 0 on failure. */
static int find_object(CPU *cpu, uint16_t win_seg, int win, int idx,
                       uint16_t *seg, uint16_t *off)
{
    uint16_t rec = window_record(win);
    uint16_t base = mem_read16(cpu, win_seg, rec);
    uint16_t s = mem_read16(cpu, win_seg, (uint16_t)(rec + 2));
    if (!s) return 0;
    int count = mem_read16(cpu, s, base);
    if (count <= 0 || count > 64 || idx < 0 || idx >= count) return 0;
    *seg = s;
    *off = (uint16_t)(base + mem_read16(cpu, s,
                                        (uint16_t)(base + 2 + idx * 2)));
    return count;
}

static Rect window_rect(CPU *cpu, uint16_t win_seg, int win)
{
    return read_rect(cpu, win_seg, (uint16_t)(window_record(win) +
                                              WINDOW_RECT));
}

/* Next window id down the stack from *i, or -1 at the end. */
static int next_window(CPU *cpu, int *i)
{
    uint16_t stack_seg = dg16(cpu, STACK_SEG_PTR);
    if (!stack_seg) stack_seg = DGROUP;
    while (*i < STACK_MAX) {
        uint16_t id = mem_read16(cpu, stack_seg, (uint16_t)(
            SIMEARTH_SYM_UI_WINDOW_STACK_OFFSET + (*i)++ * 2));
        if (id == STACK_END) break;
        if (id < WINDOW_COUNT) return id;
    }
    return -1;
}

/* Topmost open window containing the point, or -1.  *front is the window at
 * the top of the stack. */
static int window_at(CPU *cpu, uint16_t win_seg, int x, int y, int *front)
{
    int i = 0, win = next_window(cpu, &i);
    *front = win;
    while (win >= 0 && !inside(window_rect(cpu, win_seg, win), x, y))
        win = next_window(cpu, &i);
    return win;
}

/* Does a window in front of this one overlap the visible part of `a`?  The
 * guest scrolls a pane by copying screen pixels without clipping, so it would
 * paint over that window.  A real click never gets there: it raises the window
 * first. */
static int overlapped(CPU *cpu, uint16_t win_seg, int win, Rect a)
{
    int w_screen = dg16(cpu, SCREEN_SIZE);
    int h_screen = dg16(cpu, SCREEN_SIZE + 2);
    if (a.left < 0) a.left = 0;
    if (a.top < 0) a.top = 0;
    if (a.right > w_screen) a.right = w_screen;
    if (a.bottom > h_screen) a.bottom = h_screen;
    if (a.left >= a.right || a.top >= a.bottom) return 0;
    int i = 0, w;
    while ((w = next_window(cpu, &i)) >= 0 && w != win) {
        Rect b = window_rect(cpu, win_seg, w);
        if (a.left < b.right && b.left < a.right &&
            a.top < b.bottom && b.top < a.bottom)
            return 1;
    }
    return 0;
}

/* A button is held, or a window is being moved or resized.  That loop
 * (fn_1D564) keeps running with nothing held after a quick click or when moved
 * by keyboard, but it holds a saved clip state throughout; input loops that
 * are not in the middle of something hold none. */
static int dragging(CPU *cpu)
{
    return dg16(cpu, CLIP_DEPTH) != 0 ||
           (mem_read8(cpu, DGROUP, SIMEARTH_SYM_MOUSE_BUTTONS_HELD_OFFSET) & 3);
}

/* The guest itself would ignore a click here: another window is modal.  The
 * question window is modal without having the flag: its
 * text entry loop ends on any event, so a posted command would
 * submit the answer. */
static int input_blocked(CPU *cpu, uint16_t win_seg, int win, int front)
{
    uint16_t seg, off;
    if (front == win) return 0;
    if (front == WIN_QUESTION) return 1;
    return find_object(cpu, win_seg, front, 0, &seg, &off) &&
           (mem_read16(cpu, seg, (uint16_t)(off + OBJ_FLAGS)) & OBJ_MODAL);
}

/* A window other than 26 can also be showing Help; its title says so. */
static int titled_help(CPU *cpu, uint16_t win_seg, int win)
{
    uint16_t seg, off;
    for (int i = 0; find_object(cpu, win_seg, win, i, &seg, &off); i++) {
        static const char want[] = "help";
        if (mem_read8(cpu, seg, (uint16_t)(off + OBJ_TYPE)) != TYPE_TITLE)
            continue;
        uint16_t p = (uint16_t)(off + OBJ_DATA);
        uint8_t c;
        while ((c = mem_read8(cpu, seg, p)) == ' ' || c == '\t') p++;
        int n = 0;
        while (n < 4 && (mem_read8(cpu, seg, (uint16_t)(p + n)) | 0x20) ==
                            want[n])
            n++;
        if (n < 4) continue;
        p = (uint16_t)(p + 4);
        while ((c = mem_read8(cpu, seg, p)) == ' ' || c == '\t') p++;
        if (!c) return 1;
    }
    return 0;
}

/* Last valid first line of a text pane, the rule of guest fn_1EA87.  Returns 0
 * when everything fits and the pane cannot scroll. */
static int text_max_line(CPU *cpu, uint16_t seg, uint16_t off)
{
    int line_h = (int8_t)mem_read8(cpu, DGROUP,
                                   SIMEARTH_SYM_UI_LINE_HEIGHT_OFFSET);
    Rect r = read_rect(cpu, seg, (uint16_t)(off + OBJ_RECT));
    if (line_h <= 0 || r.bottom <= r.top) return 0;
    int visible = (r.bottom - r.top) / line_h;
    uint16_t slot_off = mem_read16(cpu, seg, (uint16_t)(off + OBJ_DATA));
    uint16_t slot_seg = mem_read16(cpu, seg, (uint16_t)(off + OBJ_DATA + 2));
    if (visible <= 0 || !slot_seg) return 0;
    uint16_t p = mem_read16(cpu, slot_seg, slot_off);
    uint16_t text_seg = mem_read16(cpu, slot_seg, (uint16_t)(slot_off + 2));
    if (!text_seg) return 0;
    int lines = 0;
    while (lines < 512 && mem_read8(cpu, text_seg, p)) {
        int len = 0;
        while (len < 1024 && mem_read8(cpu, text_seg, (uint16_t)(p + len)))
            len++;
        if (len >= 1024) return 0;
        p = (uint16_t)(p + len + 1);
        lines++;
    }
    return lines > visible ? lines - visible : 0;
}

/* Call a far cdecl guest function with word arguments (docs/ADDING_FEATURES.md
 * section 4.6).  The interrupted CPU state is restored afterwards. */
static void call_guest(CPU *cpu, uint16_t seg, uint16_t off,
                       const uint16_t *args, int nargs)
{
    CPU saved = *cpu;
    cpu->ds = DGROUP;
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

static int scroll_text(CPU *cpu, uint16_t win_seg, int win, int is_help,
                       int x, int y, int delta)
{
    uint16_t seg, off, tseg, toff;
    for (int i = 0; find_object(cpu, win_seg, win, i, &seg, &off); i++) {
        if (mem_read8(cpu, seg, (uint16_t)(off + OBJ_TYPE)) != TYPE_VSCROLL)
            continue;
        if (!is_help && !(mem_read16(cpu, seg, (uint16_t)(off + OBJ_FLAGS)) &
                          OBJ_CLICKABLE))
            continue;
        uint16_t link = mem_read16(cpu, seg, (uint16_t)(off + OBJ_LINK));
        int pane = link & 0xFF;
        if (link == NO_LINK || (link >> 8) != win || pane == i) continue;
        if (!find_object(cpu, win_seg, win, pane, &tseg, &toff) ||
            mem_read8(cpu, tseg, (uint16_t)(toff + OBJ_TYPE)) != TYPE_TEXT)
            continue;
        if (overlapped(cpu, win_seg, win,
                       read_rect(cpu, tseg, (uint16_t)(toff + OBJ_RECT))) ||
            overlapped(cpu, win_seg, win,
                       read_rect(cpu, seg, (uint16_t)(off + OBJ_RECT))))
            return 0;
        int max = text_max_line(cpu, tseg, toff);
        if (!max) continue;
        int cur = mem_read16(cpu, seg, (uint16_t)(off + OBJ_DATA));
        long next = (long)cur - (long)delta * LINES_PER_NOTCH;
        if (next < 0) next = 0;
        if (next > max) next = max;
        if (next == cur) return 0;
        if (trace_enabled()) {
            if (is_help)
                trace_log("[HOST] help wheel %d,%d delta=%d line %d->%d/%d\n",
                          x, y, delta, cur, (int)next, max);
            else
                trace_log("[HOST] list wheel win=%d %d,%d delta=%d "
                          "line %d->%d/%d\n",
                          win, x, y, delta, cur, (int)next, max);
        }
        const uint16_t args[3] = {
            (uint16_t)((win << 8) | i), (uint16_t)next, 1 /* redraw */
        };
        call_guest(cpu, SIMEARTH_SYM_UI_SCROLLBAR_SET_LINE_SEGMENT,
                   SIMEARTH_SYM_UI_SCROLLBAR_SET_LINE_OFFSET, args, 3);
        return 1;
    }
    return 0;
}

/* How many scale commands are waiting, or -1 if anything else is. */
static int waiting_zooms(CPU *cpu, uint16_t win_seg)
{
    int count = dg16(cpu, SIMEARTH_SYM_UI_EVENT_QUEUE_COUNT_OFFSET);
    int size = dg16(cpu, EVENT_QUEUE_SIZE), at = dg16(cpu, EVENT_QUEUE_READ);
    int zooms = 0;
    if (mem_read8(cpu, DGROUP, SIMEARTH_SYM_UI_EVENT_WAITING_FLAG_OFFSET)) {
        if (mem_read16(cpu, win_seg, EVENT_CURRENT + EVENT_TARGET) !=
            CMD_COMPRESS_EDIT)
            return -1;
        zooms++;
    }
    if (count > size || (count && at >= size)) return -1;
    for (; count > 0; count--) {
        uint16_t rec = (uint16_t)(dg16(cpu, EVENT_QUEUE_BASE) +
                                  at * EVENT_STRIDE);
        if (dg16(cpu, (uint16_t)(rec + EVENT_TARGET)) != CMD_COMPRESS_EDIT)
            return -1;
        zooms++;
        if (++at == size) at = 0;
    }
    return zooms;
}

/* The command is a toggle, so it is posted only when the map will not already
 * be at the wanted scale once the waiting ones have run.  Repeated notches can
 * then never undo each other, and a quick notch back is not lost. */
static int zoom_edit(CPU *cpu, uint16_t win_seg, int front,
                     int x, int y, int delta)
{
    uint16_t seg, off;
    int compress = delta < 0;
    int now = mem_read8(cpu, DGROUP,
                        SIMEARTH_SYM_EDIT_COMPRESS_FLAG_OFFSET) != 0;
    int waiting = waiting_zooms(cpu, win_seg);
    if (waiting < 0) return 0;
    now ^= waiting & 1;
    if (now == compress) return 0;
    if (!find_object(cpu, win_seg, WIN_EDIT, EDIT_MAP_OBJECT, &seg, &off) ||
        !inside(read_rect(cpu, seg, (uint16_t)(off + OBJ_RECT)), x, y))
        return 0;
    /* ui_event_loop redraws the Edit map only in these two cases. */
    if (front != WIN_EDIT &&
        !mem_read8(cpu, DGROUP, SIMEARTH_SYM_UPDATE_BACKGROUND_FLAG_OFFSET))
        return 0;
    if (trace_enabled())
        trace_log("[HOST] edit wheel %d,%d delta=%d compress %d->%d\n",
                  x, y, delta, now, compress);
    const uint16_t args[5] = { CMD_COMPRESS_EDIT, 0, 0, 0, 0 };
    call_guest(cpu, SIMEARTH_SYM_UI_EVENT_POST_SEGMENT,
               SIMEARTH_SYM_UI_EVENT_POST_OFFSET, args, 5);
    return 1;
}

int guest_double_click_target(CPU *cpu)
{
    uint16_t t = cpu && cpu->mem ? dg16(cpu, LAST_CLICK_TARGET) : 0;
    /* Icons below the Map, and the same ones in its popup */
    return t == 0x0105 || (t >= 0x010B && t <= 0x0110) || t == 0x0115 ||
           t == 0x1F02 || (t >= 0x1F08 && t <= 0x1F0D) ||
           t == 0x0903 ||                       /* Globe */
           t == 0x1716 || t == 0x1816;          /* file lists of Load and Save */
}

int guest_wheel(CPU *cpu, int x, int y, int delta)
{
    if (!g_enabled || !cpu || !cpu->mem || cpu->halted || !delta) return 0;
    uint16_t win_seg = dg16(cpu, WINDOW_SEG_PTR);
    if (!win_seg || dragging(cpu)) return 0;
    /* Closing a menu puts back the pixels it covered. */
    if (dg16(cpu, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_OFFSET) != NO_OPEN_MENU)
        return 0;
    int front;
    int win = window_at(cpu, win_seg, x, y, &front);
    if (win < 0) return 0;
    if (win == WIN_HELP || titled_help(cpu, win_seg, win))
        return scroll_text(cpu, win_seg, win, 1, x, y, delta);
    if (input_blocked(cpu, win_seg, win, front)) return 0;
    switch (win) {
        case WIN_TUTORIAL:
        case WIN_LOAD:
        case WIN_SAVE:
            return scroll_text(cpu, win_seg, win, 0, x, y, delta);
        case WIN_EDIT:
            return zoom_edit(cpu, win_seg, front, x, y, delta);
        default:
            return 0;
    }
}
