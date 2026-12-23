/*
 * speaks.h - SPEAKS(): does an open page read out something useful?
 *
 * Every modal page needs one in its test; tools/host_ui_test.py checks that.
 * Link src/recomp/host/host_speech.c, host_osd.c and host_text.c.
 */
#ifndef LOVELOCK_SPEAKS_H
#define LOVELOCK_SPEAKS_H

#include "host_test.h"
#include "recomp/host/host_speech.h"

static char g_spoken[HOST_SPEECH_MAX];

static void speaks_say(void *user, const char *text, int interrupt)
{
    (void)user;
    (void)interrupt;
    snprintf(g_spoken, sizeof g_spoken, "%s", text);
}
static int speaks_busy(void *user) { (void)user; return 0; }
static void speaks_silence(void *user) { (void)user; }

/* The page id is open and on top; what is read when it opens contains each of the
 * '|'-separated parts of want in this order. */
static void speaks(HostPages *pages, const char *id, const char *want,
                   const char *file, int line)
{
    static const SpeechOut out = { speaks_say, speaks_busy, speaks_silence, NULL };
    char why[80], part[200], msg[520];
    g_spoken[0] = 0;
    ht_check(host_pages_is_top(pages, id), "the page is not on top", file, line);
    snprintf(msg, sizeof msg, "%s cannot be read: %s", id,
             host_speech_check(pages, why, sizeof why) ? "" : why);
    ht_check(!why[0], msg, file, line);
    host_speech_set_output(&out);
    host_speech_poll(pages, 1);
    host_speech_set_output(NULL);
    const char *at = g_spoken;
    while (*want) {
        size_t n = strcspn(want, "|");
        snprintf(part, sizeof part, "%.*s", (int)n, want);
        const char *found = at ? strstr(at, part) : NULL;
        snprintf(msg, sizeof msg, "%s: '%s' is not in '%.200s'", id, part, g_spoken);
        ht_check(found != NULL, msg, file, line);
        at = found ? found + strlen(part) : NULL;
        want += n + (want[n] == '|');
    }
}

#define SPEAKS(pages, id, want) speaks(pages, id, want, __FILE__, __LINE__)

#endif /* LOVELOCK_SPEAKS_H */
