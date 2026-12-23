/*
 * speech_engine_test.c - the bindings to the speech engines, without a sound:
 * the SAPI method table against the Windows headers, and the speech-dispatcher
 * calls against functions with the same names in this program.
 *
 * It includes the source to see its private types.
 * host-test-sources: src/recomp/host/speech_worker.c src/recomp/host/host_text.c
 */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "recomp/host/speech_engine.c"

#if defined(_WIN32)

#if defined(__has_include)
#if __has_include(<sapi.h>)
#define HAVE_SAPI 1
#include <stddef.h>
#include <sapi.h>
#endif
#endif

static void test_table(void)
{
#ifdef HAVE_SAPI
#define SAME(m) CHECK(offsetof(VoiceMethods, m) == offsetof(ISpVoiceVtbl, m))
    SAME(Release);
    SAME(Speak);
    SAME(SetRate);
    SAME(WaitUntilDone);
    CHECK(SPEAK_ASYNC == SPF_ASYNC && SPEAK_PURGE == SPF_PURGEBEFORESPEAK &&
          SPEAK_NOT_XML == SPF_IS_NOT_XML);
#else
    printf("speech_engine_test: no sapi.h, method table not compared\n");
#endif
    CHECK(speech_engine_system() != NULL);      /* not opened */
}

int main(void)
{
    test_table();
    return ht_finish("speech_engine_test");
}

#elif defined(__linux__)

#include <sys/socket.h>
#include <unistd.h>

/* The service died: what the library writes goes to a closed socket. */
static int g_dead_socket = -1, g_dead_writes;

static int send_command(void)
{
    if (g_dead_socket < 0) return 0;
    g_dead_writes++;
    return write(g_dead_socket, "x", 1) == 1 ? 0 : -1;
}

/* ---- a stand-in for libspeechd, found by dlopen(NULL) --------------------- */

static Connection g_conn;
static int g_opened, g_closed, g_cancels, g_rate, g_next = 40, g_refuse, g_notes;
static char g_said[200];

Connection *spd_open(const char *client, const char *name, const char *user, int mode);
Connection *spd_open(const char *client, const char *name, const char *user, int mode)
{
    (void)name;
    (void)user;
    CHECK(!strcmp(client, "lovelock") && mode == SPD_THREADED);
    if (g_refuse) return NULL;
    g_opened++;
    return &g_conn;
}
void spd_close(Connection *c);
void spd_close(Connection *c) { CHECK(c == &g_conn); send_command(); g_closed++; }
int spd_say(Connection *c, int priority, const char *text);
int spd_say(Connection *c, int priority, const char *text)
{
    CHECK(c == &g_conn && priority == SPD_PRIORITY_TEXT);
    if (g_refuse || send_command() < 0) return -1;
    snprintf(g_said, sizeof g_said, "%s", text);
    return ++g_next;
}
int spd_cancel(Connection *c);
int spd_cancel(Connection *c) { (void)c; g_cancels++; return send_command(); }
int spd_set_notification_on(Connection *c, int what);
int spd_set_notification_on(Connection *c, int what)
{
    (void)c;
    g_notes |= what;
    return send_command();
}
int spd_set_voice_rate(Connection *c, int rate);
int spd_set_voice_rate(Connection *c, int rate) { (void)c; g_rate = rate; return 0; }

/* Every call hits the closed socket, on the worker's thread as in the game.  The
 * program must survive, and nothing else in it may have SIGPIPE changed. */
static void test_dead_service(const SpeechEngine *e)
{
    int pair[2];
    char err[200] = "";
    struct sigaction action;
    sigset_t mask;
    struct timespec nap = { 0, 5000000L };
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    close(pair[1]);
    g_dead_socket = pair[0];
    int closed = g_closed;
    SpeechWorker *w = speech_worker_start(e);
    CHECK(w != NULL);
    if (!w) return;
    SpeechOut o = speech_worker_out(w);
    o.say(o.user, "anyone?", 1);
    for (int i = 0; i < 1000 && !speech_worker_failed(w, err, sizeof err); i++)
        nanosleep(&nap, NULL);
    CHECKF(strstr(err, "stopped working") != NULL, "'%s'", err);
    CHECK(speech_worker_stop(w, 5000));
    CHECK(g_closed == closed + 1 && g_dead_writes >= 5);
    close(pair[0]);
    g_dead_socket = -1;
    CHECK(sigaction(SIGPIPE, NULL, &action) == 0 && action.sa_handler == SIG_DFL);
    CHECK(pthread_sigmask(SIG_SETMASK, NULL, &mask) == 0 && !sigismember(&mask, SIGPIPE));
}

int main(void)
{
    char err[200] = "";
    const SpeechEngine *e = speech_engine_system();

    speech_engine_library("libno-such-speech.so");
    CHECK(!e->open(err, sizeof err) && strstr(err, "not installed"));
    speech_engine_library(NULL);                /* this program */
    signal(SIGPIPE, SIG_DFL);                   /* Python starts it ignored */
    test_dead_service(e);
    g_opened = g_closed = g_notes = 0;

    /* Never over the network. */
    setenv("SPEECHD_ADDRESS", "inet_socket:example.org:6560", 1);
    CHECK(!e->open(err, sizeof err) && strstr(err, "network") && !g_opened);
    setenv("SPEECHD_ADDRESS", "unix_socket:/tmp/none", 1);
    g_refuse = 1;
    CHECK(!e->open(err, sizeof err) && strstr(err, "does not start"));
    g_refuse = 0;

    void *s = e->open(err, sizeof err);
    CHECK(s == &g_conn && g_notes == (SPD_ON_END | SPD_ON_CANCEL));
    if (!s) return ht_finish("speech_engine_test");
    CHECK(e->say(s, "hello", -4) == 1);
    CHECK(!strcmp(g_said, "hello") && g_rate == -40 && e->busy(s));
    g_conn.end((size_t)g_next, 1, SPD_ON_END);
    CHECK(!e->busy(s));
    CHECK(e->say(s, "again", 10) == 1 && g_rate == 100 && e->busy(s));
    g_conn.end((size_t)g_next - 1, 1, SPD_ON_END);      /* late news of the first */
    CHECK(e->busy(s));
    int cancels = g_cancels;
    e->cancel(s);
    CHECK(g_cancels == cancels + 1 && !e->busy(s));
    g_refuse = 1;                               /* the service went away */
    CHECK(e->say(s, "lost", 0) == 0);
    e->close(s);
    CHECK(g_closed == 1);
    return ht_finish("speech_engine_test");
}

#else

int main(void)
{
    CHECK(speech_engine_system() == NULL);
    return ht_finish("speech_engine_test");
}

#endif
