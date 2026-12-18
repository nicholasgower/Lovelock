#ifndef SIMEARTH_RECOMP_PIT_TIMER_H
#define SIMEARTH_RECOMP_PIT_TIMER_H

/*
 * PIT channel 0 (IRQ0 / INT 08h) phase accumulator.
 *
 * The host does not execute guest instructions in real time; instead timer
 * interrupts are delivered at lifted-function boundaries.  This helper keeps
 * the guest-visible PIT channel 0 output rate: 1,193,182 Hz divided by the
 * programmed 16-bit divisor (0 means 65536 -> 18.2065 Hz BIOS rate).  The
 * Maxis sound driver reprogrammes channel 0 to divisor 0x4800 (64.74 Hz) and
 * chains to the old timer hook on its 0x4800 accumulator carry (~18.2 Hz).
 * Fractional ticks carry across polls and divisor changes so a normal-speed
 * run keeps the driver's intended tempo; SIMEARTH_TIME_SCALE multiplies the
 * channel's clock for fast-forwarded tests.
 */
#define PIT0_BASE_HZ 1193182.0

typedef struct {
    unsigned divisor;
    double phase;
    unsigned long long last_us;
    int started;
} PitTimer;

static inline unsigned pit_timer_norm_divisor(unsigned divisor)
{
    if (divisor == 0u || divisor > 65536u) return 65536u;
    return divisor;
}

static inline void pit_timer_reset(PitTimer *t, unsigned divisor)
{
    t->divisor = pit_timer_norm_divisor(divisor);
    t->phase = 0.0;
    t->last_us = 0;
    t->started = 0;
}

static inline void pit_timer_accumulate(PitTimer *t, unsigned long long now_us,
                                        unsigned time_scale)
{
    if (time_scale < 1u) time_scale = 1u;
    if (!t->started) {
        t->started = 1;
        t->last_us = now_us;
        return;
    }
    if (now_us <= t->last_us) return;
    unsigned long long dt = now_us - t->last_us;
    t->last_us = now_us;
    double hz = PIT0_BASE_HZ / (double)t->divisor * (double)time_scale;
    t->phase += (double)dt * hz / 1000000.0;
}

/* Change the divisor at 'now_us', settling elapsed time at the old rate first. */
static inline void pit_timer_set_divisor(PitTimer *t, unsigned divisor,
                                         unsigned long long now_us,
                                         unsigned time_scale)
{
    pit_timer_accumulate(t, now_us, time_scale);
    t->divisor = pit_timer_norm_divisor(divisor);
}

/* Return whole due ticks, retaining the fractional remainder.  If overdue
 * ticks exceed max_ticks the excess backlog is dropped (bounded catch-up). */
static inline unsigned long pit_timer_take(PitTimer *t, unsigned long long now_us,
                                           unsigned time_scale,
                                           unsigned long max_ticks)
{
    pit_timer_accumulate(t, now_us, time_scale);
    unsigned long long whole = (unsigned long long)t->phase;
    if (whole == 0ull) return 0ul;
    t->phase -= (double)whole;
    if (whole > (unsigned long long)max_ticks) return max_ticks;
    return (unsigned long)whole;
}

#endif
