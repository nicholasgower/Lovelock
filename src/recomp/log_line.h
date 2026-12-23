#ifndef LOVELOCK_LOG_LINE_H
#define LOVELOCK_LOG_LINE_H
/*
 * log_line.h - write a log line to stderr with one call.
 *
 * The Windows C runtime does not buffer stderr, so in a MinGW build fprintf
 * passes a line on almost one character at a time.  A trace has thousands of
 * lines and each write also wakes the crash report's console copy, which could
 * slow a boot from one second to more than fifteen.
 *
 * Nothing is kept back: a line is in the pipe or file when the call returns, so
 * a crash or watchdog exit cannot lose it.  Lines from different threads do not
 * mix, with each other or with fprintf(stderr, ...).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#endif

static inline void log_write(const char *text, size_t n)
{
#ifdef _WIN32
    /* fwrite may split the text too.  Newlines are translated by the file
     * descriptor, so they come out as they do from fprintf. */
    int fd = _fileno(stderr);
    if (fd < 0) return;         /* started without a console or log */
    _lock_file(stderr);
    while (n) {
        int done = _write(fd, text, (unsigned)n);
        if (done <= 0) break;
        text += done;
        n -= (size_t)done;
    }
    _unlock_file(stderr);
#else
    fwrite(text, 1, n, stderr);
#endif
}

static inline void log_vprintf(const char *fmt, va_list ap)
{
    char buf[1024];
    va_list again;
    va_copy(again, ap);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n >= 0 && (size_t)n < sizeof buf) {
        log_write(buf, (size_t)n);
    } else {
        char *big = n >= 0 ? (char *)malloc((size_t)n + 1) : NULL;
        if (big) {
            vsnprintf(big, (size_t)n + 1, fmt, again);
            log_write(big, (size_t)n);
            free(big);
        } else {
            vfprintf(stderr, fmt, again);   /* slower, but complete */
        }
    }
    va_end(again);
}

static inline void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

/* A line put together from parts.  Start with n = 0 and finish with
 * log_line_end().  Text that does not fit is written early, never dropped. */
typedef struct LogLine {
    size_t n;
    char text[1024];
} LogLine;

static inline void log_line_add(LogLine *l, const char *s)
{
    if (!s) s = "(null)";
    size_t n = strlen(s);
    if (n > sizeof l->text - l->n) {
        log_write(l->text, l->n);
        l->n = 0;
        if (n > sizeof l->text) {
            log_write(s, n);
            return;
        }
    }
    memcpy(l->text + l->n, s, n);
    l->n += n;
}

static inline void log_line_end(LogLine *l)
{
    log_line_add(l, "\n");
    log_write(l->text, l->n);
    l->n = 0;
}

#endif /* LOVELOCK_LOG_LINE_H */
