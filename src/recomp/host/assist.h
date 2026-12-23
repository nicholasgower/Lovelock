/*
 * assist.h - which assists the player has switched on (issue #57).  See
 * docs/ASSISTS.md.
 *
 * Assists change the game's rules for the planet being played.  They live here, in
 * host memory, and nowhere else: not in saves, not in the prefs file.  Another
 * planet, new or loaded, starts without them.
 *
 * This file only remembers them; guest_assist.c carries them out.  Main thread
 * only.  Nothing here touches the guest, so every call is safe anywhere.
 */
#ifndef LOVELOCK_ASSIST_H
#define LOVELOCK_ASSIST_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum AssistId {
    ASSIST_DISASTERS = 0,       /* ASSIST_DISASTERS_* */
    ASSIST_ENERGY,              /* 0 or 1 */
    ASSIST_COUNT
} AssistId;

/* 0 is always the game's own rule. */
enum {
    ASSIST_DISASTERS_NORMAL = 0,
    ASSIST_DISASTERS_FEWER,
    ASSIST_DISASTERS_OFF
};

/* Nonzero while any assist is on.  This is the call for pages that only want to
 * say so, such as a scenario's result. */
int assist_active(void);

int assist_get(AssistId id);
/* Number of values, 0..n-1. */
int assist_values(AssistId id);
/* Out of range values are ignored. */
void assist_set(AssistId id, int value);
void assist_all_off(void);

/* Another planet begins: all off, and remember whether that ended anything. */
void assist_new_planet(void);
/* 1 once after assist_new_planet() ended an assist. */
int assist_take_ended(void);

/* Translated names.  The summary lists what is on, such as "No disasters, Free
 * energy"; empty when nothing is.  Returns out. */
const char *assist_label(AssistId id);
const char *assist_value_name(AssistId id, int value);
const char *assist_summary(char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_ASSIST_H */
