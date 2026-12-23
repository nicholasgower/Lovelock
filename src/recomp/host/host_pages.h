/*
 * host_pages.h - registry, input routing and compositing order for host
 * overlay pages (issue #40).  See docs/OVERLAY.md, "Building an overlay page".
 *
 * Each overlay lives in its own file, describes itself with a HostPageDef and
 * is registered once at startup.
 *
 *   Modal pages form a stack.  The top one is drawn over a dimmed game and
 *   receives every key, character and mouse event; the guest sees none.
 *   HUD pages are drawn without dimming, below any modal page.  They see input
 *   only while no modal page is open, topmost first, and whatever they do not
 *   handle goes on to the guest.
 */
#ifndef LOVELOCK_HOST_PAGES_H
#define LOVELOCK_HOST_PAGES_H

#include "host_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum HostPageLayer {
    HOST_PAGE_MODAL = 0,
    HOST_PAGE_HUD
} HostPageLayer;

/* All callbacks are optional.  Coordinates are logical px of the given view.
 * Input callbacks return HOST_UI_EVENT_*; HOST_UI_EVENT_IGNORED means "not
 * mine".  An ignored Escape or F9 closes a modal page. */
typedef struct HostPageDef {
    const char *id;             /* unique, e.g. "settings" */
    HostPageLayer layer;
    void (*open)(void *user);
    void (*close)(void *user);
    void (*render)(void *user, HwCtx *ctx);
    int (*key)(void *user, HostUiKey key, unsigned mods, HwView view);
    int (*chr)(void *user, uint32_t cp);
    int (*mouse)(void *user, const HwMouse *m, HwView view);
} HostPageDef;

typedef struct HostPagesHost {
    void *user;
    /* First modal page opened (1) / last one closed (0).  The host releases
     * held guest input and swaps the pointer here. */
    void (*capture)(void *user, int on);
} HostPagesHost;

#define HOST_PAGES_MAX 32

typedef struct HostPages {
    HostPagesHost host;
    struct { const HostPageDef *def; void *user; } page[HOST_PAGES_MAX];
    int count;
    int stack[HOST_PAGES_MAX];  /* open pages, bottom to top (both layers) */
    int stack_n;
    const HwTheme *theme;
    int undimmed;               /* set by the page on top to show the game as it is */
    int client_w, client_h;
    int forced_scale;           /* 0 = automatic */
    int hud_grab[2];            /* page index + 1 owning a held button */
    int last_x, last_y;         /* last modal pointer position, client px */
    unsigned held;              /* bit n: button n went down on a page */
    int held_x, held_y;         /* last pointer position, client px */
    unsigned long now_ms;       /* host_pages_tick(); 0 = no clock */
    unsigned long question_ms;
    int question;               /* one opened at question_ms */
    int dirty;
    unsigned long frame;        /* bumps on every redraw */
    unsigned long inputs;       /* bumps on every key, character and mouse event */
    const HwAudit *audit;       /* layout tests; NULL otherwise */
} HostPages;

void host_pages_init(HostPages *p, const HostPagesHost *host);
/* def and its strings must outlive the registry.  Returns 0, or -1 for a
 * missing/duplicate id or a full registry. */
int host_pages_register(HostPages *p, const HostPageDef *def, void *user);

/* Opening an open page, or closing a closed one, does nothing and returns
 * HOST_UI_EVENT_HANDLED.  Unknown ids return HOST_UI_EVENT_IGNORED. */
int host_pages_open(HostPages *p, const char *id);
int host_pages_close(HostPages *p, const char *id);
/* Close every modal page, topmost first; HUD pages stay. */
int host_pages_close_all(HostPages *p);
int host_pages_has(const HostPages *p, const char *id);     /* registered */
int host_pages_is_open(const HostPages *p, const char *id);
int host_pages_modal_open(const HostPages *p);
/* The open modal page that gets the input, i.e. no other modal covers it. */
int host_pages_is_top(const HostPages *p, const char *id);
int host_pages_visible(const HostPages *p);

/* Overlay size in client px, and the resulting logical view. */
void host_pages_set_client(HostPages *p, int w, int h);
HwView host_pages_view(const HostPages *p);
void host_pages_set_scale(HostPages *p, int forced);        /* 0 = auto */
/* Colors and text size of every page; NULL = the default look. */
void host_pages_set_theme(HostPages *p, const HwTheme *t);

/* Input.  Mouse positions are client px and become logical px for pages. */
/* Esc closes the top page and F9 every page, unless the top page returns HANDLED
 * for them, as an open question does.  A page that closes itself on F9 takes the
 * others with it. */
int host_pages_key(HostPages *p, HostUiKey key, unsigned mods); /* HOST_UI_MOD_* */
int host_pages_char(HostPages *p, uint32_t cp);
/* 0 for keys that activate or close something: a held key does that once. */
int host_pages_key_repeats(HostUiKey key);
int host_pages_mouse(HostPages *p, HwMouseType type, int client_x,
                     int client_y, int button, int wheel);

/* A question has just opened where the player clicked: ignore button presses for
 * HOST_PAGES_QUESTION_MS, so that a double-click does not answer it.  Every page
 * that asks something calls this when it does.  Without a clock nothing is
 * ignored. */
#define HOST_PAGES_QUESTION_MS 400ul
void host_pages_question(HostPages *p);
/* The time, from every UI poll. */
void host_pages_tick(HostPages *p, unsigned long now_ms);

/* Let go of buttons held on a page, where the pointer was last.  For backends
 * that lose the release: focus or mouse capture went elsewhere. */
void host_pages_release_buttons(HostPages *p);

/* Pages redraw after input, open/close and size changes.  A page that changes
 * on its own (animation, live data) must call this. */
void host_pages_invalidate(HostPages *p);
/* Draw now.  Sizes the surface to the client; returns 1 if anything is
 * visible, 0 when nothing is open (surface untouched) or on failure. */
int host_pages_render(HostPages *p, HwSurface *s);
/* Like render, but reuses the surface when nothing changed.  Compare p->frame
 * to know whether a backend copy must be refreshed. */
int host_pages_update(HostPages *p, HwSurface *s);

/* Let an open page describe itself to say without drawing anything.  id NULL is
 * the modal page that gets the input.  Returns the page's id, or NULL if it is
 * not open. */
const char *host_pages_read(HostPages *p, const char *id, const HwSay *say);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PAGES_H */
