/* open_handoff.c - see open_handoff.h.
 *
 * Message: MAGIC and the path.  Answer: "OK" or "NO".  The path counts only once the
 * answer was sent: a sender that gave up has started a game of its own. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "open_handoff.h"

#include "host_path.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define MAGIC "LOVELOCK-OPEN 1\n"
#define MAGIC_N (sizeof MAGIC - 1)
#define MESSAGE_MAX (MAGIC_N + HOST_PATH_MAX)
#define POLL_MS 50ull
#define RETRY_MS 5000ull        /* another process has the name */
#define CLIENT_MS 2000ull       /* for a sender that says nothing */

static int good_name(const char *name)
{
    size_t n = strlen(name);
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)name[i]) && name[i] != '-' && name[i] != '_') return 0;
    return n > 0 && n <= 48;
}

#ifndef __WIIU__
static size_t make_message(const char *path, char *out)
{
    size_t n = strlen(path);
    if (!n || n >= HOST_PATH_MAX) return 0;
    memcpy(out, MAGIC, MAGIC_N);
    memcpy(out + MAGIC_N, path, n);
    return MAGIC_N + n;
}

static int read_message(const char *msg, size_t n, char *path, size_t path_n)
{
    if (n <= MAGIC_N || n - MAGIC_N >= path_n || memcmp(msg, MAGIC, MAGIC_N) ||
        memchr(msg, 0, n)) return 0;
    memcpy(path, msg + MAGIC_N, n - MAGIC_N);
    path[n - MAGIC_N] = '\0';
    return host_path_is_rooted(path);
}
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS 8
#endif

static struct {
    char name[64];
    HANDLE pipe;                /* NULL = none */
    enum { IDLE, CONNECTED, ANSWERED } state;
    unsigned long long next, deadline;
} g;

void open_handoff_default_name(char *out, size_t n)
{
    wchar_t user[260] = L"";
    DWORD session = 0;
    unsigned long long hash = 14695981039346656037ull;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    GetEnvironmentVariableW(L"USERPROFILE", user, 260);
    for (const wchar_t *p = user; *p; p++) hash = (hash ^ *p) * 1099511628211ull;
    snprintf(out, n, "%lu-%016llx", (unsigned long)session, hash);
}

static void pipe_name(const char *name, wchar_t *out)
{
    size_t i = wcslen(wcscpy(out, L"\\\\.\\pipe\\Lovelock-open-"));
    while (*name) out[i++] = (wchar_t)*name++;
    out[i] = 0;
}

int open_handoff_send(const char *name, const char *path)
{
    static char msg[MESSAGE_MAX];
    wchar_t pipe[96];
    size_t n = make_message(path, msg);
    if (!n || !good_name(name)) return 0;
    pipe_name(name, pipe);
    unsigned long long end = GetTickCount64() + OPEN_HANDOFF_WAIT_MS;
    HANDLE h;
    /* Identification only: whoever owns the pipe cannot act as this user. */
    while ((h = CreateFileW(pipe, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL)) ==
           INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() >= end) return 0;
        Sleep(20);
    }
    ULONG server = 0;
    if (GetNamedPipeServerProcessId(h, &server)) AllowSetForegroundWindow(server);
    DWORD done = 0, there = 0;
    int ok = WriteFile(h, msg, (DWORD)n, &done, NULL) && done == n;
    char answer[2] = "";
    while (ok && PeekNamedPipe(h, NULL, 0, NULL, &there, NULL) && there < 2 &&
           GetTickCount64() < end) Sleep(10);
    ok = ok && there >= 2 && ReadFile(h, answer, 2, &done, NULL) && done == 2 &&
         !memcmp(answer, "OK", 2);
    CloseHandle(h);
    return ok;
}

static void hang_up(void)
{
    DisconnectNamedPipe(g.pipe);
    g.state = IDLE;
}

int open_handoff_poll(int accept_it, char *path, size_t path_n)
{
    static char msg[MESSAGE_MAX];
    unsigned long long now = GetTickCount64();
    DWORD n = 0;
    if (!g.name[0] || now < g.next) return 0;
    g.next = now + POLL_MS;
    if (!g.pipe) {
        wchar_t name[96];
        pipe_name(g.name, name);
        HANDLE h = CreateNamedPipeW(name,
                                    PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE |
                                    PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                    1, 64, MESSAGE_MAX, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            g.next = now + RETRY_MS;
            return 0;
        }
        g.pipe = h;
        g.state = IDLE;
    }
    if (g.state == IDLE) {
        if (ConnectNamedPipe(g.pipe, NULL)) return 0;
        DWORD e = GetLastError();
        if (e == ERROR_NO_DATA) hang_up();              /* came and went */
        if (e != ERROR_PIPE_CONNECTED) return 0;
        g.state = CONNECTED;
        g.deadline = now + CLIENT_MS;
    }
    if (!ReadFile(g.pipe, msg, sizeof msg, &n, NULL)) {
        /* No data yet, or the sender has not read the answer yet. */
        if (GetLastError() != ERROR_NO_DATA || now >= g.deadline) hang_up();
        return 0;
    }
    if (g.state == ANSWERED) {
        hang_up();
        return 0;
    }
    int ok = read_message(msg, n, path, path_n) && accept_it;
    if (!WriteFile(g.pipe, ok ? "OK" : "NO", 2, &n, NULL) || n != 2) {
        hang_up();
        return 0;
    }
    g.state = ANSWERED;
    g.deadline = now + CLIENT_MS;
    return ok;
}

int open_handoff_listening(void) { return g.pipe != NULL; }

void open_handoff_close(void)
{
    if (g.pipe) CloseHandle(g.pipe);
    memset(&g, 0, sizeof g);
}

#elif defined(__WIIU__)
static struct { char name[64]; } g;
void open_handoff_default_name(char *out, size_t n) { snprintf(out, n, "wiiu"); }
int open_handoff_send(const char *name, const char *path)
{
    (void)name; (void)path;
    return 0;
}
int open_handoff_poll(int accept_it, char *path, size_t n)
{
    (void)accept_it; (void)path; (void)n;
    return 0;
}
int open_handoff_listening(void) { return 0; }
void open_handoff_close(void) { g.name[0] = '\0'; }

#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static struct {
    char name[64];
    struct sockaddr_un at;
    int lock, listener, client; /* 0 = none */
    char msg[MESSAGE_MAX];
    size_t n;
    unsigned long long next, deadline;
} g;

static unsigned long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000u + (unsigned long long)t.tv_nsec / 1000000u;
}

void open_handoff_default_name(char *out, size_t n) { snprintf(out, n, "main"); }

/* A folder that belongs to this user alone. */
static int private_dir(char *out, size_t n)
{
    struct stat st;
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && run[0] == '/') {
        if (snprintf(out, n, "%s", run) >= (int)n) return 0;
    } else {
        snprintf(out, n, "/tmp/lovelock-%lu", (unsigned long)getuid());
        if (mkdir(out, 0700) != 0 && errno != EEXIST) return 0;
    }
    return lstat(out, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() &&
           !(st.st_mode & 077);
}

static int address(const char *name, struct sockaddr_un *at)
{
    char dir[sizeof at->sun_path], full[sizeof dir + 80];
    memset(at, 0, sizeof *at);
    at->sun_family = AF_UNIX;
    if (!good_name(name) || !private_dir(dir, sizeof dir)) return 0;
    snprintf(full, sizeof full, "%s/lovelock-%s.sock", dir, name);
    if (strlen(full) >= sizeof at->sun_path) return 0;
    strcpy(at->sun_path, full);
    return 1;
}

/* Restart game starts a new process, which must not inherit a socket. */
static void prepare(int s)
{
    (void)fcntl(s, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int on = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
}

int open_handoff_send(const char *name, const char *path)
{
    static char msg[MESSAGE_MAX];
    struct sockaddr_un at;
    size_t n = make_message(path, msg), sent = 0, got = 0;
    if (!n || !address(name, &at)) return 0;
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return 0;
    prepare(s);
    int ok = connect(s, (struct sockaddr *)&at, sizeof at) == 0;
    while (ok && sent < n) {
        ssize_t k = send(s, msg + sent, n - sent, MSG_NOSIGNAL);
        if (k > 0) sent += (size_t)k;
        else if (k == 0 || errno != EINTR) ok = 0;
    }
    char answer[2] = "";
    if (ok) (void)shutdown(s, SHUT_WR);
    unsigned long long end = now_ms() + OPEN_HANDOFF_WAIT_MS;
    while (ok && got < 2) {
        unsigned long long now = now_ms();
        struct pollfd p = { s, POLLIN, 0 };
        int r = now < end ? poll(&p, 1, (int)(end - now)) : 0;
        if (r < 0 && errno == EINTR) continue;
        ssize_t k = r > 0 ? recv(s, answer + got, 2 - got, 0) : 0;
        if (k <= 0) ok = 0;
        else got += (size_t)k;
    }
    close(s);
    return ok && !memcmp(answer, "OK", 2);
}

/* The lock tells a running Lovelock from a socket that a crash left behind. */
static int open_listener(void)
{
    char path[sizeof g.at.sun_path + 8];
    if (!address(g.name, &g.at)) return 0;
    snprintf(path, sizeof path, "%s.lock", g.at.sun_path);
    int lock = open(path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0) return 0;
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) {
        close(lock);
        return 0;
    }
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s >= 0) prepare(s);
    (void)unlink(g.at.sun_path);
    if (s < 0 || bind(s, (struct sockaddr *)&g.at, sizeof g.at) != 0 ||
        listen(s, 4) != 0 || fcntl(s, F_SETFL, O_NONBLOCK) != 0) {
        if (s >= 0) close(s);
        close(lock);
        return 0;
    }
    g.lock = lock;
    g.listener = s;
    return 1;
}

static void hang_up(void)
{
    if (g.client) close(g.client);
    g.client = 0;
}

int open_handoff_poll(int accept_it, char *path, size_t path_n)
{
    unsigned long long now = now_ms();
    if (!g.name[0] || now < g.next) return 0;
    g.next = now + POLL_MS;
    if (!g.listener && !open_listener()) {
        g.next = now + RETRY_MS;
        return 0;
    }
    if (!g.client) {
        int c = accept(g.listener, NULL, NULL);
        if (c < 0) return 0;
        prepare(c);
        (void)fcntl(c, F_SETFL, O_NONBLOCK);
        g.client = c;
        g.n = 0;
        g.deadline = now + CLIENT_MS;
    }
    ssize_t k;
    while (g.n < sizeof g.msg &&
           (k = recv(g.client, g.msg + g.n, sizeof g.msg - g.n, 0)) != 0) {
        if (k > 0) {
            g.n += (size_t)k;
            continue;
        }
        if (errno == EINTR) continue;
        if ((errno != EAGAIN && errno != EWOULDBLOCK) || now >= g.deadline) hang_up();
        return 0;
    }
    int ok = read_message(g.msg, g.n, path, path_n) && accept_it;
    if (send(g.client, ok ? "OK" : "NO", 2, MSG_NOSIGNAL) != 2) ok = 0;
    hang_up();
    return ok;
}

int open_handoff_listening(void) { return g.listener != 0; }

void open_handoff_close(void)
{
    hang_up();
    if (g.listener) {
        (void)unlink(g.at.sun_path);
        close(g.listener);
        close(g.lock);
    }
    memset(&g, 0, sizeof g);
}
#endif

void open_handoff_listen(const char *name)
{
    open_handoff_close();
    if (good_name(name)) snprintf(g.name, sizeof g.name, "%s", name);
}
