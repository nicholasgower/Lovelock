/*
 * log_line_test.c - log lines reach stderr whole, at once and in one call.
 *
 * host-test-sources: none
 */
#define _DEFAULT_SOURCE 1       /* fileno, dup */
#define _DARWIN_C_SOURCE 1
#include "host_test.h"
#include "recomp/log_line.h"
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <process.h>
#include <sys/stat.h>
#define dup _dup
#define dup2 _dup2
#define close _close
#define fileno _fileno
#else
#include <pthread.h>
#include <unistd.h>
#endif

/* stderr goes to a file through descriptor 2, as in the crash report's copy.
 * Results are kept until it is back, so failures stay visible. */
#define LOG_FILE "log_line_test.tmp"
static int g_saved = -1;
static char g_got[1 << 20];

static void redirect(void)
{
    FILE *f = fopen(LOG_FILE, "w");     /* text mode, like a console log */
    if (!f) exit(2);
    fflush(stderr);
    g_saved = dup(2);
    dup2(fileno(f), 2);
    fclose(f);
}

/* Read the file while it is still open for writing: nothing may be waiting in a
 * buffer.  Returns the raw size, so line endings count. */
static size_t written(void)
{
    FILE *f = fopen(LOG_FILE, "rb");
    size_t n = f ? fread(g_got, 1, sizeof g_got - 1, f) : 0;
    if (f) fclose(f);
    g_got[n] = '\0';
    return n;
}

static void restore(void)
{
    dup2(g_saved, 2);
    close(g_saved);
    remove(LOG_FILE);
}

static unsigned long long write_calls(void)
{
#ifdef _WIN32
    IO_COUNTERS io;
    if (GetProcessIoCounters(GetCurrentProcess(), &io)) return io.WriteOperationCount;
#endif
    return 0;
}

static void test_same_text(void)
{
    static char want[4096];
    redirect();
    fprintf(stderr, "[disp] ovl%d %05X -> %s\n", 11, 0x2D583u, "(overlay)");
    fprintf(stderr, "no newline %s|\n\n", "\xC3\xA9");
    size_t a = written();
    memcpy(want, g_got, a + 1);
    restore();
    redirect();
    log_printf("[disp] ovl%d %05X -> %s\n", 11, 0x2D583u, "(overlay)");
    log_printf("no newline %s", "\xC3\xA9");
    log_printf("|\n\n");
    size_t b = written();
    restore();
    CHECK(a > 40 && a == b);
    CHECK(memcmp(want, g_got, a) == 0);
}

static void test_one_call(void)
{
    LogLine l;
    l.n = 0;
    redirect();
    unsigned long long c0 = write_calls();
    log_printf("[disp] %04X:%04X -> %s\n", 0x1692u, 0x5F0u, "(resident)");
    unsigned long long c1 = write_calls();
    log_line_add(&l, "[recent] open:");
    for (int i = 0; i < 24; i++) log_line_add(&l, " fn_12345");
    log_line_end(&l);
    unsigned long long c2 = write_calls();
    restore();
#ifdef _WIN32
    CHECKF(c1 - c0 == 1, "a line took %d writes", (int)(c1 - c0));
    CHECKF(c2 - c1 == 1, "a line of parts took %d writes", (int)(c2 - c1));
#else
    (void)c0; (void)c1; (void)c2;
#endif
}

/* Lengths around the buffer size, and one far beyond it. */
static void test_long_lines(void)
{
    static const int len[] = { 1022, 1023, 1024, 1025, 2047, 2048, 2049, 70000 };
    static char s[70001];
    for (int i = 0; i < (int)(sizeof len / sizeof len[0]); i++) {
        for (int k = 0; k < len[i]; k++) s[k] = (char)('a' + k % 26);
        s[len[i]] = '\0';
        for (int parts = 0; parts < 3; parts++) {
            LogLine l;
            l.n = 0;
            redirect();
            if (parts == 0) {
                log_printf("%s\n", s);
            } else if (parts == 1) {
                log_line_add(&l, s);
                log_line_end(&l);
            } else {
                for (int k = 0; k < len[i]; k++) {
                    char one[2] = { s[k], 0 };
                    log_line_add(&l, one);
                }
                log_line_end(&l);
            }
            size_t n = written();
            restore();
            CHECKF(n >= (size_t)len[i] + 1 && memcmp(g_got, s, (size_t)len[i]) == 0 &&
                   strchr(g_got, '\n') == g_got + n - 1,
                   "%d characters, way %d: %d bytes", len[i], parts, (int)n);
        }
    }
}

/* Two threads log at once, one of them also through fprintf. */
enum { LINES = 400 };
#define TAIL "abcdefghijklmnopqrstuvwxyz0123456789"

static void log_many(int id)
{
    for (int i = 0; i < LINES; i++) {
        if (id && i % 2) fprintf(stderr, "<%d %03d " TAIL ">\n", id, i);
        else log_printf("<%d %03d " TAIL ">\n", id, i);
    }
}

#ifdef _WIN32
static unsigned __stdcall other(void *arg) { (void)arg; log_many(1); return 0; }
#else
static void *other(void *arg) { (void)arg; log_many(1); return NULL; }
#endif

static void test_threads(void)
{
    redirect();
#ifdef _WIN32
    HANDLE t = (HANDLE)_beginthreadex(NULL, 0, other, NULL, 0, NULL);
    log_many(0);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
#else
    pthread_t t;
    pthread_create(&t, NULL, other, NULL);
    log_many(0);
    pthread_join(t, NULL);
#endif
    written();
    restore();
    int next[2] = { 0, 0 }, bad = 0;
    for (char *p = strtok(g_got, "\r\n"); p; p = strtok(NULL, "\r\n")) {
        int id = -1, i = -1;
        char tail[64] = "";
        if (sscanf(p, "<%d %d %63s", &id, &i, tail) != 3 || id < 0 || id > 1 ||
            strcmp(tail, TAIL ">") != 0 || i != next[id]) { bad++; continue; }
        next[id]++;
    }
    CHECKF(!bad, "%d lines mixed or out of order", bad);
    CHECK(next[0] == LINES && next[1] == LINES);
}

int main(void)
{
    test_same_text();
    test_one_call();
    test_long_lines();
    test_threads();
    return ht_finish("log_line");
}
