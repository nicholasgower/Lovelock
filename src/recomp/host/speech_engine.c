/* speech_engine.c - see speech_engine.h. */
#if defined(__linux__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700       /* pthread_sigmask() */
#endif
#include "speech_engine.h"
#include "host_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Windows: SAPI 5 ---------------------------------------------------- */

#if defined(_WIN32)

#include <windows.h>

/* ISpVoice as in sapi.h, which not every toolchain has.  Only the methods used
 * here have their real type; the others keep their place. */
typedef struct Voice Voice;
typedef struct VoiceMethods {
    HRESULT (WINAPI *QueryInterface)(Voice *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(Voice *);
    ULONG (WINAPI *Release)(Voice *);
    void *notify_source[7];
    void *event_source[3];
    void *before_speak[7];      /* SetOutput ... GetVoice */
    HRESULT (WINAPI *Speak)(Voice *, const WCHAR *, DWORD flags, ULONG *stream);
    void *after_speak[7];       /* SpeakStream ... GetAlertBoundary */
    HRESULT (WINAPI *SetRate)(Voice *, long rate);
    void *after_rate[3];        /* GetRate, SetVolume, GetVolume */
    HRESULT (WINAPI *WaitUntilDone)(Voice *, ULONG ms);
} VoiceMethods;
struct Voice { const VoiceMethods *m; };

static const GUID CLSID_voice = {
    0x96749377, 0x3391, 0x11D2, { 0x9E, 0xE3, 0x00, 0xC0, 0x4F, 0x79, 0x73, 0x96 } };
static const GUID IID_voice = {
    0x6C44DF74, 0x72B9, 0x4992, { 0xA1, 0xEC, 0xEF, 0x99, 0x6E, 0x04, 0x22, 0xD4 } };

#define SPEAK_ASYNC 1u
#define SPEAK_PURGE 2u
#define SPEAK_NOT_XML 16u

typedef HRESULT (WINAPI *InitFn)(void *, DWORD);
typedef HRESULT (WINAPI *CreateFn)(const GUID *, void *, DWORD, const GUID *, void **);
typedef void (WINAPI *UninitFn)(void);

static HMODULE g_ole;

static FARPROC ole(const char *name) { return GetProcAddress(g_ole, name); }

static void *sapi_open(char *err, size_t n)
{
    Voice *v = NULL;
    if (!g_ole) g_ole = LoadLibraryExW(L"ole32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_ole) {
        InitFn init = (InitFn)(void *)ole("CoInitializeEx");
        CreateFn create = (CreateFn)(void *)ole("CoCreateInstance");
        /* 0 = multithreaded, so that this thread needs no message loop. */
        if (init && create && init(NULL, 0) >= 0 &&
            create(&CLSID_voice, NULL, 1 | 4, &IID_voice, (void **)&v) < 0) {
            UninitFn uninit = (UninitFn)(void *)ole("CoUninitialize");
            v = NULL;
            if (uninit) uninit();
        }
    }
    if (!v) snprintf(err, n, "%s", host_text("speech.no_voice",
                                             "Windows has no speech voice"));
    return v;
}

static int sapi_say(void *state, const char *text, int rate)
{
    static WCHAR w[HOST_SPEECH_MAX];
    Voice *v = (Voice *)state;
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, w, HOST_SPEECH_MAX)) return 1;
    v->m->SetRate(v, rate);
    return v->m->Speak(v, w, SPEAK_ASYNC | SPEAK_PURGE | SPEAK_NOT_XML, NULL) >= 0;
}

static int sapi_busy(void *state)
{
    Voice *v = (Voice *)state;
    return v->m->WaitUntilDone(v, 0) == S_FALSE;
}

static void sapi_cancel(void *state)
{
    Voice *v = (Voice *)state;
    v->m->Speak(v, NULL, SPEAK_ASYNC | SPEAK_PURGE, NULL);
}

static void sapi_close(void *state)
{
    Voice *v = (Voice *)state;
    UninitFn uninit = (UninitFn)(void *)ole("CoUninitialize");
    v->m->Release(v);
    if (uninit) uninit();
}

const SpeechEngine *speech_engine_system(void)
{
    static const SpeechEngine e = { "Windows speech", sapi_open, sapi_say, sapi_busy,
                                    sapi_cancel, sapi_close };
    return &e;
}

/* ---- Linux: speech-dispatcher ------------------------------------------- */

#elif defined(__linux__)

#include <dlfcn.h>
#include <signal.h>
#include <time.h>

/* From libspeechd.h of version 2 of the library (since 0.8). */
typedef void (*DoneFn)(size_t msg, size_t client, int state);
typedef struct Connection {
    DoneFn begin, end, cancel;  /* more members follow */
} Connection;
enum { SPD_THREADED = 1, SPD_PRIORITY_TEXT = 3, SPD_ON_END = 2, SPD_ON_CANCEL = 8 };

static const char *g_library = "libspeechd.so.2";
static struct {
    void *lib;
    Connection *(*open)(const char *, const char *, const char *, int mode);
    void (*close)(Connection *);
    int (*say)(Connection *, int priority, const char *);
    int (*cancel)(Connection *);
    int (*notify)(Connection *, int what);
    int (*rate)(Connection *, int);
} spd;
static int g_done;              /* id of the last message that ended */
static int g_msg, g_notified;
static time_t g_until;          /* give up waiting for the end */

void speech_engine_library(const char *path) { g_library = path; }

static void on_done(size_t msg, size_t client, int state)
{
    (void)client;
    (void)state;
    __atomic_store_n(&g_done, (int)msg, __ATOMIC_SEQ_CST);     /* its own thread */
}

static int load(void)
{
    if (spd.lib) return 1;
    void *lib = dlopen(g_library, RTLD_NOW | RTLD_LOCAL);
    if (!lib) return 0;
    *(void **)&spd.open = dlsym(lib, "spd_open");
    *(void **)&spd.close = dlsym(lib, "spd_close");
    *(void **)&spd.say = dlsym(lib, "spd_say");
    *(void **)&spd.cancel = dlsym(lib, "spd_cancel");
    *(void **)&spd.notify = dlsym(lib, "spd_set_notification_on");
    *(void **)&spd.rate = dlsym(lib, "spd_set_voice_rate");
    if (!spd.open || !spd.close || !spd.say || !spd.cancel || !spd.notify || !spd.rate) {
        dlclose(lib);
        return 0;
    }
    spd.lib = lib;              /* kept: its own thread may still run in it */
    return 1;
}

static void *spd_start(char *err, size_t n)
{
    /* The library can be told to use another computer.  Lovelock never does. */
    const char *where = getenv("SPEECHD_ADDRESS");
    if (where && !strncmp(where, "inet", 4)) {
        snprintf(err, n, "%s", host_text("speech.network",
                                     "speech-dispatcher is set to use the network"));
        return NULL;
    }
    if (!load()) {
        snprintf(err, n, "%s", host_text("speech.not_installed",
                                     "speech-dispatcher is not installed"));
        return NULL;
    }
    Connection *c = spd.open("lovelock", "main", NULL, SPD_THREADED);
    if (!c) {
        snprintf(err, n, "%s", host_text("speech.no_start",
                                     "speech-dispatcher does not start"));
        return NULL;
    }
    /* The library writes to its socket with write().  If the service has just died,
     * that raises SIGPIPE, which would end the game.  Only this thread blocks it, up
     * to its end, and not before spd_open(): a service started there would inherit
     * it. */
    sigset_t pipe_only;
    sigemptyset(&pipe_only);
    sigaddset(&pipe_only, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_only, NULL);
    c->end = c->cancel = on_done;
    g_notified = spd.notify(c, SPD_ON_END) == 0 && spd.notify(c, SPD_ON_CANCEL) == 0;
    return c;
}

static int spd_speak(void *state, const char *text, int rate)
{
    Connection *c = (Connection *)state;
    spd.cancel(c);
    spd.rate(c, rate * 10);
    g_msg = spd.say(c, SPD_PRIORITY_TEXT, text);
    /* At least 5 characters a second, should the news of the end get lost. */
    g_until = time(NULL) + 3 + (time_t)strlen(text) / (g_notified ? 5 : 15);
    return g_msg >= 0;
}

static int spd_busy(void *state)
{
    (void)state;
    return __atomic_load_n(&g_done, __ATOMIC_SEQ_CST) != g_msg && time(NULL) < g_until;
}

static void spd_stop(void *state) { spd.cancel((Connection *)state); g_until = 0; }
static void spd_end(void *state) { spd.close((Connection *)state); }

const SpeechEngine *speech_engine_system(void)
{
    static const SpeechEngine e = { "speech-dispatcher", spd_start, spd_speak, spd_busy,
                                    spd_stop, spd_end };
    return &e;
}

#else

const SpeechEngine *speech_engine_system(void) { return NULL; }

#endif
