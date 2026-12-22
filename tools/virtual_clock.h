/*
 * virtual_clock.h - test-only clock that makes whole game runs repeatable.
 *
 * tools/arm64_emu_test.py force-includes this file and links virtual_clock.c
 * when it builds the comparison programs.  Time then advances by a fixed step
 * per clock read and by the full length of each sleep, on the main thread
 * only, so two host CPUs of any speed see the same times.  Normal builds never
 * use it.
 */
#ifndef LOVELOCK_VIRTUAL_CLOCK_H
#define LOVELOCK_VIRTUAL_CLOCK_H

#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

unsigned long long vc_read_us(void);
void vc_sleep_us(unsigned long long us);
time_t vc_time(time_t *out);
/* The tick and watchdog threads are replaced by vc_read_us(). */
int vc_skip_thread(const char *name);

#ifndef VIRTUAL_CLOCK_IMPL
#define time(p) vc_time(p)
#define localtime(t) gmtime(t)
#ifdef _WIN32
static inline void vc_counter(LARGE_INTEGER *out)
{
    out->QuadPart = (LONGLONG)vc_read_us();
}
#define GetTickCount64() (vc_read_us() / 1000ULL)
#define QueryPerformanceFrequency(p) ((p)->QuadPart = 1000000)
#define QueryPerformanceCounter(p) vc_counter(p)
#define Sleep(ms) vc_sleep_us((ms) * 1000ULL)
#define CreateThread(sec, stack, fn, arg, flags, id) \
    (vc_skip_thread(#fn) ? NULL : CreateThread(sec, stack, fn, arg, flags, id))
#else
static inline int vc_timespec(struct timespec *ts)
{
    unsigned long long us = vc_read_us();
    ts->tv_sec = (time_t)(us / 1000000ULL);
    ts->tv_nsec = (long)(us % 1000000ULL) * 1000L;
    return 0;
}
#define timespec_get(ts, base) (vc_timespec(ts), (base))
#define clock_gettime(id, ts) vc_timespec(ts)
#define usleep(us) vc_sleep_us(us)
#define nanosleep(ts, rem) \
    (vc_sleep_us((ts)->tv_sec * 1000000ULL + (ts)->tv_nsec / 1000), 0)
#define pthread_create(t, attr, fn, arg) \
    (vc_skip_thread(#fn) ? 0 : pthread_create(t, attr, fn, arg))
#endif
#endif /* VIRTUAL_CLOCK_IMPL */

#endif
