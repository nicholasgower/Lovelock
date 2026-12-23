/*
 * speech_engine.h - the speech engines of the system, opened at run time: SAPI on
 * Windows and speech-dispatcher on Linux.  Both work without a network.
 *
 * Only speech_out.c may use speech_engine_system(): it decides whether this run
 * may make a sound.
 */
#ifndef LOVELOCK_SPEECH_ENGINE_H
#define LOVELOCK_SPEECH_ENGINE_H

#include "speech_worker.h"

/* NULL if Lovelock knows none for this system. */
const SpeechEngine *speech_engine_system(void);

#if defined(__linux__)
/* For tests: load this file instead of libspeechd. */
void speech_engine_library(const char *path);
#endif

#endif /* LOVELOCK_SPEECH_ENGINE_H */
