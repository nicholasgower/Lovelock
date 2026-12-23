/*
 * host_speech.h - reading overlay pages and messages aloud (issue #60).  See
 * docs/SPEECH.md.
 *
 * Nothing here makes a sound or knows the game: it finds out what changed on the
 * open page and hands short texts to a SpeechOut.  Pages need no code for it,
 * because the shared widgets describe themselves (HwSay in host_widgets.h).
 *
 *   - What the player just caused, such as a new focus, replaces everything that
 *     was not spoken yet and interrupts what is being spoken.
 *   - A message that came by itself waits for its turn.
 *   - The same text is not repeated, and a value that keeps changing by itself is
 *     read twice and then left alone until the next key press.
 *
 * Main thread only.
 */
#ifndef LOVELOCK_HOST_SPEECH_H
#define LOVELOCK_HOST_SPEECH_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_SPEECH_MAX 2000    /* bytes of one text, with its NUL */

/* Where texts go.  No function may wait for anything. */
typedef struct SpeechOut {
    /* Speak UTF-8 text (copied); interrupt drops what is being spoken. */
    void (*say)(void *user, const char *text, int interrupt);
    int (*busy)(void *user);        /* still speaking */
    void (*silence)(void *user);    /* stop at once */
    void *user;
} SpeechOut;

/* Start or stop.  out is copied; NULL is off, which silences the old one and
 * forgets everything waiting.  Turning it on reads the open page. */
void host_speech_set_output(const SpeechOut *out);
int host_speech_on(void);

/* Every UI poll.  pages may be NULL.  Does nothing while speech is off. */
void host_speech_poll(HostPages *pages, unsigned long now_ms);

/* Say a message that has no other place.  Status lines (host_osd.h) come by
 * themselves. */
void host_speech_message(const char *text);

/* Read the whole open page again, or say that the game itself cannot be read. */
void host_speech_read_all(HostPages *pages);

/* Read this HUD page's texts when they change.  id must stay valid.  Modal pages
 * need no call; other HUD pages are silent, because most follow the pointer. */
void host_speech_add_hud(const char *id);

/* For tests: does the open modal page say what it is and what has the focus?
 * Returns 1, or 0 with the reason.  The same check runs on every page that opens
 * while speech is on and writes a [SPEECH] line to the log. */
int host_speech_check(HostPages *pages, char *why, size_t n);

/* Forget everything, HUD pages too, and turn it off. */
void host_speech_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_SPEECH_H */
