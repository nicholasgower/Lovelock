/*
 * host_osd.h - one line of brief status text over the picture (issue #28).
 *
 * It is a HUD page (host_pages.h): drawn on the overlay surface after scaling,
 * so it is never in the guest frame, a screenshot or a save.  It takes no input.
 * A brief text covers a lasting one, which returns when the brief one expires.
 */
#ifndef LOVELOCK_HOST_OSD_H
#define LOVELOCK_HOST_OSD_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_OSD_PAGE "osd"
#define HOST_OSD_BRIEF_MS 1500ul
#define HOST_OSD_CALM_MS 4000ul
#define HOST_OSD_CALM_GAP_MS 30000ul

/* Returns 0, or -1 if the page cannot be registered. */
int host_osd_init(HostPages *pages);
/* Show UTF-8 text (copied) for ms, or until dropped or hidden when ms is 0.
 * Pass it through host_text() first. */
void host_osd_show(const char *text, unsigned long ms, unsigned long now_ms);
/* The same for a brief text that can wait.  Ask host_osd_busy() first. */
void host_osd_show_minor(const char *text, unsigned long ms, unsigned long now_ms);
/* 1 while a brief text from host_osd_show() has time left. */
int host_osd_busy(unsigned long now_ms);
/* A minor text about an event in the game.  Ask host_osd_event_waits() first. */
void host_osd_show_event(const char *text, unsigned long ms, unsigned long now_ms);
int host_osd_event_waits(unsigned long now_ms);
/* Reduced motion (issue #64): a brief text stays for at least HOST_OSD_CALM_MS, and
 * events start at least HOST_OSD_CALM_GAP_MS apart.  No other text waits for that.
 * Off at first. */
void host_osd_set_calm(int on);
void host_osd_hide(void);           /* both texts */
/* End the lasting text; a brief one covering it stays for its time. */
void host_osd_drop_lasting(void);
/* Hide expired text.  Cheap; call from the UI poll. */
void host_osd_poll(unsigned long now_ms);
/* The text on screen, or "". */
const char *host_osd_text(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_OSD_H */
