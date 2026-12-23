/*
 * page_profiles.h - ready-made shortcut profiles for players who use only a keyboard,
 * only a mouse or one hand (issue #63).  See docs/ACCESSIBILITY.md.
 *
 * A profile is an ordinary one from then on: host_actions.c saves, switches, resets
 * and deletes it.  Some also turn on settings, which stay when the player switches.
 */
#ifndef LOVELOCK_PAGE_PROFILES_H
#define LOVELOCK_PAGE_PROFILES_H

#include "../host_ui.h"
#include "host_actions.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_PROFILES "profiles"

enum { READY_PROFILE_SETTINGS = 2 };

typedef struct ReadyProfile {
    const char *name;           /* of the new profile */
    const char *key, *about;    /* host_text() key and English text */
    const HostShortcut *shortcut;
    int shortcuts;
    /* Turned on if off, that is 0.  value 0 ends the list. */
    struct { HostUiSettingId id; int value; } setting[READY_PROFILE_SETTINGS];
} ReadyProfile;

int ready_profile_count(void);
const ReadyProfile *ready_profile(int i);       /* NULL if out of range */

/* After host_ui_init().  Returns 0, or -1 if the registry is full. */
int profiles_page_register(HostUi *ui);

/* In Tab order. */
enum {
    PROFILES_LIST = 0,
    PROFILES_DETAIL,            /* only if its text needs scrolling */
    PROFILES_USE,
    PROFILES_CLOSE,
    PROFILES_AREAS
};

/* ---- for tests ---------------------------------------------------------- */

const char *profiles_page_message(void);
const char *profiles_page_detail(void);
/* Client px; 0 if not shown. */
int profiles_page_row_rect(int row, HwRect *out);
int profiles_page_button_rect(int area, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_PROFILES_H */
