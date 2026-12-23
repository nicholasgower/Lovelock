/*
 * speech_out.h - speech on or off, as the settings say (issue #60).
 *
 * Tests must never make a sound.  A run that is headless, scripted, has a time
 * limit or has no screen writes [SPEECH] lines to the log instead, and never
 * loads a speech engine.
 */
#ifndef LOVELOCK_SPEECH_OUT_H
#define LOVELOCK_SPEECH_OUT_H

#include "host_pages.h"

/* 1 if this run may use the real speech engine. */
int speech_out_allowed(void);

/* Follow the settings: on, and rate from -10 to 10. */
void speech_out_set(int on, int rate);

/* Every UI poll.  pages may be NULL. */
void speech_out_poll(HostPages *pages, unsigned long now_ms);

/* The program ends: be silent.  Waits a tenth of a second at most. */
void speech_out_end(void);

#endif /* LOVELOCK_SPEECH_OUT_H */
