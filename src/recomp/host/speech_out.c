/* speech_out.c - see speech_out.h. */
#include "speech_out.h"

#include "host_osd.h"
#include "host_speech.h"
#include "host_text.h"
#include "preboot.h"
#include "speech_engine.h"

#include <stdio.h>
#include <stdlib.h>

#define PROBLEM_MS 6000ul

static struct {
    int on, told;
    SpeechWorker *worker;       /* kept while speech is off: silent, but ready */
    const char *name;           /* of its engine */
} g;

int speech_out_allowed(void)
{
    const char *script = getenv("SIMEARTH_UI_SCRIPT");
    /* preboot_available() is 1 for its own scripts and 0 for all other automatic
     * runs. */
    return !getenv("SIMEARTH_HEADLESS") && !(script && *script) &&
           !preboot_scripted() && preboot_available();
}

/* ---- the log instead of a voice ----------------------------------------- */

static void log_say(void *user, const char *text, int interrupt)
{
    (void)user;
    fprintf(stderr, "[SPEECH] %s \"%s\"\n", interrupt ? "say" : "then", text);
}
static int log_busy(void *user) { (void)user; return 0; }
static void log_silence(void *user) { (void)user; }

/* ---- following the settings --------------------------------------------- */

void speech_out_set(int on, int rate)
{
    static const SpeechOut log = { log_say, log_busy, log_silence, NULL };
    SpeechOut out = log;
    if (on && speech_out_allowed()) {
        const SpeechEngine *e = speech_engine_system();
        /* Turning it on tries again; a new speed alone does not. */
        if (!g.on && g.worker && speech_worker_failed(g.worker)) {
            speech_worker_stop(g.worker, 0);
            g.worker = NULL;
        }
        if (!g.worker && e) {
            g.worker = speech_worker_start(e);
            g.name = e->name;
        }
        if (g.worker) out = speech_worker_out(g.worker);
    }
    if (g.worker) speech_worker_rate(g.worker, rate);
    if (on == g.on) return;
    g.on = on;
    g.told = 0;
    host_speech_set_output(on ? &out : NULL);
    if (on) host_speech_message(host_text("speech.on", "Speech on"));
}

static void trouble_text(SpeechTrouble why, char *out, size_t n)
{
    if (why == SPEECH_STOPPED) {
        snprintf(out, n, host_text("speech.stopped", "%s stopped working"), g.name);
        return;
    }
    snprintf(out, n, "%s",
             why == SPEECH_NO_VOICE ? host_text("speech.no_voice",
                                                "Windows has no speech voice") :
             why == SPEECH_NETWORK ? host_text("speech.network",
                                     "speech-dispatcher is set to use the network") :
             why == SPEECH_NOT_INSTALLED ? host_text("speech.not_installed",
                                           "speech-dispatcher is not installed") :
                                     host_text("speech.no_start",
                                               "speech-dispatcher does not start"));
}

void speech_out_poll(HostPages *pages, unsigned long now)
{
    char err[200], s[260];
    SpeechTrouble why = SPEECH_FINE;
    if (!g.on) return;
    host_speech_poll(pages, now);
    if (g.told || !speech_out_allowed()) return;
    if (g.worker && (why = speech_worker_failed(g.worker)) == SPEECH_FINE) return;
    if (!g.worker)
        snprintf(err, sizeof err, "%s", host_text("speech.no_engine",
                 "not available on this system"));
    else trouble_text(why, err, sizeof err);
    g.told = 1;
    fprintf(stderr, "[SPEECH] no speech: %s\n", err);
    snprintf(s, sizeof s, host_text("speech.failed", "No speech: %s"), err);
    host_osd_show(s, PROBLEM_MS, now);
}

void speech_out_end(void)
{
    if (g.on) host_speech_set_output(NULL);
    g.on = 0;
    if (g.worker) (void)speech_worker_stop(g.worker, 100);
    g.worker = NULL;
}
