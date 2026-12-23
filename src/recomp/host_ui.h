/*
 * host_ui.h - host overlay root and the settings page (issues #4, #40, #41).
 *
 * HostUi owns the page registry (host/host_pages.h) that every overlay shares,
 * plus the settings page itself.  There are no SDL/Win32 dependencies: main.c
 * feeds normalized input, composites the overlay surface after scaling the
 * game, and does backend work through HostUiHost callbacks.  The same code is
 * exercised headlessly by tools/host_ui_test.py.
 *
 * With no overlay open nothing is drawn or logged.  F9, or a scripted test
 * event, opens the menu (host/page_hub.h), or this page if there is no menu.
 */
#ifndef SIMEARTH_HOST_UI_H
#define SIMEARTH_HOST_UI_H

#include <stddef.h>
#include <stdint.h>
#include "host/host_pages.h"
#include "host/host_settings.h"
#include "audio_mixer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef HwRect HostUiRect;

#define HOST_UI_PAGE_SETTINGS "settings"
#define HOST_UI_PAGE_SHORTCUTS "shortcuts"      /* host/page_shortcuts.h */
#define HOST_UI_PAGE_AUDIO "audio_output"       /* host/page_audio.h */

/* Row ids.  Settings use their HostUiSettingId; every tab lists its own
 * settings and then these actions, except that the two tones are only on the
 * Audio tab, above the others.  The shortcuts row is there only when its page
 * is registered. */
#define HOST_UI_ROW_RESET_TAB HOST_UI_SET_COUNT
#define HOST_UI_ROW_RESET_ALL (HOST_UI_SET_COUNT + 1)
#define HOST_UI_ROW_RESTART   (HOST_UI_SET_COUNT + 2)
#define HOST_UI_ROW_CLOSE     (HOST_UI_SET_COUNT + 3)
#define HOST_UI_ROW_TEST_TONE (HOST_UI_SET_COUNT + 4)
#define HOST_UI_ROW_SHORTCUTS (HOST_UI_SET_COUNT + 5)   /* Input tab only */
#define HOST_UI_ROW_SPEAKER_TONE (HOST_UI_SET_COUNT + 6)
#define HOST_UI_ROW_COUNT     (HOST_UI_SET_COUNT + 7)
/* HostUi.selected while the tab strip has the keyboard. */
#define HOST_UI_ROW_TABS      HOST_UI_ROW_COUNT

/* Confirmation button ids for host_ui_confirm_button_rect(). */
#define HOST_UI_CONFIRM_CANCEL 0
#define HOST_UI_CONFIRM_ACCEPT 1        /* Restart, or reset and save */
#define HOST_UI_CONFIRM_SESSION 2       /* reset without saving */

/* Text-edit button ids for host_ui_edit_button_rect(). */
#define HOST_UI_EDIT_OK     0
#define HOST_UI_EDIT_CANCEL 1

typedef struct HostUiHost {
    void *user;
    const char *prefs_path;     /* existing host prefs file to update */
    void (*opened)(void *user);
    void (*closed)(void *user);
    void (*log)(void *user, const char *line);
    /* The key that closes the overlay, for hints; "" if only Esc does.  NULL
     * means F9. */
    const char *(*close_key)(void *user, char *buf, size_t bufsz);
    /* Optional.  Nonzero if the host will ask about unsaved progress itself
     * after a restart request, so the page should not ask first. */
    int (*asks_restart)(void *user);
    /* Audio tab; both optional.  test_tone plays the PC speaker tone if
     * speaker is set; it returns 0 if nothing can play. */
    int (*test_tone)(void *user, int speaker);
    void (*meters)(void *user, AudioMeters *out);
    /* AUDIO_MUTE_* now in force; optional.  Invalidate the pages when it
     * changes. */
    unsigned (*mute_sources)(void *user);
} HostUiHost;

typedef struct HostUiSettingState {
    int i;                      /* enum index, bool 0/1, or integer value */
    char text[1024];            /* text settings (paths, enhancement list) */
    HostUiSource source;
    int pending_restart;
    int session;                /* not what a normal start would use */
} HostUiSettingState;

typedef struct HostUi {
    HostUiHost host;
    HostUiSettingState s[HOST_UI_SET_COUNT];
    int initialized;
    int mode;                   /* HostUiMode */
    int tab;                    /* HostSettingTab */
    int selected;               /* row id, or HOST_UI_ROW_TABS */
    int confirm_row;            /* action row being confirmed */
    int confirm_choice;         /* HOST_UI_CONFIRM_CANCEL/ACCEPT */
    int confirm_only;           /* host_ui_ask_restart(): no list behind it */
    int edit_setting;           /* setting being text-edited */
    char edit_buf[1024];
    size_t edit_len;            /* mirrors field.len */
    HwTextField field;          /* edits edit_buf */
    int hover_row, hover_button, hover_tab;     /* -1 = none */
    HwList list;                /* the tab's rows and their scroll position */
    HostPages pages;
    /* The volume without a device of its own, and the device that plays now ("" =
     * the system default).  s[HOST_UI_SET_VOLUME] is what is heard. */
    int main_volume;
    HostUiSource main_volume_source;
    char volume_device[400];
    int restart_requested;
    int safe_mode;              /* changes stay in this session */
    int safe_mode_done;         /* a reset was saved: Restart leaves it */
    char status[256];
    int status_is_error;
    AudioMeters meters;         /* as last drawn */
    int meters_live;            /* meters were showing at the last update */
    int clip_hold;              /* updates left to show clipping */
    int still;                  /* reduced motion: no meters */
    unsigned long status_seq;
} HostUi;

void host_ui_init(HostUi *ui, const HostUiHost *host);
/* Set an initial effective value/source from main.c's CLI/env/prefs merge. */
int host_ui_set_initial(HostUi *ui, HostUiSettingId id, const char *text,
                        HostUiSource source);
/* Call after the initial values when hs->safe_mode is set.  Until a reset is
 * confirmed with Save, nothing on the page writes the prefs file. */
void host_ui_set_safe_mode(HostUi *ui, const HostSettings *hs);
/* 1 once Restart game should start normally. */
int host_ui_safe_mode_done(const HostUi *ui);
int host_ui_is_open(const HostUi *ui);
int host_ui_restart_needed(const HostUi *ui);
int host_ui_take_restart_request(HostUi *ui);
/* Ask as Restart game does.  Cancel goes back to the page that was open. */
int host_ui_ask_restart(HostUi *ui);
int host_ui_setting_locked(const HostUi *ui, HostUiSettingId id);

/* Canonical persisted text (what gets written to host prefs), display text
 * (what the overlay row shows). */
const char *host_ui_setting_persist_text(const HostUi *ui, HostUiSettingId id,
                                         char *buf, size_t bufsz);
const char *host_ui_setting_value_text(const HostUi *ui, HostUiSettingId id,
                                       char *buf, size_t bufsz);

/* Change a setting from outside the settings page, e.g. with a shortcut: move
 * it by steps of its own size (a bool toggles, a choice cycles) exactly as
 * Left/Right on its row would.  That saves and applies it, keeps F9 in step and
 * refuses a setting fixed by CLI or env.  Works with the overlay closed.
 * Returns HOST_UI_EVENT_*, with CHANGED if the value moved; ui->status holds
 * the message, and is an error if ui->status_is_error. */
int host_ui_step_setting(HostUi *ui, HostUiSettingId id, int steps);

/* Save and apply the text of a list or path setting, as the row's text field
 * would.  Returns HOST_UI_EVENT_* and sets ui->status like the above. */
int host_ui_set_text(HostUi *ui, HostUiSettingId id, const char *text);
/* The output device that plays from now on, "" = the system default.  Uses its
 * remembered volume, or else the main one, unless the volume is fixed by CLI or
 * env.  Nothing is saved: that happens when the volume is changed. */
void host_ui_set_output_device(HostUi *ui, const char *device);
/* The Play test tone row, for another page; the message goes to ui->status. */
int host_ui_play_test_tone(HostUi *ui);
void host_ui_clear_message(HostUi *ui);

/* Registry shared by all overlays; other pages register here after
 * host_ui_init().  NULL before that. */
HostPages *host_ui_pages(HostUi *ui);

/* Input events return a HOST_UI_EVENT_* bitmask.  While any modal page is open
 * (host_ui_is_open) every event is reported handled so backends swallow it.
 * With only HUD pages open an IGNORED event belongs to the guest.
 * Mouse positions are client px: pixels of the overlay surface, which covers
 * the window client area (docs/OVERLAY.md, "Coordinate spaces"). */
int host_ui_key_event(HostUi *ui, HostUiKey key);
/* With the held modifiers (HOST_UI_MOD_*); text field shortcuts need them. */
int host_ui_key_event_mods(HostUi *ui, HostUiKey key, unsigned mods);
int host_ui_char_event(HostUi *ui, uint32_t cp);
int host_ui_mouse_move(HostUi *ui, int x, int y);
int host_ui_mouse_button(HostUi *ui, int x, int y, int button, int down);
int host_ui_mouse_wheel(HostUi *ui, int x, int y, int notches);
/* Read the level meters and redraw if they moved.  Call about 20 times a
 * second; does nothing unless the Audio tab is showing with no page on top. */
void host_ui_update_meters(HostUi *ui);
/* Reduced motion (issue #64): show no meters.  Call after host_ui_init(). */
void host_ui_set_still(HostUi *ui, int on);
void host_ui_set_client_size(HostUi *ui, int w, int h);

/* Client px rects of the drawn controls, for tests and scripted input.  Return
 * 0 for an unknown control, a row that is on another tab or scrolled out of
 * view, or a tab that is off the strip. */
int host_ui_tab_rect(const HostUi *ui, int tab, HostUiRect *out);
int host_ui_row_rect(const HostUi *ui, int row, HostUiRect *out);
/* For the open dialog; only reset dialogs have HOST_UI_CONFIRM_SESSION. */
int host_ui_confirm_button_rect(const HostUi *ui, int which, HostUiRect *out);
int host_ui_edit_button_rect(const HostUi *ui, int which, HostUiRect *out);

/* Composite the open pages over a top-down RGB24 client image and set the
 * client size to w x h.  Returns 1 when drawn; 0 leaves rgb untouched. */
int host_ui_render_rgb(HostUi *ui, uint8_t *rgb, int w, int h);

/* Headless test backend: drives the same state machine/renderer with synthetic
 * events and an in-memory RGB frame (no window/SDL/Win32 dependency). */
typedef struct HostUiHeadless {
    HostUi *ui;
    uint8_t *rgb;
    int w, h;
} HostUiHeadless;

void host_ui_headless_init(HostUiHeadless *hb, HostUi *ui,
                           uint8_t *rgb, int w, int h);
int host_ui_headless_frame(HostUiHeadless *hb, const uint8_t *game_rgb);
int host_ui_headless_key(HostUiHeadless *hb, HostUiKey key);
int host_ui_headless_char(HostUiHeadless *hb, uint32_t cp);
int host_ui_headless_mouse(HostUiHeadless *hb, int x, int y, int button, int down);

#ifdef __cplusplus
}
#endif

#endif /* SIMEARTH_HOST_UI_H */
