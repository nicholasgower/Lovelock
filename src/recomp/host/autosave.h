/*
 * autosave.h - rolling autosaves (issue #30).  Off by default.  See
 * docs/AUTOSAVE.md.
 *
 * The game's own writer makes every autosave, through save_service.h, at a
 * moment when no menu, dialog or other save is in progress.  Each one is a new
 * file in SAVE_DIR_AUTOSAVES; the oldest of the same planet name goes once the
 * new one is safely on disk.  To list them, see save_archive.h.
 *
 * Main thread only.
 */
#ifndef LOVELOCK_AUTOSAVE_H
#define LOVELOCK_AUTOSAVE_H

#include "host_settings.h"

struct CPU;

/* Time triggers never save more often than this. */
#define AUTOSAVE_MIN_GAP_MS 60000ul

/* Take the settings at startup: values has HOST_UI_SET_COUNT entries.  Later
 * changes come through the host_apply_autosave*() callbacks. */
void autosave_start(const HostSettingValue *values);

/* Every UI poll: start an autosave that is due and finish the last one. */
void autosave_poll(struct CPU *cpu, unsigned long now_ms);

/* The player asked to close or restart: a waiting autosave must not be in the
 * way of that. */
void autosave_withdraw(unsigned long now_ms);

/* The game is about to end.  Call from every UI poll until it returns 1: then
 * the autosave for quitting is done, or is not wanted or not possible.  saved:
 * the planet was saved a moment ago.  Takes at most AUTOSAVE_LEAVE_MS plus the
 * time of one save. */
#define AUTOSAVE_LEAVE_MS 1500ul
int autosave_leave(struct CPU *cpu, int saved, unsigned long now_ms);

#endif /* LOVELOCK_AUTOSAVE_H */
