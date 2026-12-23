/*
 * guide_panel.h - the small panel that guide features show over the running game
 * (issue #22).
 *
 * There is one panel.  Each feature adds a source; the last added that has
 * something to show gets it.  It is a HUD page: keys always go to the game, and
 * so do clicks outside the panel.  It steps aside while the game shows a menu or
 * a dialog, and the player can move it to another corner.
 */
#ifndef LOVELOCK_GUIDE_PANEL_H
#define LOVELOCK_GUIDE_PANEL_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GUIDE_PANEL_PAGE "guide-panel"
#define GUIDE_PANEL_LINES 10
#define GUIDE_PANEL_BUTTONS 2
#define GUIDE_PANEL_SOURCES 4

typedef enum GuideMark {
    GUIDE_MARK_NONE = 0,
    GUIDE_MARK_OPEN,            /* still to do */
    GUIDE_MARK_NOW,             /* the one to do next */
    GUIDE_MARK_DONE
} GuideMark;

/* Strings must stay valid until the next guide_panel_refresh(). */
typedef struct GuideContent {
    const char *title;
    struct { const char *text; GuideMark mark; } line[GUIDE_PANEL_LINES];
    int lines;
    const char *body;           /* wrapped below the lines, or NULL */
    const char *button[GUIDE_PANEL_BUTTONS];    /* labels; NULL = none */
} GuideContent;

typedef struct GuideSource {
    /* Fill *out, which is zeroed.  Returns 0 when there is nothing to show. */
    int (*content)(void *user, GuideContent *out);
    /* A click on button[i].  Runs inside the input pump: never call the game. */
    void (*press)(void *user, int i);
    void *user;
} GuideSource;

int guide_panel_init(HostPages *pages);
/* The last added comes first.  The source is copied.  Returns 0 or -1. */
int guide_panel_add(const GuideSource *source);
/* Call when a source has something else to show. */
void guide_panel_refresh(void);
/* Hide the panel while the game shows a menu or dialog. */
void guide_panel_set_covered(int covered);
/* Nonzero while a source has something to show, covered or not. */
int guide_panel_wanted(void);

/* For tests: client px; 0 if not on screen.  Button GUIDE_PANEL_BUTTONS moves
 * the panel to the next corner. */
int guide_panel_rect(HwRect *out);
int guide_panel_button_rect(int i, HwRect *out);
int guide_panel_whole(void);    /* no line and none of the body is left out */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUIDE_PANEL_H */
