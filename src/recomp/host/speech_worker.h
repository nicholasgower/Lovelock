/*
 * speech_worker.h - a thread that owns a speech engine (issue #60).
 *
 * Engines can take seconds to start, and can hang.  Every call to one is made on
 * the worker's thread, and the caller only ever copies a text under a lock that is
 * never held during such a call.  See docs/SPEECH.md.
 */
#ifndef LOVELOCK_SPEECH_WORKER_H
#define LOVELOCK_SPEECH_WORKER_H

#include "host_speech.h"

/* Why there is no speech.  A code, not a text: host_text() belongs to the main
 * thread.  speech_out.c has the texts. */
typedef enum SpeechTrouble {
    SPEECH_FINE = 0,
    SPEECH_NO_VOICE,            /* Windows has none */
    SPEECH_NETWORK,             /* the service is set to use the network */
    SPEECH_NOT_INSTALLED,
    SPEECH_NO_START,
    SPEECH_STOPPED              /* it worked before */
} SpeechTrouble;

/* All functions run on the worker's thread and may block. */
typedef struct SpeechEngine {
    const char *name;
    /* Returns the engine's state, or NULL and why. */
    void *(*open)(SpeechTrouble *why);
    /* Start speaking UTF-8 text, dropping what is being spoken.  rate is -10 to
     * 10.  Returns 0 if the engine is lost. */
    int (*say)(void *state, const char *text, int rate);
    int (*busy)(void *state);
    void (*cancel)(void *state);
    void (*close)(void *state);
} SpeechEngine;

typedef struct SpeechWorker SpeechWorker;

/* Returns NULL if there are no threads.  engine must stay valid. */
SpeechWorker *speech_worker_start(const SpeechEngine *engine);
/* For host_speech_set_output(). */
SpeechOut speech_worker_out(SpeechWorker *w);
void speech_worker_rate(SpeechWorker *w, int rate);
/* Why the engine does not work, or SPEECH_FINE. */
SpeechTrouble speech_worker_failed(SpeechWorker *w);
/* Silence and end it.  Waits up to wait_ms; a thread that hangs is left behind
 * with its memory.  Returns 1 if it ended. */
int speech_worker_stop(SpeechWorker *w, unsigned wait_ms);

#endif /* LOVELOCK_SPEECH_WORKER_H */
