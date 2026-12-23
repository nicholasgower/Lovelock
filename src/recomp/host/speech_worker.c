/* speech_worker.c - see speech_worker.h. */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif
#include "speech_worker.h"
#include "host_text.h"

#ifdef __WIIU__

SpeechWorker *speech_worker_start(const SpeechEngine *engine) { (void)engine; return NULL; }
SpeechOut speech_worker_out(SpeechWorker *w)
{
    SpeechOut out = { NULL, NULL, NULL, w };
    return out;
}
void speech_worker_rate(SpeechWorker *w, int rate) { (void)w; (void)rate; }
int speech_worker_failed(SpeechWorker *w, char *err, size_t n)
{ (void)w; (void)err; (void)n; return 0; }
int speech_worker_stop(SpeechWorker *w, unsigned wait_ms)
{ (void)w; (void)wait_ms; return 1; }

#else

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION Lock;
typedef CONDITION_VARIABLE Wake;
#define lock_init(l) InitializeCriticalSection(l)
#define lock_take(l) EnterCriticalSection(l)
#define lock_give(l) LeaveCriticalSection(l)
#define wake_init(c) InitializeConditionVariable(c)
#define wake_all(c)  WakeAllConditionVariable(c)
static void wake_wait(Wake *c, Lock *l, unsigned ms) { SleepConditionVariableCS(c, l, ms); }
#else
#include <pthread.h>
#include <time.h>
typedef pthread_mutex_t Lock;
typedef pthread_cond_t Wake;
#define lock_init(l) pthread_mutex_init(l, NULL)
#define lock_take(l) pthread_mutex_lock(l)
#define lock_give(l) pthread_mutex_unlock(l)
#define wake_init(c) pthread_cond_init(c, NULL)
#define wake_all(c)  pthread_cond_broadcast(c)
static void wake_wait(Wake *c, Lock *l, unsigned ms)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(c, l, &t);
}
#endif

#define BUSY_MS 30u             /* between two looks at a speaking engine */
#define IDLE_MS 1000u

struct SpeechWorker {
    const SpeechEngine *engine;
    Lock lock;                  /* for everything below */
    Wake wake;
    char text[HOST_SPEECH_MAX]; /* the next one; "" = none */
    int speaking, cancel, quit, ended, failed, rate;
    char err[200];
};

static void work(SpeechWorker *w)
{
    char text[HOST_SPEECH_MAX], err[sizeof w->err] = "";
    void *state = w->engine->open(err, sizeof err);
    lock_take(&w->lock);
    while (state && !w->quit) {
        int cancel = w->cancel, rate = w->rate, speaking = w->speaking;
        w->cancel = 0;
        strcpy(text, w->text);
        w->text[0] = 0;
        if (text[0]) w->speaking = speaking = 1;
        lock_give(&w->lock);

        int lost = 0;
        if (text[0]) lost = !w->engine->say(state, text, rate);
        else if (cancel) w->engine->cancel(state);
        if (speaking && !lost) speaking = w->engine->busy(state);

        lock_take(&w->lock);
        if (lost) {
            snprintf(err, sizeof err, host_text("speech.stopped", "%s stopped working"), w->engine->name);
            break;
        }
        w->speaking = speaking;
        if (!w->text[0] && !w->cancel && !w->quit)
            wake_wait(&w->wake, &w->lock, speaking ? BUSY_MS : IDLE_MS);
    }
    if (!w->quit) {
        w->failed = 1;
        snprintf(w->err, sizeof w->err, "%s", err);
    }
    w->speaking = 0;
    w->text[0] = 0;
    lock_give(&w->lock);
    if (state) {
        w->engine->cancel(state);
        w->engine->close(state);
    }
    lock_take(&w->lock);
    w->ended = 1;
    wake_all(&w->wake);
    lock_give(&w->lock);
}

#ifdef _WIN32
static DWORD WINAPI run(LPVOID p) { work((SpeechWorker *)p); return 0; }
static int start_thread(SpeechWorker *w)
{
    HANDLE h = CreateThread(NULL, 0, run, w, 0, NULL);
    if (h) CloseHandle(h);
    return h != NULL;
}
#else
static void *run(void *p) { work((SpeechWorker *)p); return NULL; }
static int start_thread(SpeechWorker *w)
{
    pthread_t t;
    if (pthread_create(&t, NULL, run, w) != 0) return 0;
    pthread_detach(t);
    return 1;
}
#endif

SpeechWorker *speech_worker_start(const SpeechEngine *engine)
{
    SpeechWorker *w = (SpeechWorker *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->engine = engine;
    lock_init(&w->lock);
    wake_init(&w->wake);
    if (start_thread(w)) return w;
    free(w);
    return NULL;
}

static void out_say(void *user, const char *text, int interrupt)
{
    SpeechWorker *w = (SpeechWorker *)user;
    (void)interrupt;            /* the queue only sends more when it is idle */
    lock_take(&w->lock);
    if (!w->failed) {
        snprintf(w->text, sizeof w->text, "%s", text);
        w->speaking = 1;
        wake_all(&w->wake);
    }
    lock_give(&w->lock);
}

static int out_busy(void *user)
{
    SpeechWorker *w = (SpeechWorker *)user;
    lock_take(&w->lock);
    int busy = w->speaking || w->text[0];
    lock_give(&w->lock);
    return busy;
}

static void out_silence(void *user)
{
    SpeechWorker *w = (SpeechWorker *)user;
    lock_take(&w->lock);
    w->text[0] = 0;
    w->cancel = 1;
    wake_all(&w->wake);
    lock_give(&w->lock);
}

SpeechOut speech_worker_out(SpeechWorker *w)
{
    SpeechOut out = { out_say, out_busy, out_silence, w };
    return out;
}

void speech_worker_rate(SpeechWorker *w, int rate)
{
    lock_take(&w->lock);
    w->rate = rate;
    lock_give(&w->lock);
}

int speech_worker_failed(SpeechWorker *w, char *err, size_t n)
{
    lock_take(&w->lock);
    int failed = w->failed;
    if (failed) snprintf(err, n, "%s", w->err);
    lock_give(&w->lock);
    return failed;
}

int speech_worker_stop(SpeechWorker *w, unsigned wait_ms)
{
    lock_take(&w->lock);
    w->quit = 1;
    w->text[0] = 0;
    wake_all(&w->wake);
    /* Other wake-ups only make the wait shorter. */
    for (unsigned t = 0; !w->ended && t < wait_ms; t += 10)
        wake_wait(&w->wake, &w->lock, 10);
    int ended = w->ended;
    lock_give(&w->lock);
    /* The thread may still be giving the lock back, so the little memory stays. */
    return ended;
}

#endif
