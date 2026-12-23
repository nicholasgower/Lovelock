/*
 * speech_out_test.c - the thread around a speech engine, with engines that work,
 * fail and hang, and the rule that automatic runs never reach a real one.  The
 * real engines are not linked, so this cannot make a sound.
 *
 * host-test-sources: src/recomp/host/speech_worker.c src/recomp/host/speech_out.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c
 */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/preboot.h"
#include "recomp/host/speech_engine.h"
#include "recomp/host/speech_out.h"
#include <time.h>
#ifdef _WIN32
#include <windows.h>
static void nap(unsigned ms) { Sleep(ms); }
static unsigned long now_ms(void) { return GetTickCount(); }
static void set_env(const char *n, const char *v) { _putenv_s(n, v ? v : ""); }
#else
static void nap(unsigned ms)
{
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}
static unsigned long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)t.tv_sec * 1000ul + (unsigned long)(t.tv_nsec / 1000000);
}
static void set_env(const char *n, const char *v)
{
    if (v) setenv(n, v, 1); else unsetenv(n);
}
#endif

/* ---- a fake engine; written by one thread, read by the other after a wait -- */

static volatile int e_opened, e_says, e_cancels, e_closed, e_speaking, e_rate;
static volatile int e_fail_open, e_hang_open, e_hang_say, e_lose;
static char e_text[HOST_SPEECH_MAX];

static void *e_open(char *err, size_t n)
{
    while (e_hang_open) nap(5);
    e_opened++;
    if (e_fail_open) { snprintf(err, n, "no voice"); return NULL; }
    return (void *)e_text;
}
static int e_say(void *s, const char *text, int rate)
{
    (void)s;
    while (e_hang_say) nap(5);
    if (e_lose) return 0;
    strcpy(e_text, text);
    e_rate = rate;
    e_speaking = 1;
    e_says++;
    return 1;
}
static int e_busy(void *s) { (void)s; return e_speaking; }
static void e_cancel(void *s) { (void)s; e_speaking = 0; e_cancels++; }
static void e_close(void *s) { (void)s; e_closed++; }
static const SpeechEngine g_engine = { "Fake", e_open, e_say, e_busy, e_cancel, e_close };

static int g_asked;             /* for the real engine */
const SpeechEngine *speech_engine_system(void) { g_asked++; return &g_engine; }

static int g_available = 1, g_scripted;
int preboot_available(void) { return g_available; }
int preboot_scripted(void) { return g_scripted; }

static void clear(void)
{
    e_opened = e_says = e_cancels = e_closed = e_speaking = 0;
    e_fail_open = e_hang_open = e_hang_say = e_lose = 0;
    e_text[0] = 0;
}

#define WAIT_FOR(cond) do { \
        for (int i_ = 0; i_ < 1000 && !(cond); i_++) nap(5); \
        CHECK(cond); \
    } while (0)

static void test_worker(void)
{
    char err[100];
    clear();
    SpeechWorker *w = speech_worker_start(&g_engine);
    CHECK(w != NULL);
    if (!w) return;
    SpeechOut o = speech_worker_out(w);
    speech_worker_rate(w, 4);
    o.say(o.user, "one", 1);
    CHECK(o.busy(o.user));
    WAIT_FOR(e_says == 1);
    CHECK(!strcmp(e_text, "one") && e_rate == 4 && o.busy(o.user));
    e_speaking = 0;
    WAIT_FOR(!o.busy(o.user));
    o.say(o.user, "two", 0);
    WAIT_FOR(e_says == 2);
    o.silence(o.user);
    WAIT_FOR(e_cancels == 1 && !o.busy(o.user));
    CHECK(!speech_worker_failed(w, err, sizeof err));
    CHECK(speech_worker_stop(w, 5000) && e_closed == 1);

    /* An engine that cannot start, and one that is lost later. */
    clear();
    e_fail_open = 1;
    w = speech_worker_start(&g_engine);
    WAIT_FOR(speech_worker_failed(w, err, sizeof err));
    CHECK(!strcmp(err, "no voice") && e_closed == 0);
    o = speech_worker_out(w);
    o.say(o.user, "x", 1);
    CHECK(!o.busy(o.user));
    CHECK(speech_worker_stop(w, 5000));
    clear();
    e_lose = 1;
    w = speech_worker_start(&g_engine);
    o = speech_worker_out(w);
    o.say(o.user, "x", 1);
    WAIT_FOR(speech_worker_failed(w, err, sizeof err));
    CHECK(!strcmp(err, "Fake stopped working"));
    CHECK(speech_worker_stop(w, 5000));
}

/* Nothing on this side waits for an engine that hangs, at any point. */
static void test_hang(void)
{
    for (int at = 0; at < 2; at++) {
        clear();
        if (at) e_hang_say = 1; else e_hang_open = 1;
        SpeechWorker *w = speech_worker_start(&g_engine);
        SpeechOut o = speech_worker_out(w);
        unsigned long t = now_ms(), longest = 0;
        for (int i = 0; i < 200; i++) {
            char s[20];
            unsigned long before = now_ms();
            snprintf(s, sizeof s, "text %d", i);
            o.say(o.user, s, 1);
            CHECK(o.busy(o.user));
            if (i % 50 == 49) o.silence(o.user);
            unsigned long took = now_ms() - before;
            if (took > longest) longest = took;
            if (i % 20 == 0) nap(2);
        }
        CHECKF(now_ms() - t < 3000 && longest < 500, "200 texts took %lu ms, one %lu",
               now_ms() - t, longest);
        o.say(o.user, "last", 1);
        t = now_ms();
        CHECK(!speech_worker_stop(w, 100));
        CHECKF(now_ms() - t < 2500, "stopping took %lu ms", now_ms() - t);
        e_hang_say = e_hang_open = 0;       /* it comes back and ends quietly */
        WAIT_FOR(e_closed == 1);
        CHECK(strcmp(e_text, "last") != 0);
    }
}

static void quiet_env(void)
{
    set_env("SIMEARTH_HEADLESS", NULL);
    set_env("SIMEARTH_UI_SCRIPT", NULL);
    g_available = 1;
    g_scripted = 0;
}

static void test_gate(void)
{
    static HostPages p;
    host_pages_init(&p, NULL);
    CHECK(host_osd_init(&p) == 0);
    clear();
    g_asked = 0;
    for (int i = 0; i < 4; i++) {
        quiet_env();
        if (i == 0) set_env("SIMEARTH_HEADLESS", "1");
        if (i == 1) set_env("SIMEARTH_UI_SCRIPT", "0:key:F9");
        if (i == 2) g_available = 0;
        if (i == 3) g_scripted = 1;
        CHECKF(!speech_out_allowed(), "case %d may speak", i);
        speech_out_set(1, 0);
        CHECK(host_speech_on());
        speech_out_poll(&p, 1000ul * (unsigned)i);
        speech_out_set(1, 5);
        speech_out_set(0, 5);
        CHECK(!host_speech_on());
        speech_out_end();
    }
    CHECK(g_asked == 0 && e_opened == 0);

    /* A normal run: the engine starts only when speech is turned on. */
    quiet_env();
    CHECK(speech_out_allowed());
    speech_out_set(0, 3);
    speech_out_poll(&p, 5000);
    nap(30);
    CHECK(g_asked == 0 && e_opened == 0);
    speech_out_set(1, 3);
    speech_out_poll(&p, 6000);
    WAIT_FOR(e_says == 1);
    CHECK(!strcmp(e_text, "Speech on") && e_rate == 3);
    speech_out_set(0, 3);
    WAIT_FOR(e_cancels >= 1);
    host_speech_message("not while off");
    speech_out_poll(&p, 7000);
    nap(60);
    CHECK(e_says == 1);
    speech_out_end();

    /* A missing engine is told once, and turning it on again tries again. */
    clear();
    e_fail_open = 1;
    speech_out_set(1, 0);
    WAIT_FOR((speech_out_poll(&p, 8000), host_osd_text()[0]));
    CHECKF(!strcmp(host_osd_text(), "No speech: no voice"), "%s", host_osd_text());
    host_osd_hide();
    speech_out_poll(&p, 9000);
    CHECK(!host_osd_text()[0]);
    /* Another speed does not start a voice that nothing is connected to. */
    e_fail_open = 0;
    int opened = e_opened;
    speech_out_set(1, 7);
    speech_out_poll(&p, 9500);
    nap(60);
    CHECK(e_opened == opened && e_says == 0 && !host_osd_text()[0]);
    speech_out_set(0, 0);
    speech_out_set(1, 7);
    speech_out_poll(&p, 10000);
    WAIT_FOR(e_says == 1);
    CHECK(e_rate == 7);
    speech_out_end();
}

int main(void)
{
    test_worker();
    test_hang();
    test_gate();
    return ht_finish("speech_out_test");
}
