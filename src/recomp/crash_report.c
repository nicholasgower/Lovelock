/*
 * crash_report.c - self-contained crash reporting for Lovelock.
 *
 * Layout:
 *   - bounded console tee (stdout/stderr pipes -> 64 KiB ring + original fds)
 *   - host fault guard (MSVC SEH __try/__except, CRT/POSIX signals with an
 *     alternate signal stack on POSIX, main-thread recovery before UI)
 *   - report formatting / GitHub issue URL builder / Copy + Open actions
 *   - self-contained platform error window (Win32 GDI or SDL2)
 *
 * Only host metadata and captured console output are placed in the report;
 * guest memory, game files and save contents are never read into it.
 */
#ifndef _WIN32
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "crash_report.h"
#include "runtime16.h" /* sim_terminate for the test-only guest-exit hook */

#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#elif defined(__WIIU__)
/* Wii U newlib has file/stdio POSIX wrappers but no pthreads, fork, signals
 * or alternate stacks; the Wii U branches below keep crash reporting to a
 * report file + console output and skip all host fault interception. */
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif

#if defined(SIMEARTH_USE_SDL2) && !defined(_WIN32) && !defined(__WIIU__)
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include "platform/sdl_video_start.h"
#include "platform/font8x8.h"
#endif

/* ------------------------------------------------------------------------- */
/* small platform helpers                                                    */
/* ------------------------------------------------------------------------- */

static void crash_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
#endif
}

static int crash_is_headless(void)
{
#ifdef __WIIU__
    /* No desktop crash-report window/console tee on Wii U: always take the
     * headless report-file + stderr path. */
    return 1;
#endif
    const char *h = getenv("SIMEARTH_HEADLESS");
    return h && *h;
}

static void crash_mkdir_work(void)
{
#ifdef _WIN32
    (void)_mkdir("work");
#else
    (void)mkdir("work", 0777);
#endif
}

static char g_platform[192];

static void crash_detect_platform(void)
{
    static int done;
    if (done) return;
    done = 1;
#ifdef _WIN32
#if defined(_M_ARM64) || defined(__aarch64__)
    const char *arch = "arm64";
#elif defined(_WIN64) || defined(__x86_64__) || defined(_M_X64)
    const char *arch = "x64";
#else
    const char *arch = "x86";
#endif
#if defined(_MSC_VER)
    snprintf(g_platform, sizeof g_platform, "Windows %s (MSVC %d)", arch,
             (int)_MSC_VER);
#elif defined(__MINGW32__)
    snprintf(g_platform, sizeof g_platform, "Windows %s (MinGW gcc %d.%d)", arch,
             __GNUC__, __GNUC_MINOR__);
#else
    snprintf(g_platform, sizeof g_platform, "Windows %s", arch);
#endif
#elif defined(__WIIU__)
    snprintf(g_platform, sizeof g_platform, "Wii U (devkitPPC gcc %d.%d)",
             __GNUC__, __GNUC_MINOR__);
#else
    struct utsname u;
    if (uname(&u) == 0)
        snprintf(g_platform, sizeof g_platform, "%s %s (%s)", u.sysname,
                 u.release, u.machine);
    else
        snprintf(g_platform, sizeof g_platform, "POSIX");
#endif
}

/* ------------------------------------------------------------------------- */
/* locks                                                                     */
/* ------------------------------------------------------------------------- */

#ifdef _WIN32
static CRITICAL_SECTION g_ring_lock;
static CRITICAL_SECTION g_echo_lock;
static int g_locks_init;
static void crash_locks_init(void)
{
    if (!g_locks_init) {
        InitializeCriticalSection(&g_ring_lock);
        InitializeCriticalSection(&g_echo_lock);
        g_locks_init = 1;
    }
}
#define RING_LOCK()   EnterCriticalSection(&g_ring_lock)
#define RING_UNLOCK() LeaveCriticalSection(&g_ring_lock)
#define ECHO_LOCK()   EnterCriticalSection(&g_echo_lock)
#define ECHO_UNLOCK() LeaveCriticalSection(&g_echo_lock)
#elif defined(__WIIU__)
/* Single-threaded guest execution and no console tee on Wii U. */
static void crash_locks_init(void) {}
#define RING_LOCK()   ((void)0)
#define RING_UNLOCK() ((void)0)
#define ECHO_LOCK()   ((void)0)
#define ECHO_UNLOCK() ((void)0)
#else
static pthread_mutex_t g_ring_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_echo_lock = PTHREAD_MUTEX_INITIALIZER;
static void crash_locks_init(void) {}
#define RING_LOCK()   pthread_mutex_lock(&g_ring_lock)
#define RING_UNLOCK() pthread_mutex_unlock(&g_ring_lock)
#define ECHO_LOCK()   pthread_mutex_lock(&g_echo_lock)
#define ECHO_UNLOCK() pthread_mutex_unlock(&g_echo_lock)
#endif

/* ------------------------------------------------------------------------- */
/* bounded console ring                                                      */
/* ------------------------------------------------------------------------- */

static char g_ring[CRASH_REPORT_RING_BYTES];
static size_t g_ring_head;   /* next write index (oldest byte when full) */
static size_t g_ring_len;    /* bytes currently stored */
static unsigned long long g_ring_total; /* total bytes ever captured */

static void ring_reset(void)
{
    crash_locks_init();
    RING_LOCK();
    g_ring_head = 0;
    g_ring_len = 0;
    g_ring_total = 0;
    RING_UNLOCK();
}

static void ring_append(const char *data, size_t n)
{
    if (!data || n == 0) return;
    crash_locks_init();
    RING_LOCK();
    for (size_t i = 0; i < n; i++) {
        char c = data[i];
        if (g_ring_len < CRASH_REPORT_RING_BYTES) {
            g_ring[(g_ring_head + g_ring_len) % CRASH_REPORT_RING_BYTES] = c;
            g_ring_len++;
        } else {
            g_ring[g_ring_head] = c;
            g_ring_head = (g_ring_head + 1) % CRASH_REPORT_RING_BYTES;
        }
        g_ring_total++;
    }
    RING_UNLOCK();
}

static size_t ring_snapshot(char *out, size_t out_cap, int *truncated,
                            unsigned long long *total)
{
    crash_locks_init();
    RING_LOCK();
    size_t n = g_ring_len;
    if (out && out_cap > 0) {
        if (n > out_cap - 1) n = out_cap - 1;
        for (size_t i = 0; i < n; i++)
            out[i] = g_ring[(g_ring_head + i) % CRASH_REPORT_RING_BYTES];
        out[n] = '\0';
    }
    if (truncated) *truncated = (g_ring_total > g_ring_len) ? 1 : 0;
    if (total) *total = g_ring_total;
    RING_UNLOCK();
    return n;
}

static unsigned long long ring_total_bytes(void)
{
    crash_locks_init();
    RING_LOCK();
    unsigned long long t = g_ring_total;
    RING_UNLOCK();
    return t;
}

/* ------------------------------------------------------------------------- */
/* console tee                                                               */
/* ------------------------------------------------------------------------- */

struct TeeArg {
    int read_fd;
    int write_fd;
};

static int g_tee_active;
static int g_saved_out_fd = -1;
static int g_saved_err_fd = -1;
static int g_tee_out_read = -1;
static int g_tee_err_read = -1;
static struct TeeArg g_tee_out_arg;
static struct TeeArg g_tee_err_arg;
#ifdef _WIN32
static HANDLE g_tee_out_thread;
static HANDLE g_tee_err_thread;
#elif !defined(__WIIU__)
static pthread_t g_tee_out_thread;
static pthread_t g_tee_err_thread;
#endif

static long tee_read_fd(int fd, void *buf, size_t n)
{
#ifdef _WIN32
    return _read(fd, buf, (unsigned)n);
#else
    return (long)read(fd, buf, n);
#endif
}

static void tee_write_all(int fd, const char *buf, size_t n)
{
    size_t off = 0;
    while (off < n) {
#ifdef _WIN32
        int w = _write(fd, buf + off, (unsigned)(n - off));
#else
        ssize_t w = write(fd, buf + off, n - off);
#endif
        if (w <= 0) break;
        off += (size_t)w;
    }
}

#ifdef _WIN32
static DWORD WINAPI tee_thread_proc(LPVOID p)
#else
static void *tee_thread_proc(void *p)
#endif
{
    struct TeeArg *a = (struct TeeArg *)p;
    char buf[4096];
    for (;;) {
        long n = tee_read_fd(a->read_fd, buf, sizeof buf);
        if (n <= 0) break;
        ring_append(buf, (size_t)n);
        ECHO_LOCK();
        tee_write_all(a->write_fd, buf, (size_t)n);
        ECHO_UNLOCK();
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

static void tee_reset_fds(void)
{
    g_saved_out_fd = -1;
    g_saved_err_fd = -1;
    g_tee_out_read = -1;
    g_tee_err_read = -1;
    g_tee_out_arg.read_fd = g_tee_out_arg.write_fd = -1;
    g_tee_err_arg.read_fd = g_tee_err_arg.write_fd = -1;
#ifdef _WIN32
    g_tee_out_thread = NULL;
    g_tee_err_thread = NULL;
#endif
}

static int tee_start(void)
{
    if (g_tee_active) return 0;
    crash_locks_init();
    ring_reset();
    fflush(NULL);

#if defined(__WIIU__)
    /* No pipe/thread console tee on Wii U. */
    return -1;
#elif defined(_WIN32)
    int op[2] = { -1, -1 }, ep[2] = { -1, -1 };
    if (_pipe(op, 65536, _O_BINARY) != 0) return -1;
    if (_pipe(ep, 65536, _O_BINARY) != 0) {
        _close(op[0]); _close(op[1]);
        return -1;
    }
    g_saved_out_fd = _dup(1);
    g_saved_err_fd = _dup(2);
    if (g_saved_out_fd < 0 || g_saved_err_fd < 0) {
        if (g_saved_out_fd >= 0) _close(g_saved_out_fd);
        if (g_saved_err_fd >= 0) _close(g_saved_err_fd);
        _close(op[0]); _close(op[1]);
        _close(ep[0]); _close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    if (_dup2(op[1], 1) < 0) {
        _close(g_saved_out_fd); _close(g_saved_err_fd);
        _close(op[0]); _close(op[1]);
        _close(ep[0]); _close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    if (_dup2(ep[1], 2) < 0) {
        _dup2(g_saved_out_fd, 1);
        _close(g_saved_out_fd); _close(g_saved_err_fd);
        _close(op[0]); _close(op[1]);
        _close(ep[0]); _close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    _close(op[1]);
    _close(ep[1]);
    g_tee_out_read = op[0];
    g_tee_err_read = ep[0];
    g_tee_out_arg.read_fd = op[0];
    g_tee_out_arg.write_fd = g_saved_out_fd;
    g_tee_err_arg.read_fd = ep[0];
    g_tee_err_arg.write_fd = g_saved_err_fd;
    g_tee_out_thread = CreateThread(NULL, 0, tee_thread_proc,
                                    &g_tee_out_arg, 0, NULL);
    g_tee_err_thread = CreateThread(NULL, 0, tee_thread_proc,
                                    &g_tee_err_arg, 0, NULL);
    if (!g_tee_out_thread || !g_tee_err_thread) {
        if (g_tee_out_thread) { WaitForSingleObject(g_tee_out_thread, 500); CloseHandle(g_tee_out_thread); }
        if (g_tee_err_thread) { WaitForSingleObject(g_tee_err_thread, 500); CloseHandle(g_tee_err_thread); }
        _dup2(g_saved_out_fd, 1);
        _dup2(g_saved_err_fd, 2);
        _close(op[0]); _close(ep[0]);
        _close(g_saved_out_fd); _close(g_saved_err_fd);
        tee_reset_fds();
        return -1;
    }
#else
    int op[2] = { -1, -1 }, ep[2] = { -1, -1 };
    if (pipe(op) != 0) return -1;
    if (pipe(ep) != 0) {
        close(op[0]); close(op[1]);
        return -1;
    }
    g_saved_out_fd = dup(STDOUT_FILENO);
    g_saved_err_fd = dup(STDERR_FILENO);
    if (g_saved_out_fd < 0 || g_saved_err_fd < 0) {
        if (g_saved_out_fd >= 0) close(g_saved_out_fd);
        if (g_saved_err_fd >= 0) close(g_saved_err_fd);
        close(op[0]); close(op[1]);
        close(ep[0]); close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    if (dup2(op[1], STDOUT_FILENO) < 0) {
        close(g_saved_out_fd); close(g_saved_err_fd);
        close(op[0]); close(op[1]);
        close(ep[0]); close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    if (dup2(ep[1], STDERR_FILENO) < 0) {
        dup2(g_saved_out_fd, STDOUT_FILENO);
        close(g_saved_out_fd); close(g_saved_err_fd);
        close(op[0]); close(op[1]);
        close(ep[0]); close(ep[1]);
        tee_reset_fds();
        return -1;
    }
    close(op[1]);
    close(ep[1]);
    g_tee_out_read = op[0];
    g_tee_err_read = ep[0];
    g_tee_out_arg.read_fd = op[0];
    g_tee_out_arg.write_fd = g_saved_out_fd;
    g_tee_err_arg.read_fd = ep[0];
    g_tee_err_arg.write_fd = g_saved_err_fd;
    if (pthread_create(&g_tee_out_thread, NULL, tee_thread_proc,
                       &g_tee_out_arg) != 0) {
        dup2(g_saved_out_fd, STDOUT_FILENO);
        dup2(g_saved_err_fd, STDERR_FILENO);
        close(op[0]); close(ep[0]);
        close(g_saved_out_fd); close(g_saved_err_fd);
        tee_reset_fds();
        return -1;
    }
    if (pthread_create(&g_tee_err_thread, NULL, tee_thread_proc,
                       &g_tee_err_arg) != 0) {
        dup2(g_saved_out_fd, STDOUT_FILENO);
        dup2(g_saved_err_fd, STDERR_FILENO);
        /* Closing write ends lets the already-started reader drain and exit. */
        pthread_join(g_tee_out_thread, NULL);
        close(op[0]); close(ep[0]);
        close(g_saved_out_fd); close(g_saved_err_fd);
        tee_reset_fds();
        return -1;
    }
#endif
    g_tee_active = 1;
    return 0;
}

static void tee_stop(void)
{
    if (!g_tee_active) return;
    fflush(NULL);
#if defined(__WIIU__)
    g_tee_active = 0;
    tee_reset_fds();
    return;
#elif defined(_WIN32)
    if (g_saved_out_fd >= 0) _dup2(g_saved_out_fd, 1);
    if (g_saved_err_fd >= 0) _dup2(g_saved_err_fd, 2);
    if (g_tee_out_thread) {
        WaitForSingleObject(g_tee_out_thread, 5000);
        CloseHandle(g_tee_out_thread);
    }
    if (g_tee_err_thread) {
        WaitForSingleObject(g_tee_err_thread, 5000);
        CloseHandle(g_tee_err_thread);
    }
    if (g_tee_out_read >= 0) _close(g_tee_out_read);
    if (g_tee_err_read >= 0) _close(g_tee_err_read);
    if (g_saved_out_fd >= 0) _close(g_saved_out_fd);
    if (g_saved_err_fd >= 0) _close(g_saved_err_fd);
#else
    if (g_saved_out_fd >= 0) dup2(g_saved_out_fd, STDOUT_FILENO);
    if (g_saved_err_fd >= 0) dup2(g_saved_err_fd, STDERR_FILENO);
    pthread_join(g_tee_out_thread, NULL);
    pthread_join(g_tee_err_thread, NULL);
    if (g_tee_out_read >= 0) close(g_tee_out_read);
    if (g_tee_err_read >= 0) close(g_tee_err_read);
    if (g_saved_out_fd >= 0) close(g_saved_out_fd);
    if (g_saved_err_fd >= 0) close(g_saved_err_fd);
#endif
    g_tee_active = 0;
    tee_reset_fds();
}

int crash_report_tee_active(void)
{
    return g_tee_active;
}

void crash_report_sync_console(void)
{
    if (!g_tee_active) return;
    fflush(NULL);
    unsigned long long last = ring_total_bytes();
    int stable = 0;
    for (int i = 0; i < 200; i++) {
        crash_sleep_ms(10);
        unsigned long long now = ring_total_bytes();
        if (now == last) {
            if (++stable >= 8) break;
        } else {
            stable = 0;
            last = now;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* fault guard: Windows SEH / CRT signals and POSIX signals                  */
/* ------------------------------------------------------------------------- */

static volatile sig_atomic_t g_handling; /* crash handler recursion guard */

static char g_fault_kind[64] = "host-fault";
static char g_fault_summary[160] = "Host fault";
static char g_fault_detail[320] = "";
static int g_fault_exit_code = 139;

static const char *crash_signal_name(int sig)
{
    switch (sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGABRT: return "SIGABRT";
#ifdef SIGBUS
    case SIGBUS:  return "SIGBUS";
#endif
    case SIGFPE:  return "SIGFPE";
    case SIGILL:  return "SIGILL";
    default:      return "SIGNAL";
    }
}

static const char *crash_signal_summary(int sig)
{
    switch (sig) {
    case SIGSEGV: return "Segmentation fault (SIGSEGV)";
    case SIGABRT: return "Abort (SIGABRT)";
#ifdef SIGBUS
    case SIGBUS:  return "Bus error (SIGBUS)";
#endif
    case SIGFPE:  return "Arithmetic fault (SIGFPE)";
    case SIGILL:  return "Illegal instruction (SIGILL)";
    default:      return "Host signal";
    }
}

static int crash_signal_exit_code(int sig)
{
    switch (sig) {
    case SIGSEGV: return 139;
    case SIGABRT: return 134;
#ifdef SIGBUS
    case SIGBUS:  return 135;
#endif
    case SIGFPE:  return 136;
    case SIGILL:  return 132;
    default:      return 128 + sig;
    }
}

static void fill_signal_fault(int sig, int code, uintptr_t addr)
{
    snprintf(g_fault_kind, sizeof g_fault_kind, "%s",
             crash_signal_name(sig));
    snprintf(g_fault_summary, sizeof g_fault_summary, "%s",
             crash_signal_summary(sig));
    snprintf(g_fault_detail, sizeof g_fault_detail,
             "signal=%d code=%d address=0x%llX", sig, code,
             (unsigned long long)addr);
    g_fault_exit_code = crash_signal_exit_code(sig);
}

#ifdef _WIN32

static jmp_buf g_win_crt_jmp;
static volatile sig_atomic_t g_win_crt_armed;
static volatile sig_atomic_t g_win_crt_signo;

static void crash_crt_signal_handler(int sig)
{
    if (g_handling) _exit(128 + sig);
    if (!g_win_crt_armed) {
        signal(sig, SIG_DFL);
        raise(sig);
        _exit(128 + sig);
    }
    g_win_crt_signo = sig;
    g_win_crt_armed = 0;
    longjmp(g_win_crt_jmp, 1);
}

static int g_win_handlers_installed;

static void install_win_crt_handlers(void)
{
    if (g_win_handlers_installed) return;
    g_win_handlers_installed = 1;
    signal(SIGABRT, crash_crt_signal_handler);
    signal(SIGFPE, crash_crt_signal_handler);
    signal(SIGILL, crash_crt_signal_handler);
    signal(SIGSEGV, crash_crt_signal_handler);
}

static void crash_win_crt_run(void (*fn)(void *), void *arg)
{
    if (setjmp(g_win_crt_jmp) == 0) {
        g_win_crt_armed = 1;
        fn(arg);
        g_win_crt_armed = 0;
    } else {
        g_win_crt_armed = 0;
    }
}

#if defined(_MSC_VER)
static DWORD g_win_seh_code;
static uintptr_t g_win_seh_addr;
static int g_win_seh_is_av;
static ULONG_PTR g_win_seh_av_kind;
static ULONG_PTR g_win_seh_av_target;

static int crash_win_seh_filter(DWORD code, EXCEPTION_POINTERS *ep)
{
    g_win_seh_code = code;
    g_win_seh_addr = (ep && ep->ExceptionRecord)
        ? (uintptr_t)ep->ExceptionRecord->ExceptionAddress : 0;
    g_win_seh_is_av = 0;
    g_win_seh_av_kind = 0;
    g_win_seh_av_target = 0;
    if (ep && ep->ExceptionRecord &&
        code == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
        g_win_seh_is_av = 1;
        g_win_seh_av_kind = ep->ExceptionRecord->ExceptionInformation[0];
        g_win_seh_av_target = ep->ExceptionRecord->ExceptionInformation[1];
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static void fill_win_seh_fault(void)
{
    DWORD code = g_win_seh_code;
    const char *name = "EXCEPTION";
    const char *summary = "Windows exception";
    int exit_code = 139;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
        name = "EXCEPTION_ACCESS_VIOLATION";
        summary = "Access violation (0xC0000005)";
        exit_code = 139;
        break;
    case EXCEPTION_STACK_OVERFLOW:
        name = "EXCEPTION_STACK_OVERFLOW";
        summary = "Stack overflow (0xC00000FD)";
        exit_code = 139;
        break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
        name = "EXCEPTION_INT_DIVIDE_BY_ZERO";
        summary = "Integer divide by zero";
        exit_code = 136;
        break;
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
        name = "EXCEPTION_ILLEGAL_INSTRUCTION";
        summary = "Illegal instruction";
        exit_code = 132;
        break;
    case EXCEPTION_IN_PAGE_ERROR:
        name = "EXCEPTION_IN_PAGE_ERROR";
        summary = "In-page error";
        exit_code = 139;
        break;
    default:
        break;
    }
    snprintf(g_fault_kind, sizeof g_fault_kind, "%s", name);
    snprintf(g_fault_summary, sizeof g_fault_summary, "%s", summary);
    if (g_win_seh_is_av) {
        const char *op = g_win_seh_av_kind == 0 ? "read" :
                         (g_win_seh_av_kind == 8 ? "execute" : "write");
        snprintf(g_fault_detail, sizeof g_fault_detail,
                 "exception=0x%08lX address=0x%llX access=%s target=0x%llX",
                 (unsigned long)code,
                 (unsigned long long)g_win_seh_addr, op,
                 (unsigned long long)g_win_seh_av_target);
    } else {
        snprintf(g_fault_detail, sizeof g_fault_detail,
                 "exception=0x%08lX address=0x%llX",
                 (unsigned long)code,
                 (unsigned long long)g_win_seh_addr);
    }
    g_fault_exit_code = exit_code;
}
#endif /* _MSC_VER */

int crash_report_run_guarded(void (*fn)(void *), void *arg)
{
    if (!fn) return 0;
    install_win_crt_handlers();
    g_win_crt_signo = 0;
    g_win_crt_armed = 0;
#if defined(_MSC_VER)
    g_win_seh_code = 0;
    g_win_seh_is_av = 0;
    int seh_fault = 0;
    __try {
        crash_win_crt_run(fn, arg);
    } __except (crash_win_seh_filter(GetExceptionCode(),
                                     GetExceptionInformation())) {
        seh_fault = 1;
    }
    if (seh_fault) {
        fill_win_seh_fault();
        return 1;
    }
    if (g_win_crt_signo) {
        fill_signal_fault((int)g_win_crt_signo, 0, 0);
        return 2;
    }
    return 0;
#else
    crash_win_crt_run(fn, arg);
    if (g_win_crt_signo) {
        fill_signal_fault((int)g_win_crt_signo, 0, 0);
        return 2;
    }
    return 0;
#endif
}

#elif defined(__WIIU__)

int crash_report_run_guarded(void (*fn)(void *), void *arg)
{
    /* Wii U: no host signal/exception recovery; run the guest directly. */
    if (fn) fn(arg);
    return 0;
}

#else /* POSIX */

static char g_altstack_mem[64 * 1024];
static sigjmp_buf g_sig_jmp;
static volatile sig_atomic_t g_sig_armed;
static volatile sig_atomic_t g_sig_fault_signo;
static volatile sig_atomic_t g_sig_fault_code;
static volatile uintptr_t g_sig_fault_addr;
static volatile sig_atomic_t g_sig_pending_other;
static volatile sig_atomic_t g_sig_other_signo;
static volatile sig_atomic_t g_sig_other_code;
static volatile uintptr_t g_sig_other_addr;
static pthread_t g_main_thread;
static int g_sig_installed;

static void crash_signal_handler(int sig, siginfo_t *info, void *uctx)
{
    (void)uctx;
    if (g_handling) {
        static const char msg[] = "[CRASH] fault while handling crash\n";
        ssize_t ignored = write(STDERR_FILENO, msg, sizeof msg - 1);
        (void)ignored;
        _exit(128 + sig);
    }
    if (!g_sig_armed) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        sigaction(sig, &dfl, NULL);
        raise(sig);
        _exit(128 + sig);
    }
    int from_main = pthread_equal(pthread_self(), g_main_thread) != 0;
    if (sig == SIGUSR1) {
        if (!g_sig_pending_other) _exit(128 + SIGUSR1);
        g_sig_fault_signo = g_sig_other_signo;
        g_sig_fault_code = g_sig_other_code;
        g_sig_fault_addr = g_sig_other_addr;
        g_sig_pending_other = 0;
    } else if (!from_main) {
        /* A non-main thread faulted (for example audio/tick): record the
         * fault, ask the main thread to recover to its guarded frame, and
         * park this thread until the process exits.  Never show UI here. */
        g_sig_other_signo = sig;
        g_sig_other_code = info ? info->si_code : 0;
        g_sig_other_addr = (uintptr_t)(info ? info->si_addr : NULL);
        g_sig_pending_other = 1;
        pthread_kill(g_main_thread, SIGUSR1);
        for (;;) pause();
    } else {
        g_sig_fault_signo = sig;
        g_sig_fault_code = info ? info->si_code : 0;
        g_sig_fault_addr = (uintptr_t)(info ? info->si_addr : NULL);
        g_sig_pending_other = 0;
    }
    g_sig_armed = 0;
    siglongjmp(g_sig_jmp, 1);
}

static void install_posix_signal_handlers(void)
{
    if (g_sig_installed) return;
    g_sig_installed = 1;
    g_main_thread = pthread_self();
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = g_altstack_mem;
    ss.ss_size = sizeof g_altstack_mem;
    ss.ss_flags = 0;
    (void)sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    static const int sigs[] = {
        SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGUSR1
    };
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
        (void)sigaction(sigs[i], &sa, NULL);
}

int crash_report_run_guarded(void (*fn)(void *), void *arg)
{
    if (!fn) return 0;
    install_posix_signal_handlers();
    g_sig_fault_signo = 0;
    g_sig_fault_code = 0;
    g_sig_fault_addr = 0;
    g_sig_pending_other = 0;
    if (sigsetjmp(g_sig_jmp, 1) == 0) {
        g_sig_armed = 1;
        fn(arg);
        g_sig_armed = 0;
        return 0;
    }
    g_sig_armed = 0;
    fill_signal_fault((int)g_sig_fault_signo, (int)g_sig_fault_code,
                      g_sig_fault_addr);
    return 1;
}

#endif /* _WIN32 */

const char *crash_report_fault_kind(void) { return g_fault_kind; }
const char *crash_report_fault_summary(void) { return g_fault_summary; }
const char *crash_report_fault_detail(void) { return g_fault_detail; }
int crash_report_fault_exit_code(void) { return g_fault_exit_code; }

/* ------------------------------------------------------------------------- */
/* metadata, report formatting, GitHub URL                                   */
/* ------------------------------------------------------------------------- */

static char g_version[64] = "unknown";
static char g_settings[2048] = "(not configured)";
static char g_report_text[128 * 1024];
static char g_github_url[8192];
static char g_console_snapshot[CRASH_REPORT_RING_BYTES + 1];
static char g_last_kind[64] = "unknown";
static char g_last_summary[256] = "Unknown failure";
static char g_last_detail[512] = "";
static int g_console_truncated;
static unsigned long long g_console_total;

void crash_report_configure(const char *version, const char *settings_text)
{
    crash_detect_platform();
    if (!g_platform[0])
        snprintf(g_platform, sizeof g_platform, "unknown");
    if (version && *version)
        snprintf(g_version, sizeof g_version, "%s", version);
    if (settings_text)
        snprintf(g_settings, sizeof g_settings, "%s", settings_text);
}

static void report_timestamp(char *out, size_t cap)
{
    time_t now = time(NULL);
    struct tm tmv;
    int ok = 0;
#ifdef _WIN32
    ok = gmtime_s(&tmv, &now) == 0;
#else
    ok = gmtime_r(&now, &tmv) != NULL;
#endif
    if (ok)
        strftime(out, cap, "%Y-%m-%d %H:%M:%S UTC", &tmv);
    else
        snprintf(out, cap, "unknown");
}

struct AppendBuf {
    char *out;
    size_t cap;
    size_t pos;
};

static void appendf(struct AppendBuf *b, const char *fmt, ...)
{
    if (b->pos >= b->cap) return;
    size_t rem = b->cap - b->pos;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b->out + b->pos, rem, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= rem)
        b->pos = b->cap - 1;
    else
        b->pos += (size_t)n;
}

static void append_console_sanitized(struct AppendBuf *b, const char *text,
                                     size_t len)
{
    if (!text) return;
    for (size_t i = 0; i < len && b->pos + 1 < b->cap; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\n' || c == '\t') {
            b->out[b->pos++] = (char)c;
        } else if (c == '\r') {
            if (i + 1 < len && text[i + 1] == '\n')
                continue;
            b->out[b->pos++] = '\n';
        } else if (c < 0x20 || c == 0x7F) {
            b->out[b->pos++] = '.';
        } else {
            b->out[b->pos++] = (char)c;
        }
    }
    if (b->cap > 0) b->out[b->pos < b->cap ? b->pos : b->cap - 1] = '\0';
}

int crash_report_format_text(char *out, size_t out_cap,
                             const CrashReportInfo *info,
                             const char *console_text, size_t console_len,
                             int console_truncated,
                             unsigned long long console_total)
{
    if (!out || out_cap == 0) return -1;
    crash_detect_platform();
    if (!g_platform[0]) snprintf(g_platform, sizeof g_platform, "unknown");
    out[0] = '\0';
    struct AppendBuf b = { out, out_cap, 0 };
    char ts[64];
    report_timestamp(ts, sizeof ts);
    const char *kind = (info && info->kind && *info->kind) ? info->kind : "unknown";
    const char *summary = (info && info->summary && *info->summary) ? info->summary : "(none)";
    const char *detail = (info && info->detail) ? info->detail : "";
    int exit_code = info ? info->exit_code : 1;

    appendf(&b, "Lovelock crash report\n");
    appendf(&b, "=====================\n");
    appendf(&b, "Version: %s\n", g_version);
    appendf(&b, "Platform: %s\n", g_platform);
    appendf(&b, "Time: %s\n", ts);
    appendf(&b, "Kind: %s\n", kind);
    appendf(&b, "Summary: %s\n", summary);
    appendf(&b, "Exit code: %d\n", exit_code);
    if (detail && *detail) appendf(&b, "Detail: %s\n", detail);
    appendf(&b, "\nReport metadata:\n");
    appendf(&b, "  report_file=%s\n", CRASH_REPORT_FILE);
    appendf(&b, "  report_format=1\n");
    appendf(&b, "  console_capture_bytes=%llu\n", console_total);
    appendf(&b, "  console_buffer_bytes=%u\n", (unsigned)CRASH_REPORT_RING_BYTES);
    appendf(&b, "  console_truncated=%s\n", console_truncated ? "yes" : "no");
    appendf(&b, "  privacy=host metadata and console output only; no game file bytes or save contents\n");
    appendf(&b, "\nSettings:\n%s\n", g_settings);
    appendf(&b, "\nConsole output (control bytes shown as '.'):\n");
    appendf(&b, "----- BEGIN CONSOLE OUTPUT -----\n");
    append_console_sanitized(&b, console_text, console_len);
    if (b.pos > 0 && b.out[b.pos - 1] != '\n')
        appendf(&b, "\n");
    appendf(&b, "----- END CONSOLE OUTPUT -----\n");
    return (int)b.pos;
}

static void url_append_encoded(char *out, size_t cap, size_t *pos,
                               const char *text, size_t max_src,
                               int *truncated)
{
    static const char hex[] = "0123456789ABCDEF";
    if (truncated) *truncated = 0;
    for (size_t i = 0; i < max_src && text[i]; i++) {
        unsigned char c = (unsigned char)text[i];
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                         c == '.' || c == '~';
        size_t need = unreserved ? 1 : 3;
        if (*pos + need + 1 >= cap) {
            if (truncated) *truncated = 1;
            break;
        }
        if (unreserved) {
            out[(*pos)++] = (char)c;
        } else {
            out[(*pos)++] = '%';
            out[(*pos)++] = hex[(c >> 4) & 0xF];
            out[(*pos)++] = hex[c & 0xF];
        }
    }
    out[*pos] = '\0';
}

static void report_summary_line(const char *report_text, char *out,
                                size_t cap)
{
    out[0] = '\0';
    const char *p = report_text ? strstr(report_text, "Summary: ") : NULL;
    if (!p) return;
    p += strlen("Summary: ");
    size_t n = 0;
    while (*p && *p != '\n' && *p != '\r' && n + 1 < cap) {
        unsigned char c = (unsigned char)*p++;
        out[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = '\0';
}

static size_t find_substr(const char *hay, size_t hay_len, const char *needle)
{
    if (!hay || !needle) return (size_t)-1;
    size_t nl = strlen(needle);
    if (nl == 0 || nl > hay_len) return (size_t)-1;
    for (size_t i = 0; i + nl <= hay_len; i++)
        if (memcmp(hay + i, needle, nl) == 0) return i;
    return (size_t)-1;
}

/* Build a compact issue body (fits in a browser/ShellExecute-safe URL) with
 * the report header plus the tail of the captured console output.  The full
 * report is copied to the clipboard and written to work/crash_report.txt. */
static void build_issue_body(const char *report_text, char *body, size_t cap)
{
    body[0] = '\0';
    if (!report_text || cap < 64) return;
    size_t rlen = strlen(report_text);
    struct AppendBuf b = { body, cap, 0 };
    static const char meta_marker[] = "\nReport metadata:";
    size_t meta = find_substr(report_text, rlen, meta_marker);
    size_t header_len = (meta != (size_t)-1) ? meta : rlen;
    if (header_len > 420) header_len = 420;
    for (size_t i = 0; i < header_len; i++)
        if (b.pos + 1 < cap) body[b.pos++] = report_text[i];
    body[b.pos] = '\0';
    static const char begin_marker[] = "----- BEGIN CONSOLE OUTPUT -----\n";
    static const char end_marker[] = "----- END CONSOLE OUTPUT -----";
    size_t cbeg = find_substr(report_text, rlen, begin_marker);
    size_t cend = find_substr(report_text, rlen, end_marker);
    if (cbeg != (size_t)-1 && cend != (size_t)-1 && cend > cbeg) {
        size_t cs = cbeg + strlen(begin_marker);
        size_t ce = cend;
        size_t clen = ce - cs;
        size_t tail = clen > 420 ? 420 : clen;
        appendf(&b, "\nConsole output (most recent tail):\n");
        for (size_t i = ce - tail; i < ce && b.pos + 1 < cap; i++) {
            char c = report_text[i];
            if (c == '\r') continue;
            body[b.pos++] = c;
        }
        body[b.pos] = '\0';
    } else if (b.pos == 0) {
        size_t n = rlen < cap - 1 ? rlen : cap - 1;
        memcpy(body, report_text, n);
        body[n] = '\0';
        b.pos = n;
    }
    appendf(&b, "\nFull report: %s (also copied to clipboard)\n", CRASH_REPORT_FILE);
}

int crash_report_build_github_url(char *out, size_t out_cap,
                                  const char *report_text)
{
    if (!out || out_cap < 128) return -1;
    size_t url_limit = out_cap;
    if (url_limit > 1900) url_limit = 1900; /* safe for ShellExecute/browsers */
    char summary[128];
    report_summary_line(report_text, summary, sizeof summary);
    if (!summary[0]) snprintf(summary, sizeof summary, "Lovelock crashed");
    char title[192];
    snprintf(title, sizeof title, "Crash report: %.120s", summary);
    size_t pos = 0;
    int n = snprintf(out, url_limit, "%s?title=",
                     CRASH_REPORT_GITHUB_NEW_ISSUE_URL);
    if (n < 0 || (size_t)n >= url_limit) return -1;
    pos = (size_t)n;
    url_append_encoded(out, url_limit, &pos, title, strlen(title), NULL);
    n = snprintf(out + pos, url_limit - pos, "&body=");
    if (n < 0 || (size_t)n >= url_limit - pos) return -1;
    pos += (size_t)n;

    char body[2048];
    build_issue_body(report_text, body, sizeof body);
    size_t body_cap = url_limit > 96 ? url_limit - 96 : url_limit;
    int truncated = 0;
    url_append_encoded(out, body_cap, &pos, body, strlen(body), &truncated);
    if (truncated) {
        url_append_encoded(out, url_limit, &pos,
                           "\n...[truncated; use Copy report for full text]",
                           (size_t)-1, NULL);
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* actions and platform clipboard / browser                                  */
/* ------------------------------------------------------------------------- */

static CrashReportHooks g_hooks;

void crash_report_set_hooks(const CrashReportHooks *hooks)
{
    if (hooks) g_hooks = *hooks;
    else memset(&g_hooks, 0, sizeof g_hooks);
}

static int platform_copy_clipboard(const char *text)
{
#ifdef _WIN32
    if (!text) return -1;
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1,
                                   NULL, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (wlen <= 0) {
        cp = CP_ACP;
        flags = 0;
        wlen = MultiByteToWideChar(cp, flags, text, -1, NULL, 0);
    }
    if (wlen <= 0) return -1;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)wlen * sizeof(WCHAR));
    if (!h) return -1;
    WCHAR *w = (WCHAR *)GlobalLock(h);
    if (!w) { GlobalFree(h); return -1; }
    if (MultiByteToWideChar(cp, flags, text, -1, w, wlen) <= 0) {
        GlobalUnlock(h);
        GlobalFree(h);
        return -1;
    }
    GlobalUnlock(h);
    if (!OpenClipboard(NULL)) { GlobalFree(h); return -1; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, h)) {
        CloseClipboard();
        GlobalFree(h);
        return -1;
    }
    CloseClipboard();
    return 0;
#elif defined(SIMEARTH_USE_SDL2) && !defined(_WIN32) && !defined(__WIIU__)
    if (!text) return -1;
    return SDL_SetClipboardText(text) == 0 ? 0 : -1;
#else
    (void)text;
    return -1;
#endif
}

static int platform_open_url(const char *url)
{
#ifdef _WIN32
    if (!url) return -1;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, url, -1, NULL, 0);
    if (wlen <= 0) return -1;
    WCHAR *w = (WCHAR *)malloc((size_t)wlen * sizeof(WCHAR));
    if (!w) return -1;
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, w, wlen) <= 0) {
        free(w);
        return -1;
    }
    HINSTANCE rc = ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
    return ((INT_PTR)rc > 32) ? 0 : -1;
#elif defined(__WIIU__)
    (void)url;
    return -1;
#elif defined(SIMEARTH_USE_SDL2) && !defined(_WIN32)
#if SDL_VERSION_ATLEAST(2, 0, 14)
    if (!url) return -1;
    return SDL_OpenURL(url) == 0 ? 0 : -1;
#else
    (void)url;
    return -1;
#endif
#else
    if (!url) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
    return pid > 0 ? 0 : -1;
#endif
}

int crash_report_perform_action(int action, const char *report_text,
                                const char *github_url)
{
    if (action == CRASH_ACTION_COPY) {
        if (!report_text) return -1;
        if (g_hooks.copy) return g_hooks.copy(g_hooks.user, report_text);
        return platform_copy_clipboard(report_text);
    }
    if (action == CRASH_ACTION_OPEN_GITHUB) {
        char urlbuf[sizeof g_github_url];
        const char *url = github_url;
        if (!url || !*url) {
            if (crash_report_build_github_url(urlbuf, sizeof urlbuf,
                                              report_text) != 0)
                return -1;
            url = urlbuf;
        }
        /* Copy the full report first so the user can paste it if the
         * prefilled URL body was truncated.  Nothing is submitted. */
        if (report_text) {
            if (g_hooks.copy) (void)g_hooks.copy(g_hooks.user, report_text);
            else (void)platform_copy_clipboard(report_text);
        }
        if (g_hooks.open_url) return g_hooks.open_url(g_hooks.user, url);
        return platform_open_url(url);
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* platform error window                                                     */
/* ------------------------------------------------------------------------- */

static const char *g_ui_report_text;
static const char *g_ui_github_url;

#ifdef _WIN32

static HWND g_crash_hwnd;
static HWND g_crash_edit;
static HWND g_crash_status;
static HWND g_crash_btn_copy;
static HWND g_crash_btn_open;
static HWND g_crash_btn_close;
static HFONT g_crash_edit_font;
static HFONT g_crash_ui_font;

#define CRASH_ID_COPY 1001
#define CRASH_ID_OPEN 1002
#define CRASH_ID_CLOSE 1003

static WCHAR *win_wide_from_utf8(const char *s)
{
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) {
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, s, -1, NULL, 0);
    }
    if (n <= 0) return NULL;
    WCHAR *w = (WCHAR *)malloc((size_t)n * sizeof(WCHAR));
    if (!w) return NULL;
    if (MultiByteToWideChar(cp, flags, s, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static void win_crash_layout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 520) w = 520;
    if (h < 360) h = 360;
    int margin = 12;
    int label_h = 42;
    int status_h = 22;
    int btn_h = 30;
    int edit_top = margin + label_h;
    int edit_h = h - edit_top - margin - btn_h - status_h - 8;
    if (edit_h < 80) edit_h = 80;
    if (g_crash_edit)
        MoveWindow(g_crash_edit, margin, edit_top, w - 2 * margin, edit_h, TRUE);
    int status_top = edit_top + edit_h + 4;
    if (g_crash_status)
        MoveWindow(g_crash_status, margin, status_top, w - 2 * margin,
                   status_h, TRUE);
    int btn_top = h - margin - btn_h;
    int x = margin;
    if (g_crash_btn_copy)
        MoveWindow(g_crash_btn_copy, x, btn_top, 140, btn_h, TRUE);
    x += 140 + 8;
    if (g_crash_btn_open)
        MoveWindow(g_crash_btn_open, x, btn_top, 200, btn_h, TRUE);
    if (g_crash_btn_close)
        MoveWindow(g_crash_btn_close, w - margin - 100, btn_top, 100, btn_h, TRUE);
}

static LRESULT CALLBACK crash_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == CRASH_ID_COPY) {
            int rc = crash_report_perform_action(CRASH_ACTION_COPY,
                                                 g_ui_report_text,
                                                 g_ui_github_url);
            SetWindowTextW(g_crash_status,
                rc == 0 ? L"Report copied to clipboard."
                        : L"Could not copy to clipboard; select the text and copy it manually.");
            return 0;
        }
        if (id == CRASH_ID_OPEN) {
            int rc = crash_report_perform_action(CRASH_ACTION_OPEN_GITHUB,
                                                 g_ui_report_text,
                                                 g_ui_github_url);
            SetWindowTextW(g_crash_status,
                rc == 0 ? L"Opened GitHub issue page. Full report copied to clipboard; paste it if the issue body is truncated."
                        : L"Could not open browser; use Copy report and open github.com/nicholasgower/Lovelock/issues/new manually.");
            return 0;
        }
        if (id == CRASH_ID_CLOSE || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_SIZE:
        win_crash_layout(hwnd);
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static int show_platform_crash_ui(const char *report_text,
                                  const char *report_path,
                                  const char *github_url)
{
    (void)report_path;
    g_ui_report_text = report_text;
    g_ui_github_url = github_url;
    g_crash_hwnd = NULL;
    g_crash_edit = NULL;
    g_crash_status = NULL;
    g_crash_btn_copy = NULL;
    g_crash_btn_open = NULL;
    g_crash_btn_close = NULL;
    g_crash_edit_font = NULL;
    g_crash_ui_font = NULL;

    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = crash_wndproc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LovelockCrashWindow";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT wr = { 0, 0, 900, 620 };
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    g_crash_hwnd = CreateWindowExW(0, L"LovelockCrashWindow",
                                   L"Lovelock - Crash Report",
                                   style, sx, sy, ww, wh,
                                   NULL, NULL, inst, NULL);
    if (!g_crash_hwnd) return -1;

    g_crash_ui_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_crash_edit_font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!g_crash_ui_font) g_crash_ui_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (!g_crash_edit_font) g_crash_edit_font = g_crash_ui_font;

    HWND label = CreateWindowExW(0, L"STATIC",
        L"Lovelock encountered a fatal error. The report below includes the console output and host settings.\r\n"
        L"Copy it or open a GitHub issue to submit it yourself; nothing is submitted automatically.",
        WS_CHILD | WS_VISIBLE, 12, 12, 860, 38, g_crash_hwnd, NULL, inst, NULL);
    WCHAR *wreport = win_wide_from_utf8(report_text ? report_text : "");
    g_crash_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT",
        wreport ? wreport : L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
        ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL |
        WS_TABSTOP,
        12, 56, 860, 480, g_crash_hwnd, NULL, inst, NULL);
    free(wreport);
    if (g_crash_edit)
        SendMessageW(g_crash_edit, EM_SETLIMITTEXT, (WPARAM)0x7FFFFFFE, 0);
    g_crash_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                                     12, 540, 860, 22, g_crash_hwnd, NULL,
                                     inst, NULL);
    g_crash_btn_copy = CreateWindowExW(0, L"BUTTON", L"Copy report",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        12, 568, 140, 30, g_crash_hwnd, (HMENU)(INT_PTR)CRASH_ID_COPY,
        inst, NULL);
    g_crash_btn_open = CreateWindowExW(0, L"BUTTON", L"Open GitHub Issue",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        160, 568, 200, 30, g_crash_hwnd, (HMENU)(INT_PTR)CRASH_ID_OPEN,
        inst, NULL);
    g_crash_btn_close = CreateWindowExW(0, L"BUTTON", L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        788, 568, 100, 30, g_crash_hwnd, (HMENU)(INT_PTR)CRASH_ID_CLOSE,
        inst, NULL);
    HWND controls[] = { label, g_crash_edit, g_crash_status,
                        g_crash_btn_copy, g_crash_btn_open, g_crash_btn_close };
    for (size_t i = 0; i < sizeof controls / sizeof controls[0]; i++) {
        if (!controls[i]) continue;
        SendMessageW(controls[i], WM_SETFONT,
                     (WPARAM)(i == 1 ? g_crash_edit_font : g_crash_ui_font),
                     TRUE);
    }
    win_crash_layout(g_crash_hwnd);
    ShowWindow(g_crash_hwnd, SW_SHOW);
    UpdateWindow(g_crash_hwnd);
    SetForegroundWindow(g_crash_hwnd);
    if (g_crash_edit) SetFocus(g_crash_edit);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_crash_edit_font && g_crash_edit_font != g_crash_ui_font &&
        g_crash_edit_font != (HFONT)GetStockObject(DEFAULT_GUI_FONT))
        DeleteObject(g_crash_edit_font);
    if (g_crash_ui_font && g_crash_ui_font != (HFONT)GetStockObject(DEFAULT_GUI_FONT))
        DeleteObject(g_crash_ui_font);
    g_crash_edit_font = NULL;
    g_crash_ui_font = NULL;
    return 0;
}

#elif defined(SIMEARTH_USE_SDL2) && !defined(_WIN32) && !defined(__WIIU__)

#define CRASH_SDL_W 960
#define CRASH_SDL_H 640
#define CRASH_SDL_MARGIN 16
#define CRASH_SDL_CHAR_W 8
#define CRASH_SDL_CHAR_H 8
#define CRASH_SDL_MAX_LINES 8192

struct CrashSdlLine { int off; int len; };
static uint32_t g_sdl_ui_pixels[CRASH_SDL_W * CRASH_SDL_H];
static struct CrashSdlLine g_sdl_lines[CRASH_SDL_MAX_LINES];
static int g_sdl_line_count;
static int g_sdl_cols;

static void sdl_fill_rect(int x, int y, int w, int h, uint32_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > CRASH_SDL_W) w = CRASH_SDL_W - x;
    if (y + h > CRASH_SDL_H) h = CRASH_SDL_H - y;
    for (int yy = y; yy < y + h; yy++) {
        uint32_t *row = &g_sdl_ui_pixels[yy * CRASH_SDL_W];
        for (int xx = x; xx < x + w; xx++) row[xx] = color;
    }
}

static void sdl_draw_char(int x, int y, unsigned char ch, uint32_t color)
{
    if (y < 0 || y + 8 > CRASH_SDL_H || x < 0 || x + 8 > CRASH_SDL_W) return;
    for (int row = 0; row < 8; row++) {
        uint8_t bits = font8x8_cp437[ch][row];
        uint32_t *p = &g_sdl_ui_pixels[(y + row) * CRASH_SDL_W + x];
        for (int col = 0; col < 8; col++)
            if (bits & (0x80u >> col)) p[col] = color;
    }
}

static void sdl_draw_text(int x, int y, const char *s, int len, uint32_t color)
{
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c >= 0x7F) c = '.';
        sdl_draw_char(x + i * CRASH_SDL_CHAR_W, y, c, color);
    }
}

static void sdl_wrap_report(const char *text)
{
    g_sdl_line_count = 0;
    g_sdl_cols = (CRASH_SDL_W - 2 * CRASH_SDL_MARGIN) / CRASH_SDL_CHAR_W;
    if (g_sdl_cols < 8) g_sdl_cols = 8;
    if (!text) return;
    int i = 0;
    while (text[i] && g_sdl_line_count < CRASH_SDL_MAX_LINES) {
        int start = i;
        int len = 0;
        while (text[i] && text[i] != '\n' && text[i] != '\r' &&
               len < g_sdl_cols) {
            i++;
            len++;
        }
        g_sdl_lines[g_sdl_line_count].off = start;
        g_sdl_lines[g_sdl_line_count].len = len;
        g_sdl_line_count++;
        if (text[i] == '\r' && text[i + 1] == '\n') i += 2;
        else if (text[i] == '\n' || text[i] == '\r') i++;
    }
}

static int sdl_show_platform_crash_ui(const char *report_text,
                                      const char *report_path,
                                      const char *github_url)
{
    (void)report_path;
    int sdl_was_init = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (!sdl_was_init) {
        if (sdl_video_start() != 0) return -1;
    }
    SDL_Window *win = SDL_CreateWindow("Lovelock - Crash Report",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        CRASH_SDL_W, CRASH_SDL_H, SDL_WINDOW_SHOWN);
    if (!win) {
        if (!sdl_was_init) SDL_Quit();
        return -1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, 0);
    SDL_Texture *tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, CRASH_SDL_W, CRASH_SDL_H) : NULL;
    if (!ren || !tex) {
        if (tex) SDL_DestroyTexture(tex);
        if (ren) SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        if (!sdl_was_init) SDL_Quit();
        return -1;
    }
    sdl_wrap_report(report_text);
    int header_h = 28;
    int footer_h = 76;
    int rows = (CRASH_SDL_H - header_h - footer_h) / CRASH_SDL_CHAR_H;
    if (rows < 4) rows = 4;
    int max_scroll = g_sdl_line_count > rows ? g_sdl_line_count - rows : 0;
    int scroll = 0;
    char status[256] = "Copy report or open a GitHub issue; nothing is submitted automatically.";
    int running = 1;
    int dirty = 1;

    const int btn_y = CRASH_SDL_H - 44;
    const int btn_h = 30;
    const SDL_Rect btn_copy = { 16, btn_y, 140, btn_h };
    const SDL_Rect btn_open = { 168, btn_y, 200, btn_h };
    const SDL_Rect btn_close = { CRASH_SDL_W - 116, btn_y, 100, btn_h };
    int last_scroll = -1;
    (void)last_scroll;

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT:
                running = 0;
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) running = 0;
                break;
            case SDL_KEYDOWN:
                switch (ev.key.keysym.sym) {
                case SDLK_ESCAPE: running = 0; break;
                case SDLK_UP: if (scroll > 0) scroll--; break;
                case SDLK_DOWN: if (scroll < max_scroll) scroll++; break;
                case SDLK_PAGEUP: scroll -= rows; break;
                case SDLK_PAGEDOWN: scroll += rows; break;
                case SDLK_HOME: scroll = 0; break;
                case SDLK_END: scroll = max_scroll; break;
                case SDLK_c:
                    if (ev.key.keysym.mod & KMOD_CTRL) {
                        int rc = crash_report_perform_action(CRASH_ACTION_COPY,
                                                             g_ui_report_text,
                                                             g_ui_github_url);
                        snprintf(status, sizeof status, "%s",
                            rc == 0 ? "Report copied to clipboard."
                                    : "Could not copy to clipboard.");
                    }
                    break;
                default: break;
                }
                if (scroll < 0) scroll = 0;
                if (scroll > max_scroll) scroll = max_scroll;
                dirty = 1;
                break;
            case SDL_MOUSEWHEEL:
                scroll -= ev.wheel.y * 3;
                if (scroll < 0) scroll = 0;
                if (scroll > max_scroll) scroll = max_scroll;
                dirty = 1;
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    int mx = ev.button.x, my = ev.button.y;
                    if (mx >= btn_copy.x && mx < btn_copy.x + btn_copy.w &&
                        my >= btn_copy.y && my < btn_copy.y + btn_copy.h) {
                        int rc = crash_report_perform_action(CRASH_ACTION_COPY,
                                                             g_ui_report_text,
                                                             g_ui_github_url);
                        snprintf(status, sizeof status, "%s",
                            rc == 0 ? "Report copied to clipboard."
                                    : "Could not copy to clipboard.");
                        dirty = 1;
                    } else if (mx >= btn_open.x && mx < btn_open.x + btn_open.w &&
                               my >= btn_open.y && my < btn_open.y + btn_open.h) {
                        int rc = crash_report_perform_action(CRASH_ACTION_OPEN_GITHUB,
                                                             g_ui_report_text,
                                                             g_ui_github_url);
                        snprintf(status, sizeof status, "%s",
                            rc == 0 ? "Opened GitHub issue page; full report copied to clipboard."
                                    : "Could not open browser; use Copy report.");
                        dirty = 1;
                    } else if (mx >= btn_close.x && mx < btn_close.x + btn_close.w &&
                               my >= btn_close.y && my < btn_close.y + btn_close.h) {
                        running = 0;
                    }
                }
                break;
            default: break;
            }
        }
        if (!dirty) {
            SDL_Delay(10);
            continue;
        }
        for (int i = 0; i < CRASH_SDL_W * CRASH_SDL_H; i++)
            g_sdl_ui_pixels[i] = 0xFFF2F2F2u;
        sdl_fill_rect(0, 0, CRASH_SDL_W, header_h, 0xFF203040u);
        sdl_draw_text(CRASH_SDL_MARGIN, 8, "Lovelock - Crash Report", 23,
                      0xFFFFFFFFu);
        for (int r = 0; r < rows; r++) {
            int li = scroll + r;
            if (li < 0 || li >= g_sdl_line_count) break;
            const struct CrashSdlLine *ln = &g_sdl_lines[li];
            sdl_draw_text(CRASH_SDL_MARGIN, header_h + r * CRASH_SDL_CHAR_H,
                          report_text + ln->off, ln->len, 0xFF101010u);
        }
        sdl_draw_text(CRASH_SDL_MARGIN, CRASH_SDL_H - 64, status,
                      (int)strlen(status), 0xFF303030u);
        sdl_fill_rect(btn_copy.x, btn_copy.y, btn_copy.w, btn_copy.h, 0xFFD0D0D0u);
        sdl_fill_rect(btn_open.x, btn_open.y, btn_open.w, btn_open.h, 0xFFD0D0D0u);
        sdl_fill_rect(btn_close.x, btn_close.y, btn_close.w, btn_close.h, 0xFFD0D0D0u);
        sdl_draw_text(btn_copy.x + 14, btn_copy.y + 11, "Copy report", 11, 0xFF000000u);
        sdl_draw_text(btn_open.x + 14, btn_open.y + 11, "Open GitHub Issue", 17, 0xFF000000u);
        sdl_draw_text(btn_close.x + 26, btn_close.y + 11, "Close", 5, 0xFF000000u);
        SDL_UpdateTexture(tex, NULL, g_sdl_ui_pixels, CRASH_SDL_W * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        dirty = 0;
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    if (!sdl_was_init) SDL_Quit();
    return 0;
}

#else

static int show_platform_crash_ui(const char *report_text,
                                  const char *report_path,
                                  const char *github_url)
{
    (void)report_text;
    (void)report_path;
    (void)github_url;
    return -1;
}

#endif

static int crash_platform_ui_available(void)
{
#if defined(_WIN32)
    return 1;
#elif defined(SIMEARTH_USE_SDL2) && !defined(_WIN32) && !defined(__WIIU__)
    return 1;
#else
    return 0;
#endif
}

/* ------------------------------------------------------------------------- */
/* report file writing and top-level handling                                */
/* ------------------------------------------------------------------------- */

static int write_report_file(const char *path, const char *data, size_t len)
{
#ifdef __WIIU__
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    return w == len ? 0 : -1;
#elif defined(_WIN32)
    int fd = _open(path, _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        int w = _write(fd, data + off, (unsigned)(len - off));
        if (w <= 0) break;
        off += (size_t)w;
    }
    _close(fd);
    return off == len ? 0 : -1;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    close(fd);
    return off == len ? 0 : -1;
#endif
}

static int buffer_contains(const char *buf, size_t len, const char *needle)
{
    if (!buf || !needle) return 0;
    size_t nl = strlen(needle);
    if (nl == 0 || nl > len) return 0;
    for (size_t i = 0; i + nl <= len; i++)
        if (memcmp(buf + i, needle, nl) == 0) return 1;
    return 0;
}

static int crash_handle(const char *kind, const char *summary,
                        const char *detail, int exit_code)
{
    if (g_handling) {
        fprintf(stderr, "[CRASH] nested crash ignored (recursion guard)\n");
        fflush(stderr);
        return exit_code;
    }
    g_handling = 1;
    snprintf(g_last_kind, sizeof g_last_kind, "%s",
             (kind && *kind) ? kind : "unknown");
    snprintf(g_last_summary, sizeof g_last_summary, "%s",
             (summary && *summary) ? summary : "Unknown failure");
    snprintf(g_last_detail, sizeof g_last_detail, "%s",
             (detail && *detail) ? detail : "");

    /* Test-only nested crash injection: verifies the recursion guard in a
     * real process without risking re-entrant UI/allocation work. */
    if (crash_report_test_requested("recursion")) {
        crash_report_handle_fatal("nested-test", "recursive crash test",
                                  exit_code);
    }

    crash_report_sync_console();
    size_t console_len = ring_snapshot(g_console_snapshot,
                                       sizeof g_console_snapshot,
                                       &g_console_truncated,
                                       &g_console_total);
    CrashReportInfo info;
    info.kind = g_last_kind;
    info.summary = g_last_summary;
    info.detail = g_last_detail;
    info.exit_code = exit_code;
    if (crash_report_format_text(g_report_text, sizeof g_report_text, &info,
                                 g_console_snapshot, console_len,
                                 g_console_truncated, g_console_total) < 0) {
        snprintf(g_report_text, sizeof g_report_text,
                 "Lovelock crash report\nKind: %s\nSummary: %s\nExit code: %d\n",
                 g_last_kind, g_last_summary, exit_code);
    }
    crash_mkdir_work();
    (void)write_report_file(CRASH_REPORT_FILE, g_report_text,
                            strlen(g_report_text));
    (void)crash_report_build_github_url(g_github_url, sizeof g_github_url,
                                        g_report_text);

    int ui_shown = 0;
    if (g_hooks.show) {
        int action = CRASH_ACTION_NONE;
        int rc = g_hooks.show(g_hooks.user, g_report_text, CRASH_REPORT_FILE,
                              g_github_url, &action);
        if (rc == 0) {
            ui_shown = 1;
            if (action != CRASH_ACTION_NONE)
                (void)crash_report_perform_action(action, g_report_text,
                                                  g_github_url);
        }
    } else if (!crash_is_headless() && crash_platform_ui_available()) {
        g_ui_report_text = g_report_text;
        g_ui_github_url = g_github_url;
#if defined(_WIN32)
        ui_shown = show_platform_crash_ui(g_report_text, CRASH_REPORT_FILE,
                                          g_github_url) == 0;
#elif defined(SIMEARTH_USE_SDL2) && !defined(_WIN32) && !defined(__WIIU__)
        ui_shown = sdl_show_platform_crash_ui(g_report_text, CRASH_REPORT_FILE,
                                              g_github_url) == 0;
#endif
    }

    /* Stop the console tee now that the report snapshot is complete so the
     * headless marker/exit path uses the original console directly. */
    tee_stop();
    if (!ui_shown) {
        fprintf(stderr, "[CRASH] %s: %s (exit code %d)\n",
                g_last_kind, g_last_summary, exit_code);
        fprintf(stderr, "[CRASH] report written to %s\n", CRASH_REPORT_FILE);
        fflush(stderr);
    }
    g_handling = 0;
    return exit_code;
}

int crash_report_handle_fatal(const char *kind, const char *summary,
                              int exit_code)
{
    return crash_handle(kind, summary, "", exit_code);
}

int crash_report_handle_host_fault(void)
{
    return crash_handle("host-fault", g_fault_summary, g_fault_detail,
                        g_fault_exit_code ? g_fault_exit_code : 139);
}

int crash_report_handle_validation_failure(const char *summary)
{
    return crash_handle("runtime-validation",
                        (summary && *summary) ? summary
                                              : "Fatal runtime validation failure",
                        "", 1);
}

void crash_report_classify_guest_exit(int exit_code, char *kind,
                                      size_t kind_cap, char *summary,
                                      size_t summary_cap)
{
    crash_report_sync_console();    /* the last lines name the error */
    size_t len = ring_snapshot(g_console_snapshot,
                               sizeof g_console_snapshot, NULL, NULL);
    const char *k = "guest-exit";
    char sum[256];
    if (buffer_contains(g_console_snapshot, len, "R6000") ||
        buffer_contains(g_console_snapshot, len, "stack overflow")) {
        k = "guest-runtime";
        snprintf(sum, sizeof sum, "Guest runtime error R6000 - stack overflow");
    } else if (buffer_contains(g_console_snapshot, len, "R6001") ||
               buffer_contains(g_console_snapshot, len, "null pointer")) {
        k = "guest-runtime";
        snprintf(sum, sizeof sum,
                 "Guest runtime error R6001 - null pointer assignment");
    } else if (buffer_contains(g_console_snapshot, len, "run-time error")) {
        k = "guest-runtime";
        snprintf(sum, sizeof sum, "Guest runtime error");
    } else if (buffer_contains(g_console_snapshot, len, "[OVL] ERROR") ||
               buffer_contains(g_console_snapshot, len, "[RES] ERROR") ||
               buffer_contains(g_console_snapshot, len, "[CFG] ERROR")) {
        k = "runtime-validation";
        snprintf(sum, sizeof sum, "Fatal runtime validation failure");
    } else {
        snprintf(sum, sizeof sum,
                 "Guest terminated with DOS exit code %d", exit_code);
    }
    if (kind && kind_cap) snprintf(kind, kind_cap, "%s", k);
    if (summary && summary_cap) snprintf(summary, summary_cap, "%s", sum);
}

int crash_report_console_contains(const char *text)
{
    crash_report_sync_console();
    size_t len = ring_snapshot(g_console_snapshot, sizeof g_console_snapshot,
                               NULL, NULL);
    return buffer_contains(g_console_snapshot, len, text);
}

const char *crash_report_last_report_path(void) { return CRASH_REPORT_FILE; }
const char *crash_report_last_report_text(void) { return g_report_text; }
const char *crash_report_last_github_url(void) { return g_github_url; }

/* ------------------------------------------------------------------------- */
/* install / shutdown and test-only fault injection                          */
/* ------------------------------------------------------------------------- */

int crash_report_install(void)
{
    crash_detect_platform();
    if (!g_platform[0])
        snprintf(g_platform, sizeof g_platform, "unknown");
    crash_locks_init();
#ifdef _WIN32
    install_win_crt_handlers();
#elif !defined(__WIIU__)
    install_posix_signal_handlers();
#endif
    if (!g_tee_active) (void)tee_start();
    return 0;
}

void crash_report_shutdown(void)
{
    tee_stop();
}

int crash_report_test_requested(const char *name)
{
    const char *t = getenv("SIMEARTH_CRASH_TEST");
    if (!t || !*t || !name || !*name) return 0;
    size_t n = strlen(name);
    return strncmp(t, name, n) == 0 && (t[n] == '\0' || t[n] == ':');
}

void crash_report_test_hook_guest(void)
{
    crash_report_test_crash(getenv("SIMEARTH_CRASH_TEST"));
}

void crash_report_test_crash(const char *t)
{
    if (!t || !*t) return;
    if (!strcmp(t, "segv") || !strcmp(t, "recursion")) {
        volatile int *p = (volatile int *)(uintptr_t)0;
        *p = 1;
    } else if (!strcmp(t, "abort")) {
        abort();
    } else if (!strcmp(t, "fpe")) {
        raise(SIGFPE);
    } else if (!strcmp(t, "ill")) {
        raise(SIGILL);
    } else if (!strcmp(t, "r6000")) {
        fputs("run-time error R6000 - stack overflow\n", stdout);
        fflush(stdout);
        sim_terminate(255);
    } else if (!strcmp(t, "r6001")) {
        fputs("run-time error R6001 - null pointer assignment\n", stdout);
        fflush(stdout);
        sim_terminate(255);
    } else if (strncmp(t, "guest_exit", 10) == 0) {
        int code = 7;
        if (t[10] == ':' && t[11]) {
            int v = atoi(t + 11);
            if (v > 0 && v < 256) code = v;
        }
        printf("synthetic guest DOS exit %d\n", code);
        fflush(stdout);
        sim_terminate(code);
    }
}
