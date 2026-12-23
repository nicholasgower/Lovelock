/*
 * host_widgets.h - dependency-free drawing, text and widget helpers for host
 * overlays (issue #40).  See docs/OVERLAY.md, "Building an overlay page".
 *
 * Coordinates.  Three spaces exist; only the first two matter to pages:
 *   logical px  what pages lay out, draw and hit-test in (HwView.w x HwView.h)
 *   client px   logical * scale; the overlay surface and the window client area
 *   guest px    the game's own frame; overlays never use it
 *
 * Nothing here knows about SDL, Win32, the guest or global state.
 */
#ifndef LOVELOCK_HOST_WIDGETS_H
#define LOVELOCK_HOST_WIDGETS_H

#include <stddef.h>
#include <stdint.h>
#include "host_clipboard.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- input vocabulary shared by every overlay page ---------------------- */

/* Normalized keys (main.c maps Win32/SDL2 keys to these). */
typedef enum HostUiKey {
    HOST_UI_KEY_NONE = 0,
    HOST_UI_KEY_UP,
    HOST_UI_KEY_DOWN,
    HOST_UI_KEY_LEFT,
    HOST_UI_KEY_RIGHT,
    HOST_UI_KEY_ENTER,
    HOST_UI_KEY_ESCAPE,
    HOST_UI_KEY_BACKSPACE,
    HOST_UI_KEY_DELETE,
    HOST_UI_KEY_TAB,
    HOST_UI_KEY_SPACE,
    HOST_UI_KEY_HOME,
    HOST_UI_KEY_END,
    HOST_UI_KEY_F9,
    HOST_UI_KEY_PAGE_UP,
    HOST_UI_KEY_PAGE_DOWN,
    HOST_UI_KEY_BACKTAB,        /* Shift+Tab */
    HOST_UI_KEY_INSERT,
    /* Letters used by shortcuts.  Sent only while Ctrl is held; plain letters
     * arrive as characters. */
    HOST_UI_KEY_A,
    HOST_UI_KEY_C,
    HOST_UI_KEY_V,
    HOST_UI_KEY_X
} HostUiKey;

/* Modifiers held during a key press.  AltGr reports CTRL and ALT together, so
 * test shortcuts with hw_mods_ctrl(). */
#define HOST_UI_MOD_SHIFT 0x01u
#define HOST_UI_MOD_CTRL  0x02u
#define HOST_UI_MOD_ALT   0x04u
#define hw_mods_ctrl(mods) \
    (((mods) & (HOST_UI_MOD_CTRL | HOST_UI_MOD_ALT)) == HOST_UI_MOD_CTRL)

/* Bitmask returned by every input handler. */
typedef enum HostUiEventResult {
    HOST_UI_EVENT_IGNORED = 0,
    HOST_UI_EVENT_HANDLED = 1,
    HOST_UI_EVENT_OPENED = 2,
    HOST_UI_EVENT_CLOSED = 4,
    HOST_UI_EVENT_CHANGED = 8,
    HOST_UI_EVENT_RESTART_REQUESTED = 16
} HostUiEventResult;

typedef enum HwMouseType {
    HW_MOUSE_MOVE = 0,
    HW_MOUSE_DOWN,
    HW_MOUSE_UP,
    HW_MOUSE_WHEEL
} HwMouseType;

typedef struct HwMouse {
    HwMouseType type;
    int x, y;                   /* logical px */
    int button;                 /* 0 left, 1 right (DOWN/UP) */
    int wheel;                  /* notches, positive = up (WHEEL) */
} HwMouse;

typedef struct HwRect { int x, y, w, h; } HwRect;

int hw_rect_contains(const HwRect *r, int x, int y);
HwRect hw_rect_intersect(HwRect a, HwRect b);
HwRect hw_rect_inset(HwRect r, int dx, int dy);

/* ---- surface ------------------------------------------------------------ */

/* 0xAARRGGBB, straight (not premultiplied) alpha, top-down, stride == w.
 * Alpha 0 means "show the game". */
typedef struct HwSurface {
    uint32_t *px;
    int w, h;
    size_t cap;                 /* allocated pixels */
} HwSurface;

#define HW_SURFACE_MAX_DIM 16384

/* Returns 0 on success; -1 (surface unchanged) for bad sizes or no memory. */
int hw_surface_resize(HwSurface *s, int w, int h);
void hw_surface_free(HwSurface *s);
void hw_surface_clear(HwSurface *s, uint32_t argb);
/* Blend the surface over a same-sized top-down RGB24 image. */
void hw_surface_composite_rgb24(const HwSurface *s, uint8_t *rgb);
/* Premultiplied copy for backends that need it (GDI AlphaBlend). */
void hw_surface_premultiply(const HwSurface *s, uint32_t *dst);

/* ---- theme -------------------------------------------------------------- */

typedef enum HwColor {
    HW_COL_DIM = 0,             /* wash over the game behind a modal page */
    HW_COL_PANEL,
    HW_COL_PANEL_BORDER,
    HW_COL_TITLE,
    HW_COL_TEXT,
    HW_COL_TEXT_MUTED,          /* hints */
    HW_COL_TEXT_DISABLED,
    HW_COL_TEXT_VALUE,
    HW_COL_TEXT_ACTION,         /* action rows */
    HW_COL_TEXT_WARN,
    HW_COL_TEXT_ERROR,
    HW_COL_TEXT_OK,
    HW_COL_TEXT_SELECTED,
    HW_COL_TEXT_SELECTED_DISABLED,
    HW_COL_SELECTION,
    HW_COL_SELECTION_BORDER,
    HW_COL_HOVER,
    HW_COL_BUTTON,
    HW_COL_BUTTON_FOCUS,
    HW_COL_BUTTON_BORDER,
    HW_COL_BUTTON_BORDER_FOCUS,
    HW_COL_BUTTON_DISABLED,
    HW_COL_FIELD,
    HW_COL_FIELD_BORDER,
    HW_COL_CARET,
    HW_COL_SCROLL_TRACK,
    HW_COL_SCROLL_THUMB,
    HW_COL_TOOLTIP,
    HW_COL_TOOLTIP_BORDER,
    HW_COL_CHART_GRID,
    HW_COL_SERIES_1,            /* chart lines (host_chart.h) */
    HW_COL_SERIES_2,
    HW_COL_SERIES_3,
    HW_COL_SERIES_4,
    HW_COL_SERIES_5,
    HW_COL_SERIES_6,
    HW_COL_SERIES_7,
    HW_COL_SERIES_8,
    HW_COL_COUNT
} HwColor;

/* Everything about the look that a player can choose.  Pages take colors from
 * hw_color(), sizes from HwView and draw with the widgets below, so they follow
 * the theme without code of their own. */
typedef struct HwTheme {
    uint32_t color[HW_COL_COUNT];
    int large_text;             /* see hw_view_for_theme() */
    int strong_focus;           /* mark focus by shape too, not only by color */
} HwTheme;

const HwTheme *hw_theme_default(void);
/* One of the four built-in themes; the pointer never changes. */
const HwTheme *hw_theme(int high_contrast, int large_text);

/* ---- view and drawing context ------------------------------------------- */

typedef struct HwView {
    int w, h;                   /* logical size */
    int scale;                  /* client px per logical px, >= 1 */
} HwView;

/* Largest integer scale that still leaves a 640x350 logical canvas (minimum
 * 1).  forced > 0 overrides it, limited so 320x200 logical px remain. */
int hw_auto_scale(int client_w, int client_h, int forced);
HwView hw_view_for_client(int client_w, int client_h, int forced_scale);
/* The smallest view a page must lay out without cutting anything off.  Large text
 * uses the largest scale that leaves this much, at least twice the normal one from
 * a 640x350 client on. */
#define HW_VIEW_MIN_W 320
#define HW_VIEW_MIN_H 175
HwView hw_view_for_theme(const HwTheme *theme, int client_w, int client_h);

/* What a page shows, for speech (host_speech.h).  The widgets below report
 * themselves while HwCtx.say is set, which costs a page nothing to write. */
typedef enum HwSayKind {
    HW_SAY_PANEL = 0,           /* what follows covers what came before */
    HW_SAY_TEXT,
    HW_SAY_ROW,                 /* the texts inside r belong to it */
    HW_SAY_BUTTON,
    HW_SAY_TAB,                 /* the active one */
    HW_SAY_FIELD,
    HW_SAY_DETAIL,              /* more about the last row: hw_say() */
    HW_SAY_FOCUS                /* the keyboard is in a part without a widget */
} HwSayKind;

typedef struct HwSay {
    void (*add)(void *user, HwSayKind kind, HwRect r, const char *text, unsigned flags);
    void *user;
} HwSay;

#define HW_CLIP_DEPTH 16

/* What a page draws, reported for layout tests (tools/host_tests/layout_audit.h)
 * just before it is drawn. */
typedef enum HwAuditKind {
    HW_AUDIT_TEXT = 0,          /* one line; cut = columns left out at the end */
    HW_AUDIT_PANEL,             /* covers what was drawn there before */
    HW_AUDIT_PAGE,              /* dims it all: a modal page starts */
    HW_AUDIT_SCROLL,            /* scrolls now; cut = 1: sideways */
    HW_AUDIT_FOCUS              /* the focused or selected widget */
} HwAuditKind;
struct HwCtx;
typedef struct HwAudit {
    void *user;
    void (*event)(void *user, const struct HwCtx *c, HwAuditKind kind, HwRect r,
                  const char *text, int bytes, int cut, uint32_t argb);
} HwAudit;

typedef struct HwCtx {
    HwSurface *surface;
    const HwTheme *theme;
    HwView view;
    HwRect clip;                /* logical px */
    HwRect clip_stack[HW_CLIP_DEPTH];
    int clip_n;
    const HwSay *say;           /* NULL unless the page is being read */
    const HwAudit *audit;       /* NULL outside tests */
} HwCtx;

void hw_ctx_init(HwCtx *c, HwSurface *s, const HwTheme *theme, HwView view);
/* Intersect the clip region; every push needs a pop. */
void hw_clip_push(HwCtx *c, HwRect r);
void hw_clip_pop(HwCtx *c);

/* Tell speech something that is only drawn, such as a ticked box: HW_SAY_DETAIL
 * or HW_SAY_FOCUS.  HW_SAY_TEXT is for a text that the page draws line by line, with
 * c->say NULL meanwhile.  Pass the text through host_text() first. */
void hw_say(HwCtx *c, HwSayKind kind, const char *text);

uint32_t hw_color(const HwCtx *c, HwColor id);
void hw_fill(HwCtx *c, HwRect r, uint32_t argb);
void hw_frame(HwCtx *c, HwRect r, uint32_t argb);
/* Wash over the whole surface, including pixels right/below the last full
 * logical pixel. */
void hw_dim(HwCtx *c);

/* ---- text --------------------------------------------------------------- */

/* Fixed 8 px wide BIOS fonts; the value is the glyph height. */
typedef enum HwFont { HW_FONT_8 = 8, HW_FONT_14 = 14, HW_FONT_16 = 16 } HwFont;
#define HW_FONT_W 8

/* Tallest font that fits a row of h logical px. */
HwFont hw_font_for_height(int h);

/* Decode one code point and advance *s.  Returns 0 at the terminator (without
 * advancing) and U+FFFD, advancing one byte, for malformed input. */
uint32_t hw_utf8_next(const char **s);
/* Append cp; returns bytes written, 0 if it does not fit or is invalid. */
int hw_utf8_encode(uint32_t cp, char *out, size_t cap);
/* CP437 (guest text) to UTF-8.  Always terminates; returns bytes written. */
size_t hw_cp437_to_utf8(const char *cp437, char *out, size_t cap);

/* Glyph index 0..255 in the CP437 BIOS fonts, or one of these. */
#define HW_GLYPH_MISSING  (-1)  /* drawn as a box */
#define HW_GLYPH_NONE     (-2)  /* zero width: combining marks, joiners */
#define HW_GLYPH_ELLIPSIS (-3)
int hw_glyph_index(uint32_t cp);

int hw_text_cols(const char *utf8);     /* up to the terminator */
/* text, or shorter if it does not fit; translations differ in length. */
const char *hw_text_pick(const char *text, const char *shorter, int cols);

/* One wrapped line: a byte range of the source text. */
typedef struct HwLine { const char *start; size_t bytes; int cols; } HwLine;
/* Greedy word wrap.  Breaks at spaces and '\n', splits words longer than
 * max_cols.  Returns 0 when the text is exhausted. */
int hw_text_next_line(const char **cursor, int max_cols, HwLine *out);
int hw_text_wrap_count(const char *utf8, int max_cols);

/* Single line, truncated with an ellipsis after max_cols (< 0 = no limit).
 * Returns the columns drawn. */
int hw_text(HwCtx *c, int x, int y, HwFont font, const char *utf8,
            int max_cols, uint32_t argb);
/* Wrapped text inside r; line_gap logical px between lines.  Returns the full
 * wrapped height, even when r is shorter. */
int hw_text_box(HwCtx *c, HwRect r, HwFont font, const char *utf8,
                int line_gap, uint32_t argb);
/* The lines that fit whole in r, at least one; the last one ends in an ellipsis
 * if there is more.  For messages and hints. */
void hw_text_lines(HwCtx *c, HwRect r, HwFont font, const char *utf8,
                   int line_gap, uint32_t argb);

/* ---- widget state flags ------------------------------------------------- */

#define HW_FOCUSED  0x01u
#define HW_HOVERED  0x02u
#define HW_DISABLED 0x04u
#define HW_SELECTED 0x08u
#define HW_INACTIVE 0x10u       /* selected, but another widget has the focus */

/* ---- focus order and hit-testing ---------------------------------------- */

/* Pages add their interactive widgets in tab order, from the same layout code
 * that render uses, then ask for hits and focus moves. */
typedef struct HwItem { int id; HwRect rect; unsigned flags; } HwItem;
typedef struct HwItems { HwItem *items; int n, cap; } HwItems;

void hw_items_init(HwItems *it, HwItem *storage, int cap);
/* Returns 0, or -1 when full.  Pass HW_DISABLED to skip focus and hits. */
int hw_items_add(HwItems *it, int id, HwRect rect, unsigned flags);
/* Topmost (last added) enabled item at x,y; -1 if none. */
int hw_items_hit(const HwItems *it, int x, int y);
/* Next enabled id after focus in direction dir (+1/-1), wrapping.  An unknown
 * focus gives the first/last enabled item.  -1 if nothing is enabled. */
int hw_items_focus_step(const HwItems *it, int focus, int dir);
/* For a page with one list or text (*focus == -1) and n buttons after it: Tab goes
 * around, Left and Right move between the buttons.  Returns 1 if consumed. */
int hw_focus_key(int *focus, int n, HostUiKey key);
/* Mark a focused area that is no widget, such as a picture or a text, with a ring
 * just inside r.  argb 0: no ring of its own unless the theme asks for one. */
void hw_focus_ring(HwCtx *c, HwRect r, uint32_t argb);

/* ---- widgets ------------------------------------------------------------ */

void hw_panel(HwCtx *c, HwRect r);
void hw_button(HwCtx *c, HwRect r, const char *label, unsigned flags);
/* Split row into n buttons of the same width, or if a label does not fit, into
 * widths that follow the labels.  A label may be NULL. */
void hw_button_row(HwRect row, int gap, const char *const *labels, int n,
                   HwRect *out);
/* Bubble near anchor (below, else above), kept inside the view. */
void hw_tooltip(HwCtx *c, HwRect anchor, const char *utf8, int max_cols);
HwRect hw_tooltip_rect(HwView view, HwRect anchor, const char *utf8,
                       int max_cols);

/* Vertical scroll region. */
typedef struct HwScroll {
    int offset;                 /* logical px scrolled off the top */
    int content;                /* content height */
    int view;                   /* visible height */
    int dragging;               /* thumb held */
    int grab;                   /* pointer offset inside the thumb */
} HwScroll;

#define HW_SCROLLBAR_W 8

void hw_scroll_set(HwScroll *s, int content, int view);
void hw_scroll_to(HwScroll *s, int offset);
void hw_scroll_show(HwScroll *s, int y, int h);
int hw_scroll_needed(const HwScroll *s);
HwRect hw_scroll_thumb(const HwScroll *s, HwRect track);
void hw_scroll_draw(HwCtx *c, const HwScroll *s, HwRect track);
/* Thumb drag, track paging and wheel over area.  Returns 1 if consumed. */
int hw_scroll_mouse(HwScroll *s, HwRect area, HwRect track, const HwMouse *m,
                    int wheel_step);
int hw_scroll_key(HwScroll *s, HostUiKey key, int line);

/* Uniform-height rows inside a scroll region. */
typedef struct HwList {
    HwRect rect;
    int count, row_h;
    HwScroll scroll;            /* persists between layouts */
} HwList;

void hw_list_layout(HwList *l, HwRect rect, int count, int row_h);
/* The same, and shows the selected row when the size of the list changed. */
void hw_list_layout_at(HwList *l, HwRect rect, int count, int row_h, int selected);
/* Unclipped rect of a row (without the 1 px gap or the scrollbar).  Returns 1
 * when any part is visible. */
int hw_list_row(const HwList *l, int row, HwRect *out);
int hw_list_hit(const HwList *l, int x, int y);
void hw_list_show(HwList *l, int row);
/* Up/Down wrap; Home/End/PageUp/PageDown clamp.  Returns 1 if consumed. */
int hw_list_key(HwList *l, int *selected, HostUiKey key);
int hw_list_mouse(HwList *l, const HwMouse *m);
/* Row background for flags (selected/hovered), and the scrollbar. */
void hw_list_draw_row(HwCtx *c, HwRect row, unsigned flags);
void hw_list_draw_scrollbar(HwCtx *c, const HwList *l);

/* Tab strip; widths follow the labels. */
#define HW_TAB_H 20
HwRect hw_tab_rect(HwRect strip, const char *const *labels, int count, int i);
int hw_tabs_hit(HwRect strip, const char *const *labels, int count,
                int x, int y);
int hw_tabs_step(int active, int count, int dir);
void hw_tabs_draw(HwCtx *c, HwRect strip, const char *const *labels, int count,
                  int active, int hover, unsigned flags);

/* What the last edit could not do, for inline feedback; host_text.h has the
 * messages. */
typedef enum HwFieldNote {
    HW_FIELD_NOTE_NONE = 0,
    HW_FIELD_NOTE_REJECTED,     /* unsupported characters were left out */
    HW_FIELD_NOTE_FULL,         /* the rest did not fit */
    HW_FIELD_NOTE_CLIP_EMPTY,
    HW_FIELD_NOTE_CLIP_FAILED
} HwFieldNote;

/* Single-line UTF-8 editor over caller storage.  Typed and pasted text go
 * through the same filter and length limit. */
typedef struct HwTextField {
    char *buf;
    size_t cap;
    size_t len;                 /* bytes */
    size_t cursor;              /* byte offset on a code point boundary */
    size_t anchor;              /* other end of the selection, or == cursor */
    int first_col;              /* horizontal scroll */
    int ascii_only;
    int dragging;               /* mouse selection in progress */
    HwFieldNote note;
} HwTextField;

void hw_field_init(HwTextField *f, char *buf, size_t cap, int ascii_only);
/* Printable code points only.  Returns 1 if the text changed. */
int hw_field_char(HwTextField *f, uint32_t cp);
/* Replace the selection with as much of text as is allowed and fits.  text
 * needs a terminator at text[len] and must not overlap the field.  Returns 1
 * if the text changed; otherwise the selection is kept. */
int hw_field_insert(HwTextField *f, const char *text, size_t len);
/* Editing keys and shortcuts: Ctrl+A/C/X/V, Ctrl+Insert, Shift+Insert,
 * Shift+Delete, and Shift with a movement key to select.  clip may be NULL.
 * Returns 1 if consumed. */
int hw_field_key(HwTextField *f, HostUiKey key, unsigned mods,
                 const HostClipboard *clip);
/* Click to place the caret, drag to select.  r is the rect given to
 * hw_field_draw().  Returns 1 if consumed. */
int hw_field_mouse(HwTextField *f, HwRect r, const HwMouse *m);
/* Selected byte range; returns 0 when nothing is selected. */
int hw_field_selection(const HwTextField *f, size_t *start, size_t *end);
void hw_field_draw(HwCtx *c, HwRect r, HwTextField *f, unsigned flags);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_WIDGETS_H */
