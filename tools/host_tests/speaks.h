/*
 * speaks.h - SPEAKS(): does an open page read out something useful, in every look?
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

/* The voice is turned on now and says want, whose parts are separated by '|' and come
 * in this order.  Also for a panel that host_speech_add_hud() names. */
static void speaks_text(HostPages *pages, const char *id, const char *want,
                       const char *look, const char *file, int line)
{
    static const SpeechOut out = { speaks_say, speaks_busy, speaks_silence, NULL };
    char part[200], msg[600];
    g_spoken[0] = 0;
    host_speech_set_output(&out);
    host_speech_poll(pages, 1);
    host_speech_set_output(NULL);
    const char *at = g_spoken;
    while (*want) {
        size_t n = strcspn(want, "|");
        snprintf(part, sizeof part, "%.*s", (int)n, want);
        const char *found = at ? strstr(at, part) : NULL;
        snprintf(msg, sizeof msg, "%s, %s: '%s' is not in '%.200s'", id, look, part,
                 g_spoken);
        ht_check(found != NULL, msg, file, line);
        at = found ? found + strlen(part) : NULL;
        want += n + (want[n] == '|');
    }
}

static void speaks_one(HostPages *pages, const char *id, const char *want,
                       const char *look, const char *file, int line)
{
    char why[80], msg[600];
    snprintf(msg, sizeof msg, "%s, %s: cannot be read: %s", id, look,
             host_speech_check(pages, why, sizeof why) ? "" : why);
    ht_check(!why[0], msg, file, line);
    speaks_text(pages, id, want, look, file, line);
}

/* The page id is open and on top.  What is read when it opens contains want: whole
 * in the normal look, and up to an optional "||" in the smaller views of large
 * text and small windows, where pages leave some hints out. */
static void speaks(HostPages *pages, const char *id, const char *want,
                   const char *file, int line)
{
    static const struct { const char *look; int high, large, w, h; } c[] = {
        { "small", 0, 0, 320, 200 }, { "large", 0, 1, 640, 350 },
        { "high contrast", 1, 0, 640, 350 }, { "large high contrast", 1, 1, 640, 350 },
    };
    const HwTheme *theme = pages->theme;
    int w = pages->client_w, h = pages->client_h;
    char always[300], all[800];
    const char *more = strstr(want, "||");
    snprintf(always, sizeof always, "%.*s", more ? (int)(more - want) : 299, want);
    snprintf(all, sizeof all, "%s%s", always, more ? more + 1 : "");
    ht_check(host_pages_is_top(pages, id), "the page is not on top", file, line);
    speaks_one(pages, id, all, "as it is", file, line);
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        host_pages_set_theme(pages, hw_theme(c[i].high, c[i].large));
        host_pages_set_client(pages, c[i].w, c[i].h);
        speaks_one(pages, id, always, c[i].look, file, line);
    }
    host_pages_set_theme(pages, theme);
    host_pages_set_client(pages, w, h);
}

#define SPEAKS(pages, id, want) speaks(pages, id, want, __FILE__, __LINE__)

#endif /* LOVELOCK_SPEAKS_H */
