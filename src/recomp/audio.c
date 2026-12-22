/*
 * audio.c - PC-speaker, AdLib/OPL2, Covox/AY8930 PSG and Tandy SN76489 synthesis.
 *
 * The lifted game's sound driver programs PIT channel 2 (ports 0x42/0x43) and
 * the speaker gate (port 0x61); runtime16.c turns those register writes into
 * audio_set_speaker(on, frequency).  We stream a quiet square wave through
 * winmm waveOut on Windows or the SDL2 audio callback elsewhere when
 * SDL2 is compiled in; without either the backend is a silent stub.
 *
 * The other SIMEARTH.CFG sound modes (see docs/AUDIO.md) touch additional
 * ports:
 *   A/B (AdLib/Sound Blaster OPL2): 0x388 addr/status, 0x389 data
 *   C   (Covox Sound Master AY):   0x220/0x240/0x280/0x2C0 +0 index, +1 data
 *   T   (Tandy SN76489):           0xC0 write (the driver uses out 0xC0, ax)
 *
 * The engines are deliberately compact deterministic C models (no external
 * DSP libraries) with the hardware details that SimEarth's own register
 * traffic exercises, plus the documented OPL2/AY8930/SN76489 behaviours that
 * can be checked offline:
 *   - OPL2: 9 two-operator FM channels, log-domain 10-bit ADSR envelopes
 *     (rate tables, KSR, KSL, SL, EG-type sustain/percussive, RR release),
 *     4 OPL2 waveforms, OPL2 multiple table, feedback, additive/FM
 *     connection, basic AM/VIB LFO, and read-driven timer A/B status probe
 *     semantics required by fn_24272.  Rhythm mode and exact YM3812
 *     log-sin/exp samples/timer audio effects remain intentionally out of
 *     scope (SimEarth keeps reg 0xBD = 0).
 *   - AY8930: full banked 32-register file (compat mode + AY8930 expanded
 *     mode register 0x0D with Bank A/B selection and mode-switch clearing),
 *     12-bit/16-bit tone periods, 9 duty cycles, 5-bit volume table, 17-bit
 *     LFSR noise with AY8930 taps, three 32-step envelope generators with
 *     AY8930 shapes/periods.  Expanded tone periods are one octave above
 *     compat for the same numeric period.  That keeps SimEarth's shared note
 *     table in tune with Tandy mode, but the factor is inferred from the game,
 *     not confirmed on hardware (see docs/AUDIO.md section 6).  Noise
 *     AND/OR masks and I/O port synth are stored but not applied to audio.
 *   - SN76489: three 10-bit tone channels plus the noise channel with
 *     SN76489 15-bit taps (bit0^bit1, feedback bit14), white/periodic mode,
 *     MAME-compatible noise rate tables including the channel-2 tone period
 *     link, and the 2 dB/step 16-level volume table.  Reset state keeps the
 *     channels muted so Sound Mode N (no port writes) is silent.
 *
 * Port writes are queued in a small lock-free ring so the real-time audio
 * thread/offline test renderer applies register changes in order without
 * blocking the lifted guest.  Mixing is additive and clamped; each engine is
 * kept quiet enough that one active sound mode cannot clip.
 *
 * Host audio.pcm hook: audio_set_pcm_hook() installs at most one opt-in PCM
 * processor/drain callback invoked once per mixed block after master gain/mute
 * and int16 conversion, before the backend consumes the buffer.  With no hook
 * installed the path is a single null check per block and output is
 * byte-identical; reentrant/recursive filling skips the hook and changing a
 * hook while a block is executing is rejected (-1).  enhancements.c registers
 * its bridge only when an ENH_EVENT_AUDIO_PCM hook exists.
 *
 * Reference synth: audio_set_reference_synth(1) (the opt-in `reference-audio`
 * enhancement) replaces the approximations that measurably differ from DOSBox
 * or the chip documentation.  Off, every code path below is the original one
 * and output is byte-identical.  See docs/AUDIO.md section 6 and
 * tools/audio_fidelity.py.
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Orders the event ring between the guest and audio threads.  x86 keeps loads
 * and stores in order, so only the compiler must be held back there; ARM64
 * reorders both and needs a real fence. */
#if defined(_MSC_VER) && (defined(_M_ARM64) || defined(_M_ARM64EC))
#include <intrin.h>
#define AUD_BARRIER() __dmb(_ARM64_BARRIER_ISH)
#elif defined(_MSC_VER)
#include <intrin.h>
#define AUD_BARRIER() _ReadWriteBarrier()
#else
#define AUD_BARRIER() __atomic_thread_fence(__ATOMIC_ACQ_REL)
#endif

static volatile int g_speaker_on;
static volatile unsigned g_speaker_freq = 291;
static int g_audio_ready;
static int g_audio_backend_ok;   /* backend opened; kept after shutdown for reporting */

/* Host-side master output gain/mute.  Applied only at the final mixed PCM
 * sample boundary (audio_fill); guest timing and synth amplitudes are
 * untouched.  Defaults (1.0, unmuted) are a bit-exact pass-through. */
static volatile float g_master_gain = 1.0f;
static volatile int g_master_mute;

void audio_set_master_volume(float gain)
{
    if (!(gain >= 0.0f)) gain = 0.0f;   /* also catches NaN */
    else if (gain > 1.0f) gain = 1.0f;
    g_master_gain = gain;
}

void audio_set_master_mute(int mute)
{
    g_master_mute = mute ? 1 : 0;
}

int audio_get_master_mute(void)
{
    return g_master_mute ? 1 : 0;
}

/* Nonzero selects the reference synth.  Set before audio starts. */
static volatile int g_ref_synth;

void audio_set_reference_synth(int on)
{
    g_ref_synth = on ? 1 : 0;
}

int audio_get_reference_synth(void)
{
    return g_ref_synth;
}

/* ---- opt-in PCM hook (audio.pcm enhancement boundary) ------------------ */
typedef struct AudPcmHook {
    AudioPcmHookFn fn;
    void *user;
} AudPcmHook;

static AudPcmHook g_pcm_hook_entries[2];
static int g_pcm_hook_next_slot;
static AudPcmHook *volatile g_pcm_hook_active;
static volatile int g_pcm_hook_busy;

#if defined(_MSC_VER)
static AudPcmHook *aud_ptr_load(AudPcmHook *volatile *p)
{
    return (AudPcmHook *)_InterlockedCompareExchangePointer(
        (void *volatile *)p, NULL, NULL);
}
static void aud_ptr_store(AudPcmHook *volatile *p, AudPcmHook *v)
{
    _InterlockedExchangePointer((void *volatile *)p, (void *)v);
}
#else
static AudPcmHook *aud_ptr_load(AudPcmHook *volatile *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static void aud_ptr_store(AudPcmHook *volatile *p, AudPcmHook *v)
{
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}
#endif

/* Install (fn,user) or clear (fn=NULL) the mixed-PCM hook.  The active slot
 * pointer is swapped atomically so the audio thread cannot observe a torn
 * fn/user pair.  Returns -1 if called re-entrantly while a hook is running. */
int audio_set_pcm_hook(AudioPcmHookFn fn, void *user)
{
    if (g_pcm_hook_busy) return -1;
    if (!fn) {
        aud_ptr_store(&g_pcm_hook_active, NULL);
        return 0;
    }
    int slot = g_pcm_hook_next_slot ^ 1;
    g_pcm_hook_next_slot = slot;
    g_pcm_hook_entries[slot].fn = fn;
    g_pcm_hook_entries[slot].user = user;
    AUD_BARRIER();
    aud_ptr_store(&g_pcm_hook_active, &g_pcm_hook_entries[slot]);
    return 0;
}

/* Parse SIMEARTH_VOLUME (0..100, clamped; default 100) and SIMEARTH_MUTE
 * (integer 0/1; default 0) once at audio init. */
static void audio_load_master_env(void)
{
    int volume = 100;
    int mute = 0;
    const char *s = getenv("SIMEARTH_VOLUME");
    if (s) {
        char *end = NULL;
        long v = strtol(s, &end, 10);
        if (end != s) {
            while (*end == ' ' || *end == '\t') end++;
            if (*end == '\0') {
                if (v < 0) v = 0;
                else if (v > 100) v = 100;
                volume = (int)v;
            }
        }
    }
    s = getenv("SIMEARTH_MUTE");
    if (s) {
        char *end = NULL;
        long v = strtol(s, &end, 10);
        if (end != s) {
            while (*end == ' ' || *end == '\t') end++;
            if (*end == '\0') mute = v ? 1 : 0;
        }
    }
    audio_set_master_volume((float)volume / 100.0f);
    audio_set_master_mute(mute);
    trace_log("[AUDIO] master volume=%d%% mute=%d\n", volume, mute);
}

/* ---- sound-card port models ------------------------------------------- */

/* AdLib/OPL2 at 0x388/0x389.  The lifted detector fn_24272 resets the IRQ
 * status, starts timer 1 through register 4, and expects status bits 0xE0 to
 * change from 0 to 0xC0. */
static uint8_t g_opl_addr;
static uint8_t g_opl_status;
static uint8_t g_opl_regs[256];
static unsigned long g_opl_writes, g_opl_reads;
static uint8_t g_opl_timer_flags;
static unsigned g_opl_timer_a_rem, g_opl_timer_b_rem;
static int g_opl_timer_a_run, g_opl_timer_b_run;

/* Covox Sound Master (AY8930 PSG) at 0x220/0x240/0x280/0x2C0.  The driver
 * probes bases in that order and checks that the data port reads back the
 * selected register.  The readback register file mirrors AY8930 mode/bank
 * selection (register 0x0D high nibble) and has 32 banked byte registers. */
static const uint16_t g_covox_bases[4] = { 0x220, 0x240, 0x280, 0x2C0 };
static uint8_t g_covox_addr[4];
static uint8_t g_covox_regs[4][0x20];
static uint8_t g_covox_mode[4];
static volatile int g_covox_active = -1;
static unsigned long g_covox_writes, g_covox_reads;

/* Tandy SN76489 write port.  The driver uses both out 0xC0,al and 16-bit
 * out 0xC0,ax (which the runtime splits into port 0xC0 = AL then port 0xC1 = AH);
 * both bytes belong to the PSG's latch/data stream. */
static uint8_t g_tandy_last;
static unsigned long g_tandy_writes;

/* ---- ordered register/byte event queue (single producer, single consumer) */

enum { AUD_EV_OPL = 0, AUD_EV_AY0 = 1, AUD_EV_AY1 = 2, AUD_EV_AY2 = 3, AUD_EV_AY3 = 4, AUD_EV_TANDY = 5 };
typedef struct { uint8_t kind, reg, val; } AudEvent;
#define AUD_EVQ_SIZE 4096u
static AudEvent g_evq[AUD_EVQ_SIZE];
static volatile unsigned g_ev_head, g_ev_tail;
static volatile unsigned long g_ev_pushed, g_ev_dropped;

static void audio_ev_push(uint8_t kind, uint8_t reg, uint8_t val)
{
    unsigned h = g_ev_head;
    unsigned next = (h + 1u) & (AUD_EVQ_SIZE - 1u);
    if (next == g_ev_tail) {
        g_ev_dropped++;
        return;
    }
    g_evq[h].kind = kind;
    g_evq[h].reg = reg;
    g_evq[h].val = val;
    AUD_BARRIER();
    g_ev_head = next;
    g_ev_pushed++;
}

/* ---- synthesis tables and shared helpers ------------------------------ */

#define AUDIO_SR        44100u
#define AUDIO_NSAMP     512u
#define AUDIO_AMPLITUDE 4500
/* Above ~20 kHz the PC speaker cone/DOSBox render path is inaudible; the game
 * uses PIT divisor 4 (~298 kHz) for its rest/percussion events.  Treat those
 * ultrasonic frequencies as silence instead of aliasing/clamping them into an
 * audible 16 kHz whine. */
#define AUDIO_SPEAKER_MAX_HZ 20000u
#define AUDIO_PI        3.14159265358979323846

static double g_phase;
static void audio_fill(int16_t *buf, unsigned nsamp);

static int g_tables_ready;
static double g_sin_tab[1024];
static double g_opl_att_gain[1024];
static double g_ay_gain[32];
static double g_tandy_gain[16];
static uint16_t g_opl_logsin[256];   /* -log2(sin) of a quarter wave, 8.8 fixed */
static uint16_t g_opl_exp[256];      /* 2^(-i/256) as an 11-bit mantissa */

static double poly_sin(double x)
{
    double x2 = x * x;
    return x * (1.0 + x2 * (-1.0 / 6.0 + x2 * (1.0 / 120.0 + x2 *
           (-1.0 / 5040.0 + x2 * (1.0 / 362880.0 + x2 *
           (-1.0 / 39916800.0))))));
}

static void synth_tables_init(void)
{
    if (g_tables_ready) return;
    for (int i = 0; i < 1024; i++) {
        double a = 2.0 * AUDIO_PI * (double)i / 1024.0;
        if (a > AUDIO_PI) a -= 2.0 * AUDIO_PI;
        g_sin_tab[i] = poly_sin(a);
    }
    /* OPL2 envelope/KSL attenuation is in 0.09375 dB units (10-bit range). */
    double att_step = 0.9892646717677409;  /* 10^(-0.09375/20) */
    g_opl_att_gain[0] = 1.0;
    for (int i = 1; i < 1024; i++)
        g_opl_att_gain[i] = g_opl_att_gain[i - 1] * att_step;
    double ay_step = 0.8413951416451951;   /* 10^(-1.5/20) */
    g_ay_gain[0] = 0.0;
    g_ay_gain[31] = 1.0;
    for (int i = 30; i >= 1; i--) g_ay_gain[i] = g_ay_gain[i + 1] * ay_step;
    double tandy_step = 0.7943282347242815; /* 10^(-2/20) */
    g_tandy_gain[0] = 1.0;
    for (int i = 1; i < 15; i++) g_tandy_gain[i] = g_tandy_gain[i - 1] * tandy_step;
    g_tandy_gain[15] = 0.0;
    /* YM3812 log-sine and exponent tables, from their published formulas:
     * round(-256*log2(sin((i+0.5)*pi/512))) and round(1024*2^(1-(i+1)/256)). */
    double exp_step = 0.9972960560854701;  /* 2^(-1/256) */
    double e = 2048.0;
    for (int i = 0; i < 256; i++) {
        e *= exp_step;
        g_opl_exp[i] = (uint16_t)(e + 0.5);
        double v = poly_sin(((double)i + 0.5) * AUDIO_PI / 512.0);
        double lg = 0.0;
        while (v < 1.0) { v *= 2.0; lg += 1.0; }
        for (double bit = 0.5; bit > 1e-6; bit *= 0.5) {
            v *= v;
            if (v >= 2.0) { v *= 0.5; lg -= bit; }
        }
        g_opl_logsin[i] = (uint16_t)(lg * 256.0 + 0.5);
    }
    g_tables_ready = 1;
}

/* ---- OPL2 (AdLib / Sound Blaster) FM engine --------------------------- */

#define OPL_CHANNELS 9
#define OPL_AMP_DEFAULT 2600.0
#define OPL_CHIP_RATE 49716.0
#define OPL_ENV_FP_INC ((uint64_t)(((uint64_t)49716 << 32) / 44100u))

/* Operator slot register offsets for the two operators of each channel. */
static const uint8_t g_opl_slot[OPL_CHANNELS][2] = {
    { 0x00, 0x03 }, { 0x01, 0x04 }, { 0x02, 0x05 },
    { 0x08, 0x0B }, { 0x09, 0x0C }, { 0x0A, 0x0D },
    { 0x10, 0x13 }, { 0x11, 0x14 }, { 0x12, 0x15 },
};

/* OPL2 multiple values (0 = 0.5x; 11/13/14 are the Yamaha table quirks). */
static const double g_opl_mult[16] = {
    0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0,
    8.0, 9.0, 10.0, 10.0, 12.0, 12.0, 15.0, 15.0
};

/* Standard YM3812/YM2612 attenuation increment nibble table (4 indices per
 * 6-bit rate).  Values are 0..8 in 0.09375 dB units per envelope event. */
static const uint32_t g_opl_att_inc[64] = {
    0x00000000u, 0x00000000u, 0x10101010u, 0x10101010u,
    0x10101010u, 0x10101010u, 0x11101110u, 0x11101110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x10101010u, 0x10111010u, 0x11101110u, 0x11111110u,
    0x11111111u, 0x21112111u, 0x21212121u, 0x22212221u,
    0x22222222u, 0x42224222u, 0x42424242u, 0x44424442u,
    0x44444444u, 0x84448444u, 0x84848484u, 0x88848884u,
    0x88888888u, 0x88888888u, 0x88888888u, 0x88888888u
};

/* KSL attenuation for block 7 / fnum top 4 bits in 0.75 dB units. */
static const uint8_t g_opl_ksl_tab[16] = {
    0, 24, 32, 37, 40, 43, 45, 47, 48, 50, 51, 52, 53, 54, 55, 56
};

enum { OPL_OFF = 0, OPL_ATTACK = 1, OPL_DECAY = 2, OPL_SUSTAIN = 3, OPL_RELEASE = 4 };

typedef struct {
    double phase;       /* cycles, 0..1 */
    int env_att;        /* 0..1023 attenuation (0 = loudest, 1023 = silent) */
    int stage;
} OplOp;

typedef struct {
    OplOp op[2];
    double prev_mod1, prev_mod2;
} OplChan;

static uint8_t g_opl_synth_regs[256];
static OplChan g_opl_ch[OPL_CHANNELS];
static uint64_t g_opl_env_fp;
static uint32_t g_opl_env_counter;
static double g_opl_am_phase, g_opl_pm_phase;

static void opl_ref_key_on(int ch);

static void opl_key_on(int ch)
{
    OplChan *c = &g_opl_ch[ch];
    int slot0 = g_opl_slot[ch][0], slot1 = g_opl_slot[ch][1];
    (void)slot0; (void)slot1;
    for (int o = 0; o < 2; o++) {
        c->op[o].phase = 0.0;
        /* The chip attacks from the current level; the default restarts. */
        if (!g_ref_synth) c->op[o].env_att = 1023;
        c->op[o].stage = OPL_ATTACK;
    }
    c->prev_mod1 = 0.0;
    c->prev_mod2 = 0.0;
    opl_ref_key_on(ch);
}

static void opl_key_off(int ch)
{
    OplChan *c = &g_opl_ch[ch];
    for (int o = 0; o < 2; o++) {
        if (c->op[o].stage != OPL_OFF) c->op[o].stage = OPL_RELEASE;
    }
}

static void opl_apply_reg(uint8_t reg, uint8_t val)
{
    uint8_t old = g_opl_synth_regs[reg];
    g_opl_synth_regs[reg] = val;
    if (reg >= 0xB0 && reg <= 0xB8) {
        int ch = reg - 0xB0;
        int old_key = (old & 0x20) != 0;
        int new_key = (val & 0x20) != 0;
        if (!old_key && new_key) opl_key_on(ch);
        else if (old_key && !new_key) opl_key_off(ch);
    }
}

static int opl_ksl_atten_units(int slot, int block, int fnum)
{
    int raw = (g_opl_synth_regs[0x40 + slot] >> 6) & 3;
    /* YM3812 KSL selector mapping: 00=0, 01=3dB/oct, 10=1.5dB/oct, 11=6dB/oct. */
    int ksl = ((raw >> 1) & 1) | ((raw & 1) << 1);
    if (!ksl) return 0;
    int v = (int)g_opl_ksl_tab[(fnum >> 6) & 0x0F] - 8 * (7 - block);
    if (v < 0) v = 0;
    return v << ksl;
}

/* Advance one operator's envelope by one OPL2 envelope-clock tick. */
static void opl_clock_env(int ch, int opi, uint32_t env_counter)
{
    OplOp *o = &g_opl_ch[ch].op[opi];
    if (o->stage == OPL_OFF) return;
    int slot = g_opl_slot[ch][opi];
    uint8_t mreg = g_opl_synth_regs[0x20 + slot];
    int ksr = (mreg >> 4) & 1;
    int egt = (mreg >> 5) & 1;
    uint8_t a = g_opl_synth_regs[0x60 + slot];
    uint8_t d = g_opl_synth_regs[0x80 + slot];
    int ar = (a >> 4) & 0x0F;
    int dr = a & 0x0F;
    int sl = (d >> 4) & 0x0F;
    int rr = d & 0x0F;
    int b = g_opl_synth_regs[0xB0 + ch];
    int block = (b >> 2) & 7;
    int fnum = (int)g_opl_synth_regs[0xA0 + ch] | ((int)(b & 3) << 8);
    int keycode = (block << 1) | ((fnum >> 9) & 1);
    int ksrval = keycode >> (2 * (ksr ^ 1));
    int sustain_att = sl;
    sustain_att |= (sustain_att + 1) & 0x10;
    sustain_att <<= 5;

    if (o->stage == OPL_ATTACK && o->env_att <= 0) {
        o->env_att = 0;
        o->stage = OPL_DECAY;
    }
    if (o->stage == OPL_DECAY && o->env_att >= sustain_att) {
        o->stage = OPL_SUSTAIN;
    }
    int raw_rate;
    switch (o->stage) {
        case OPL_ATTACK:  raw_rate = ar * 4; break;
        case OPL_DECAY:   raw_rate = dr * 4; break;
        case OPL_SUSTAIN: raw_rate = egt ? 0 : rr * 4; break;
        case OPL_RELEASE: raw_rate = rr * 4; break;
        default: return;
    }
    int rate = (raw_rate == 0) ? 0 : raw_rate + ksrval;
    if (rate > 63) rate = 63;
    if (rate == 0) return;
    int rate_shift = rate >> 2;
    uint32_t ec = env_counter << rate_shift;
    if ((ec & 0x7FFu) != 0) return;
    int rel_bits = (int)((ec >> ((rate_shift <= 11) ? 11 : rate_shift)) & 7u);
    int inc = (int)((g_opl_att_inc[rate] >> (4 * rel_bits)) & 0x0Fu);
    if (o->stage == OPL_SUSTAIN && egt) return;
    if (o->stage == OPL_ATTACK) {
        if (rate >= 62) {
            o->env_att = 0;
        } else if (inc > 0) {
            /* The chip adds (~att * inc) >> 4, which rounds away from zero.
             * Truncating instead stalls the attack a few steps short of full
             * level, so the note never starts to decay. */
            o->env_att -= ((o->env_att + 1) * inc + (g_ref_synth ? 15 : 0)) >> 4;
            if (o->env_att <= 0) o->env_att = 0;
        }
        if (o->env_att <= 0) o->stage = OPL_DECAY;
    } else {
        o->env_att += inc;
        if (o->env_att >= 1023) {
            o->env_att = 1023;
            if (o->stage == OPL_RELEASE) {
                o->stage = OPL_OFF;
                return;
            }
        }
    }
}

static void opl_clock_chip_tick(void)
{
    uint32_t counter = g_opl_env_counter++;
    int any = 0;
    for (int ch = 0; ch < OPL_CHANNELS; ch++) {
        if (g_opl_ch[ch].op[0].stage != OPL_OFF ||
            g_opl_ch[ch].op[1].stage != OPL_OFF) {
            any = 1;
            break;
        }
    }
    if (!any) return;
    for (int ch = 0; ch < OPL_CHANNELS; ch++) {
        for (int o = 0; o < 2; o++) {
            if (g_opl_ch[ch].op[o].stage != OPL_OFF)
                opl_clock_env(ch, o, counter);
        }
    }
}

static double opl_lfo_triangle(double p)
{
    if (p < 0.5) return p * 2.0;
    return (1.0 - p) * 2.0;
}

/* Returns the operator output (already scaled by envelope/level/KSL/AM) and
 * advances its phase by one output sample. */
static double opl_op_step(int ch, int opi, double phase_mod)
{
    OplOp *o = &g_opl_ch[ch].op[opi];
    if (o->stage == OPL_OFF || o->env_att >= 1023) return 0.0;
    int slot = g_opl_slot[ch][opi];
    uint8_t mreg = g_opl_synth_regs[0x20 + slot];
    int mult = mreg & 0x0F;
    uint8_t fnum_lo = g_opl_synth_regs[0xA0 + ch];
    uint8_t b = g_opl_synth_regs[0xB0 + ch];
    int fnum = (int)fnum_lo | ((int)(b & 0x03) << 8);
    int block = (b >> 2) & 0x07;
    double multf = g_opl_mult[mult];
    double vib = 1.0;
    if (mreg & 0x40) {
        double depth = (g_opl_synth_regs[0xBD] & 0x40) ? 0.014 : 0.007;
        vib = 1.0 + depth * (opl_lfo_triangle(g_opl_pm_phase) * 2.0 - 1.0);
    }
    double step = (double)fnum * (double)(1 << block) * OPL_CHIP_RATE * multf *
                  vib / (1048576.0 * (double)AUDIO_SR);
    double ph = o->phase + phase_mod;
    o->phase += step;
    if (o->phase >= 1.0) o->phase -= (double)(long long)o->phase;
    else if (o->phase < 0.0) o->phase += 1.0;
    ph -= (double)(long long)ph;
    if (ph < 0.0) ph += 1.0;

    int idx = ((int)(ph * 1024.0)) & 1023;
    double s = g_sin_tab[idx];
    int wave = g_opl_synth_regs[0xE0 + slot] & 0x03;
    if (!(g_opl_synth_regs[0x01] & 0x20)) wave = 0;
    switch (wave) {
        case 1: s = (s > 0.0) ? s : 0.0; break;      /* half sine */
        case 2: s = (s < 0.0) ? -s : s; break;       /* abs sine */
        case 3: s = (ph < 0.25 || (ph >= 0.5 && ph < 0.75)) ? s : 0.0; break;
        default: break;
    }
    int att = o->env_att;
    int tl = g_opl_synth_regs[0x40 + slot] & 0x3F;
    att += tl << 3;
    att += opl_ksl_atten_units(slot, block, fnum);
    if (mreg & 0x80) {
        int am_depth = (g_opl_synth_regs[0xBD] & 0x80) ? 51 : 11;
        att += (int)(opl_lfo_triangle(g_opl_am_phase) * (double)am_depth);
    }
    if (att < 0) att = 0;
    if (att > 1023) att = 1023;
    return s * g_opl_att_gain[att];
}

/* ---- reference OPL2 operator path ---- */

static struct {
    uint32_t phase[OPL_CHANNELS][2];    /* 19-bit phase accumulators */
    int fb[OPL_CHANNELS][2];            /* last two modulator outputs */
    uint32_t clock;                     /* chip samples, drives the LFOs */
    double prev, cur, frac;             /* 49716 -> 44100 Hz interpolation */
} g_oplr;

static void opl_ref_key_on(int ch)
{
    g_oplr.phase[ch][0] = g_oplr.phase[ch][1] = 0;
}

/* One chip-rate operator sample, -4084..4084, from integer log/exp tables. */
static int opl_ref_op(int ch, int opi, int mod)
{
    static const uint8_t mult2[16] = {  /* multiple * 2 */
        1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30
    };
    const uint8_t *r = g_opl_synth_regs;
    const OplOp *o = &g_opl_ch[ch].op[opi];
    int slot = g_opl_slot[ch][opi];
    int fnum = r[0xA0 + ch] | ((r[0xB0 + ch] & 3) << 8);
    int block = (r[0xB0 + ch] >> 2) & 7;
    int f = fnum;
    if (r[0x20 + slot] & 0x40) {
        /* Vibrato: 8 steps of 1024 samples, up to fnum/128 (14 cents) deep. */
        int pos = (g_oplr.clock >> 10) & 7;
        int range = (pos & 3) ? (fnum >> 7) & 7 : 0;
        if (pos & 1) range >>= 1;
        if (!(r[0xBD] & 0x40)) range >>= 1;
        f += (pos & 4) ? -range : range;
    }
    uint32_t step = ((((uint32_t)f << block) >> 1) * mult2[r[0x20 + slot] & 15]) >> 1;
    int ph = (int)(g_oplr.phase[ch][opi] >> 9) + mod;
    g_oplr.phase[ch][opi] = (g_oplr.phase[ch][opi] + step) & 0x7FFFFu;
    if (o->stage == OPL_OFF || o->env_att >= 1023) return 0;

    int att = o->env_att + ((r[0x40 + slot] & 0x3F) << 3) +
              opl_ksl_atten_units(slot, block, fnum);
    if (r[0x20 + slot] & 0x80) {
        /* Tremolo: 210-step triangle, 64 samples each, 4.8 or 1 dB deep. */
        int t = (int)((g_oplr.clock >> 6) % 210u);
        if (t >= 105) t = 210 - t;
        att += (t >> ((r[0xBD] & 0x80) ? 2 : 4)) << 1;
    }
    if (att > 1023) att = 1023;
    int wave = (r[0x01] & 0x20) ? r[0xE0 + slot] & 3 : 0;
    int neg = (ph & 0x200) != 0;
    if ((wave == 1 && neg) || (wave == 3 && (ph & 0x100))) return 0;
    if (wave) neg = 0;
    int idx = (ph & 0x100) ? (~ph & 0xFF) : (ph & 0xFF);
    int lg = g_opl_logsin[idx] + (att << 2);
    int v = ((int)g_opl_exp[lg & 0xFF] << 1) >> (lg >> 8);
    return neg ? -v : v;
}

static double opl_ref_chip_sample(void)
{
    int sum = 0;
    opl_clock_chip_tick();
    for (int ch = 0; ch < OPL_CHANNELS; ch++) {
        const OplChan *c = &g_opl_ch[ch];
        int *fb = g_oplr.fb[ch];
        if (c->op[0].stage == OPL_OFF && c->op[1].stage == OPL_OFF) continue;
        int fc = g_opl_synth_regs[0xC0 + ch];
        int level = (fc >> 1) & 7;      /* each step doubles the feedback */
        int fbmod = level ? (fb[0] + fb[1]) / (1 << (9 - level)) : 0;
        int mod = opl_ref_op(ch, 0, fbmod);
        fb[1] = fb[0];
        fb[0] = mod;
        /* Full modulator output shifts the carrier phase by four cycles. */
        int car = opl_ref_op(ch, 1, (fc & 1) ? 0 : mod);
        sum += (fc & 1) ? mod + car : car;
    }
    g_oplr.clock++;
    return (double)sum * (OPL_AMP_DEFAULT / 4084.0);
}

static double opl_ref_next_sample(void)
{
    g_oplr.frac += OPL_CHIP_RATE / (double)AUDIO_SR;
    while (g_oplr.frac >= 1.0) {
        g_oplr.frac -= 1.0;
        g_oplr.prev = g_oplr.cur;
        g_oplr.cur = opl_ref_chip_sample();
    }
    return g_oplr.prev + (g_oplr.cur - g_oplr.prev) * g_oplr.frac;
}

static double opl_next_sample(void)
{
    if (g_ref_synth) return opl_ref_next_sample();
    g_opl_env_fp += OPL_ENV_FP_INC;
    while (g_opl_env_fp >= ((uint64_t)1 << 32)) {
        g_opl_env_fp -= ((uint64_t)1 << 32);
        opl_clock_chip_tick();
    }
    g_opl_am_phase += 3.7 / (double)AUDIO_SR;
    if (g_opl_am_phase >= 1.0) g_opl_am_phase -= 1.0;
    g_opl_pm_phase += 6.1 / (double)AUDIO_SR;
    if (g_opl_pm_phase >= 1.0) g_opl_pm_phase -= 1.0;

    double sum = 0.0;
    for (int ch = 0; ch < OPL_CHANNELS; ch++) {
        OplChan *c = &g_opl_ch[ch];
        if (c->op[0].stage == OPL_OFF && c->op[1].stage == OPL_OFF) continue;
        uint8_t fb_con = g_opl_synth_regs[0xC0 + ch];
        int fb = (fb_con >> 1) & 0x07;
        int con = fb_con & 0x01;
        double fb_phase = 0.0;
        if (fb) {
            double avg = (c->prev_mod1 + c->prev_mod2) * 0.5;
            fb_phase = avg * (double)fb * 0.15;
        }
        double mod = opl_op_step(ch, 0, fb_phase);
        double car_phase = con ? 0.0 : mod * 2.0;
        double car = opl_op_step(ch, 1, car_phase);
        c->prev_mod2 = c->prev_mod1;
        c->prev_mod1 = mod;
        sum += con ? (mod + car) * 0.5 : car;
    }
    return sum * OPL_AMP_DEFAULT;
}

/* ---- AY8930 (Covox Sound Master) PSG engine --------------------------- */

#define AY_CLOCK 1789772.5
#define AY_AMP_DEFAULT 2500.0

typedef struct {
    double phase;        /* fractional envelope step accumulator */
    int step;
    int attack;
    int hold;
    int alternate;
    int holding;
    int volume;          /* 0..31 */
} AyEnv;

typedef struct {
    uint8_t reg[0x20];
    uint8_t mode;        /* high nibble of register 0x0D */
    double tone_phase[3];
    uint32_t noise_lfsr;
    double noise_phase;
    AyEnv env[3];
} AyChip;

static AyChip g_ay[4];

/* Duty cycle high fractions for AY8930 duty codes 0..8 (3.125%..96.875%). */
static const double g_ay_duty[9] = {
    1.0 / 32.0, 2.0 / 32.0, 4.0 / 32.0, 8.0 / 32.0,
    16.0 / 32.0, 24.0 / 32.0, 28.0 / 32.0, 30.0 / 32.0, 31.0 / 32.0
};

static int ay_is_expanded(uint8_t mode)
{
    return (mode & 0x0E) == 0x0A;
}

/* Map an index-port latch (0..0x0F) to the 32-entry banked register file. */
static int ay_effective_reg(uint8_t mode, uint8_t latch)
{
    latch &= 0x0F;
    if (latch == 0x0D) return 0x0D;       /* shared mode/bank/shape register */
    int exp = ay_is_expanded(mode);
    int off = exp ? ((mode & 1) ? 0x10 : 0) : 0;
    return (int)latch + off;
}

static void ay_env_set_shape(AyEnv *e, uint8_t shape)
{
    e->attack = (shape & 0x04) ? 0x1F : 0x00;
    if ((shape & 0x08) == 0) {
        e->hold = 1;
        e->alternate = (e->attack != 0) ? 1 : 0;
    } else {
        e->hold = shape & 0x01;
        e->alternate = (shape >> 1) & 0x01;
    }
    e->step = 0x1F;
    e->holding = 0;
    e->volume = e->step ^ e->attack;
    e->phase = 0.0;
}

static void ay_chip_reset(AyChip *c)
{
    memset(c->reg, 0, sizeof c->reg);
    c->mode = 0;
    for (int i = 0; i < 3; i++) {
        c->tone_phase[i] = 0.0;
        ay_env_set_shape(&c->env[i], 0);
    }
    c->noise_lfsr = 0x1FFFFu;
    c->noise_phase = 0.0;
}

/* Data write into the synth chip, applying AY8930 banking/mode semantics. */
static void ay_apply_reg(int idx, uint8_t latch, uint8_t val)
{
    AyChip *c = &g_ay[idx];
    uint8_t old_mode = c->mode;
    int r = ay_effective_reg(old_mode, latch);
    c->reg[r] = val;
    if (r == 0x0D) {
        uint8_t new_mode = (val >> 4) & 0x0F;
        int old_exp = ay_is_expanded(old_mode);
        int new_exp = ay_is_expanded(new_mode);
        c->mode = new_mode;
        if (old_exp != new_exp) {
            /* Datasheet: crossing the expanded-mode boundary clears all
             * registers except the high bits of 0x0D (0x0D low nibble is
             * written below). */
            for (int i = 0; i < 0x0D; i++) c->reg[i] = 0;
            for (int i = 0x10; i < 0x1D; i++) c->reg[i] = 0;
            c->reg[0x0D] = val;
            ay_env_set_shape(&c->env[0], val & 0x0F);
            ay_env_set_shape(&c->env[1], 0);
            ay_env_set_shape(&c->env[2], 0);
        } else {
            ay_env_set_shape(&c->env[0], val & 0x0F);
        }
    } else if (r == 0x14) {
        ay_env_set_shape(&c->env[1], val & 0x0F);
    } else if (r == 0x15) {
        ay_env_set_shape(&c->env[2], val & 0x0F);
    }
}

static void ay_env_tick(AyEnv *e, double step_inc)
{
    if (!e->holding) {
        e->phase += step_inc;
        int guard = 0;
        while (e->phase >= 1.0 && guard++ < 64) {
            e->phase -= 1.0;
            e->step--;
            if (e->step < 0) {
                if (e->hold) {
                    if (e->alternate) e->attack ^= 0x1F;
                    e->holding = 1;
                    e->step = 0;
                } else {
                    if (e->alternate && (e->step & 0x20)) e->attack ^= 0x1F;
                    e->step &= 0x1F;
                }
            }
        }
        if (e->phase > 1.0) e->phase = 0.0;
    }
    e->volume = e->step ^ e->attack;
}

static unsigned ay_env_period(const AyChip *c, int ch, int expanded)
{
    if (!expanded) {
        return (unsigned)c->reg[0x0B] | ((unsigned)c->reg[0x0C] << 8);
    }
    if (ch == 0)
        return (unsigned)c->reg[0x0B] | ((unsigned)c->reg[0x0C] << 8);
    if (ch == 1)
        return (unsigned)c->reg[0x10] | ((unsigned)c->reg[0x11] << 8);
    return (unsigned)c->reg[0x12] | ((unsigned)c->reg[0x13] << 8);
}

static double ay_next_sample(double rate)
{
    int active = g_covox_active;
    if (active < 0 || active >= 4) return 0.0;
    AyChip *c = &g_ay[active];
    int expanded = ay_is_expanded(c->mode);

    /* Envelopes: AY8930 32-step generators clocked at fclk/(8*EP); compat
     * mode shares channel A's envelope across all voices. */
    int env_count = expanded ? 3 : 1;
    for (int e = 0; e < env_count; e++) {
        unsigned ep = ay_env_period(c, e, expanded);
        if (ep == 0) ep = 1;
        double step_rate = AY_CLOCK / (8.0 * (double)ep);
        ay_env_tick(&c->env[e], step_rate / rate);
    }

    /* Noise LFSR (AY8930 17-bit, taps bit0 ^ bit2). */
    unsigned np = expanded ? (unsigned)(c->reg[0x06] ? c->reg[0x06] : 1)
                           : (unsigned)((c->reg[0x06] & 0x1F) ? (c->reg[0x06] & 0x1F) : 1);
    double noise_rate = AY_CLOCK / ((expanded ? 8.0 : 16.0) * (double)np);
    c->noise_phase += noise_rate / rate;
    int guard = 0;
    while (c->noise_phase >= 1.0 && guard++ < 64) {
        c->noise_phase -= 1.0;
        uint32_t lfsr = c->noise_lfsr;
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2)) & 1u;
        lfsr = (lfsr >> 1) | (bit << 16);
        lfsr &= 0x1FFFFu;
        if (lfsr == 0) lfsr = 1;
        c->noise_lfsr = lfsr;
    }
    if (c->noise_phase > 1.0) c->noise_phase = 0.0;
    int noise_high = (int)(c->noise_lfsr & 1u);

    uint8_t mixer = c->reg[0x07];
    double sum = 0.0;
    for (int ch = 0; ch < 3; ch++) {
        int tone_dis = (mixer >> ch) & 1;
        int noise_dis = (mixer >> (ch + 3)) & 1;
        unsigned period;
        if (expanded) {
            period = (unsigned)c->reg[2 * ch] |
                     ((unsigned)c->reg[2 * ch + 1] << 8);
        } else {
            period = (unsigned)c->reg[2 * ch] |
                     (((unsigned)c->reg[2 * ch + 1] & 0x0F) << 8);
        }
        if (period == 0) period = 1;
        double freq = AY_CLOCK / ((expanded ? 8.0 : 16.0) * (double)period);
        double ph = c->tone_phase[ch] + freq / rate;
        ph -= (double)(long long)ph;
        if (ph < 0.0) ph += 1.0;
        c->tone_phase[ch] = ph;
        int tone_high;
        if (expanded) {
            int duty = c->reg[0x16 + ch] & 0x0F;
            if (duty > 8) duty = 8;
            tone_high = (ph < g_ay_duty[duty]) ? 1 : 0;
        } else {
            tone_high = (ph < 0.5) ? 1 : 0;
        }
        int amp_reg = c->reg[0x08 + ch];
        int env_enabled = (amp_reg & 0x20) != 0;
        int amp = env_enabled ? (expanded ? c->env[ch].volume : c->env[0].volume)
                              : (amp_reg & 0x1F);
        if (g_ref_synth && !expanded) {
            /* Compat mode: 4-bit volume, envelope flag in bit 4, 3 dB steps. */
            amp = (amp_reg & 0x10) ? c->env[0].volume >> 1 : amp_reg & 0x0F;
            if (amp) amp = 2 * amp + 1;
        }
        double gain = g_ay_gain[amp & 31];
        if (gain <= 0.0) continue;
        if (tone_dis && noise_dis) continue;  /* both disabled: DC, inaudible */
        int high = (tone_high | tone_dis) & (noise_high | noise_dis);
        sum += high ? gain : -gain;
    }
    return sum * AY_AMP_DEFAULT;
}

/* ---- SN76489 (Tandy) PSG engine --------------------------------------- */

#define TANDY_CLOCK 3579545.0
#define TANDY_AMP_DEFAULT 2200.0

typedef struct {
    unsigned period[3];     /* 10-bit tone periods */
    unsigned vol[4];        /* 0..15 attenuation (0 = loudest, 15 = off) */
    unsigned noise_ctrl;    /* latched noise register bits 0..2 */
    int latch;              /* current latched register 0..7 */
    int have_latch;
    double phase[3];
    uint32_t lfsr;
    double noise_phase;
} TandyState;

static TandyState g_tandy;

static void tandy_apply_byte(uint8_t b)
{
    if (b & 0x80) {
        int reg = (b >> 4) & 0x07;
        int data = b & 0x0F;
        g_tandy.latch = reg;
        g_tandy.have_latch = 1;
        if (reg & 1) {
            g_tandy.vol[reg >> 1] = (unsigned)data & 0x0F;
        } else if (reg == 6) {
            g_tandy.noise_ctrl = (unsigned)data & 0x07;
            /* Writing the noise register also reloads the shift register. */
            if (g_ref_synth) g_tandy.lfsr = 0x4000u;
        } else {
            int ch = reg >> 1;
            g_tandy.period[ch] = (g_tandy.period[ch] & 0x3F0u) | (unsigned)(data & 0x0F);
        }
    } else if (g_tandy.have_latch) {
        int reg = g_tandy.latch;
        if ((reg & 1) == 0 && reg != 6) {
            int ch = reg >> 1;
            g_tandy.period[ch] = (g_tandy.period[ch] & 0x00Fu) |
                                 ((unsigned)(b & 0x3F) << 4);
        }
    }
}

static void tandy_noise_tick(unsigned ctrl)
{
    /* SN76489: 15-bit shift register, taps bit0 and bit1, feedback into
     * bit14, output bit0 (negated by the board).  Bit2 selects white noise;
     * periodic mode holds the second tap at 0. */
    uint32_t lfsr = g_tandy.lfsr;
    int tap1 = (lfsr & 1u) != 0;
    int tap2 = (lfsr & 2u) != 0;
    int white = (ctrl & 4u) != 0;
    int feedback = (tap1 != (white && tap2));
    lfsr >>= 1;
    if (feedback) lfsr |= 0x4000u;
    lfsr &= 0x7FFFu;
    if (lfsr == 0) lfsr = 0x4000u;
    g_tandy.lfsr = lfsr;
}

static double tandy_next_sample(double rate)
{
    double sum = 0.0;
    for (int ch = 0; ch < 3; ch++) {
        unsigned v = g_tandy.vol[ch];
        unsigned p = g_tandy.period[ch] & 0x3FFu;
        if (p == 0) p = 1024;
        double freq = TANDY_CLOCK / (32.0 * (double)p);
        g_tandy.phase[ch] += freq / rate;
        if (g_tandy.phase[ch] >= 1.0)
            g_tandy.phase[ch] -= (double)(long long)g_tandy.phase[ch];
        if (v >= 15 || freq > 20000.0) continue;
        double sq = (g_tandy.phase[ch] < 0.5) ? 1.0 : -1.0;
        sum += sq * g_tandy_gain[v];
    }
    if (g_tandy.vol[3] < 15) {
        unsigned ctrl = g_tandy.noise_ctrl & 0x07;
        unsigned idx = ctrl & 3u;
        double shift_rate;
        if (idx == 3u) {
            /* Noise rate follows channel 2's tone period doubled. */
            unsigned p2 = g_tandy.period[2] & 0x3FFu;
            if (p2 == 0) p2 = 1024;
            shift_rate = TANDY_CLOCK / (16.0 * (double)(p2 << 1));
        } else {
            static const unsigned noise_period[3] = { 32u, 64u, 128u };
            shift_rate = TANDY_CLOCK / (16.0 * (double)noise_period[idx]);
        }
        g_tandy.noise_phase += shift_rate / rate;
        int guard = 0;
        while (g_tandy.noise_phase >= 1.0 && guard++ < 64) {
            g_tandy.noise_phase -= 1.0;
            tandy_noise_tick(ctrl);
        }
        if (g_tandy.noise_phase > 1.0) g_tandy.noise_phase = 0.0;
        double n = (g_tandy.lfsr & 1u) ? -1.0 : 1.0;
        sum += n * g_tandy_gain[g_tandy.vol[3]];
    }
    return sum * TANDY_AMP_DEFAULT;
}

/* Both PSGs switch far above the output rate.  Averaging a few sub-samples
 * keeps their square-wave harmonics from folding back as audible tones. */
#define PSG_OVERSAMPLE 8

static double psg_ref_next_sample(void)
{
    double sum = 0.0;
    for (int i = 0; i < PSG_OVERSAMPLE; i++) {
        sum += ay_next_sample((double)AUDIO_SR * PSG_OVERSAMPLE);
        sum += tandy_next_sample((double)AUDIO_SR * PSG_OVERSAMPLE);
    }
    return sum / PSG_OVERSAMPLE;
}

/* ---- event drain / state reset ---------------------------------------- */

static void audio_drain_events(void)
{
    unsigned t = g_ev_tail;
    while (t != g_ev_head) {
        AUD_BARRIER();   /* read the entry only after seeing the new head */
        AudEvent e = g_evq[t];
        t = (t + 1u) & (AUD_EVQ_SIZE - 1u);
        if (e.kind == AUD_EV_OPL) {
            opl_apply_reg(e.reg, e.val);
        } else if (e.kind >= AUD_EV_AY0 && e.kind <= AUD_EV_AY3) {
            ay_apply_reg((int)(e.kind - AUD_EV_AY0), e.reg, e.val);
        } else if (e.kind == AUD_EV_TANDY) {
            tandy_apply_byte(e.val);
        }
    }
    AUD_BARRIER();
    g_ev_tail = t;
}

void audio_offline_reset(void)
{
    synth_tables_init();
    g_opl_addr = 0;
    g_opl_status = 0;
    g_opl_timer_flags = 0;
    g_opl_timer_a_rem = g_opl_timer_b_rem = 0;
    g_opl_timer_a_run = g_opl_timer_b_run = 0;
    memset(g_opl_regs, 0, sizeof g_opl_regs);
    g_opl_writes = g_opl_reads = 0;
    memset(g_opl_synth_regs, 0, sizeof g_opl_synth_regs);
    memset(g_opl_ch, 0, sizeof g_opl_ch);
    for (int ch = 0; ch < OPL_CHANNELS; ch++) {
        for (int o = 0; o < 2; o++) {
            g_opl_ch[ch].op[o].stage = OPL_RELEASE;
            g_opl_ch[ch].op[o].env_att = 1023;
            g_opl_ch[ch].op[o].phase = 0.0;
        }
    }
    memset(&g_oplr, 0, sizeof g_oplr);
    g_opl_env_fp = 0;
    g_opl_env_counter = 0;
    g_opl_am_phase = g_opl_pm_phase = 0.0;
    memset(g_covox_addr, 0, sizeof g_covox_addr);
    memset(g_covox_regs, 0, sizeof g_covox_regs);
    memset(g_covox_mode, 0, sizeof g_covox_mode);
    g_covox_active = -1;
    g_covox_writes = g_covox_reads = 0;
    g_tandy_last = 0;
    g_tandy_writes = 0;
    memset(&g_tandy, 0, sizeof g_tandy);
    for (int i = 0; i < 4; i++) g_tandy.vol[i] = 15;
    g_tandy.lfsr = 0x4000u;
    for (int i = 0; i < 4; i++) ay_chip_reset(&g_ay[i]);
    g_ev_head = g_ev_tail = 0;
    g_ev_pushed = 0;
    g_ev_dropped = 0;
    g_phase = 0.0;
    g_speaker_on = 0;
    g_speaker_freq = 291;
    g_master_gain = 1.0f;
    g_master_mute = 0;
}

void audio_offline_render(int16_t *buf, unsigned nsamp)
{
    audio_fill(buf, nsamp);
}

/* ---- port I/O models --------------------------------------------------- */

static int covox_lookup(uint16_t port, int *idx, int *off)
{
    for (int i = 0; i < 4; i++) {
        if (port >= g_covox_bases[i] && port <= g_covox_bases[i] + 5) {
            *idx = i;
            *off = (int)(port - g_covox_bases[i]);
            return 1;
        }
    }
    return 0;
}

/* Update the immediate guest-visible readback file with AY8930 banking. */
static void covox_file_write(int idx, uint8_t latch, uint8_t val)
{
    uint8_t old_mode = g_covox_mode[idx];
    int r = ay_effective_reg(old_mode, latch);
    g_covox_regs[idx][r] = val;
    if (r == 0x0D) {
        uint8_t new_mode = (val >> 4) & 0x0F;
        int old_exp = ay_is_expanded(old_mode);
        int new_exp = ay_is_expanded(new_mode);
        g_covox_mode[idx] = new_mode;
        if (old_exp != new_exp) {
            for (int i = 0; i < 0x0D; i++) g_covox_regs[idx][i] = 0;
            for (int i = 0x10; i < 0x1D; i++) g_covox_regs[idx][i] = 0;
            g_covox_regs[idx][0x0D] = val;
        }
    }
}

static void opl_timer_update_status(void)
{
    uint8_t reg4 = g_opl_regs[0x04];
    int irq = ((g_opl_timer_flags & 0x40) && !(reg4 & 0x40)) ||
              ((g_opl_timer_flags & 0x20) && !(reg4 & 0x20));
    g_opl_status = (uint8_t)(g_opl_timer_flags | (irq ? 0x80 : 0));
}

static void opl_timer_advance_one_read(void)
{
    if (g_opl_timer_a_run && g_opl_timer_a_rem) {
        if (--g_opl_timer_a_rem == 0) {
            g_opl_timer_flags |= 0x40;
            g_opl_timer_a_rem = 1024u - ((unsigned)g_opl_regs[0x02] << 2);
            if (g_opl_timer_a_rem == 0) g_opl_timer_a_rem = 1;
            opl_timer_update_status();
        }
    }
    if (g_opl_timer_b_run && g_opl_timer_b_rem) {
        if (--g_opl_timer_b_rem == 0) {
            g_opl_timer_flags |= 0x20;
            g_opl_timer_b_rem = 16u * (256u - (unsigned)g_opl_regs[0x03]);
            if (g_opl_timer_b_rem == 0) g_opl_timer_b_rem = 1;
            opl_timer_update_status();
        }
    }
}

int audio_sound_port_in8(uint16_t port, uint8_t *val)
{
    if (port == 0x388) {
        g_opl_reads++;
        opl_timer_advance_one_read();
        *val = g_opl_status;
        return 1;
    }
    if (port == 0x389) {
        g_opl_reads++;
        *val = 0xFF;
        return 1;
    }
    int idx, off;
    if (covox_lookup(port, &idx, &off)) {
        if (off == 1) {
            g_covox_reads++;
            int r = ay_effective_reg(g_covox_mode[idx], g_covox_addr[idx]);
            *val = g_covox_regs[idx][r];
        } else {
            *val = 0xFF;
        }
        return 1;
    }
    if (port == 0xC0 || port == 0xC1) {
        *val = 0;
        return 1;
    }
    return 0;
}

int audio_sound_port_out8(uint16_t port, uint8_t val)
{
    if (port == 0x388) {
        g_opl_addr = val;
        return 1;
    }
    if (port == 0x389) {
        g_opl_writes++;
        g_opl_regs[g_opl_addr] = val;
        audio_ev_push(AUD_EV_OPL, g_opl_addr, val);
        if (g_opl_addr == 0x04) {
            if (val & 0x80) {
                g_opl_timer_flags = 0;
            }
            if (val & 0x40) g_opl_timer_flags &= (uint8_t)~0x40u;
            if (val & 0x20) g_opl_timer_flags &= (uint8_t)~0x20u;
            if (val & 0x01) {
                g_opl_timer_a_run = 1;
                g_opl_timer_a_rem = 1024u - ((unsigned)g_opl_regs[0x02] << 2);
                if (g_opl_timer_a_rem == 0) g_opl_timer_a_rem = 1;
            } else {
                g_opl_timer_a_run = 0;
            }
            if (val & 0x02) {
                g_opl_timer_b_run = 1;
                g_opl_timer_b_rem = 16u * (256u - (unsigned)g_opl_regs[0x03]);
                if (g_opl_timer_b_rem == 0) g_opl_timer_b_rem = 1;
            } else {
                g_opl_timer_b_run = 0;
            }
            opl_timer_update_status();
        }
        return 1;
    }
    int idx, off;
    if (covox_lookup(port, &idx, &off)) {
        if (off == 0) {
            g_covox_addr[idx] = val;
            if (g_covox_active < 0) g_covox_active = idx;
        } else if (off == 1) {
            g_covox_writes++;
            g_covox_active = idx;
            uint8_t latch = (uint8_t)(g_covox_addr[idx] & 0x0F);
            covox_file_write(idx, latch, val);
            audio_ev_push((uint8_t)(AUD_EV_AY0 + idx), latch, val);
        }
        return 1;
    }
    if (port == 0xC0 || port == 0xC1) {
        g_tandy_writes++;
        g_tandy_last = val;
        audio_ev_push(AUD_EV_TANDY, 0, val);
        return 1;
    }
    return 0;
}

/* ---- output mixer ------------------------------------------------------ */

void audio_set_speaker(int on, unsigned freq)
{
    if (freq < 20u) freq = 20u;
    /* Keep the real PIT frequency; audio_fill gates ultrasonic values to
     * silence instead of clamping them down into the audible range. */
    if (freq > 1200000u) freq = 1200000u;
    g_speaker_on = on ? 1 : 0;
    g_speaker_freq = freq;
}

static void audio_fill(int16_t *buf, unsigned nsamp)
{
    audio_drain_events();
    int on = g_speaker_on;
    unsigned freq = g_speaker_freq;
    int speaker_audible = on && freq <= AUDIO_SPEAKER_MAX_HZ;
    double step = (double)freq / (double)AUDIO_SR;
    int mute = g_master_mute;
    double gain = (double)g_master_gain;
    int scale = !mute && gain != 1.0;
    for (unsigned i = 0; i < nsamp; i++) {
        double sample = 0.0;
        if (speaker_audible) {
            sample = (g_phase < 0.5) ? AUDIO_AMPLITUDE : -AUDIO_AMPLITUDE;
            g_phase += step;
            if (g_phase >= 1.0) g_phase -= 1.0;
        } else {
            g_phase = 0.0;
        }
        sample += opl_next_sample();
        if (g_ref_synth) {
            sample += psg_ref_next_sample();
        } else {
            sample += ay_next_sample((double)AUDIO_SR);
            sample += tandy_next_sample((double)AUDIO_SR);
        }
        if (mute) sample = 0.0;
        else if (scale) sample *= gain;
        if (sample > 32767.0) sample = 32767.0;
        else if (sample < -32768.0) sample = -32768.0;
        buf[i] = (int16_t)(sample >= 0.0 ? sample + 0.5 : sample - 0.5);
    }
    if (nsamp) {
        AudPcmHook *hook = aud_ptr_load(&g_pcm_hook_active);
        if (hook && hook->fn && !g_pcm_hook_busy) {
            g_pcm_hook_busy = 1;
            AUD_BARRIER();
            hook->fn(hook->user, buf, nsamp, mute,
                     (float)gain);
            AUD_BARRIER();
            g_pcm_hook_busy = 0;
        }
    }
}

/* ---- platform audio backends ------------------------------------------ */

#ifdef AUDIO_OFFLINE_TEST
void audio_init(void)
{
    audio_offline_reset();
    audio_load_master_env();
}
void audio_shutdown(void) { }
#elif defined(_WIN32)
#include <windows.h>
#include <mmsystem.h>

#define AUDIO_NBUF      4

static HWAVEOUT g_wo;
static WAVEHDR g_wh[AUDIO_NBUF];
static int16_t g_abuf[AUDIO_NBUF][AUDIO_NSAMP];
static int g_busy[AUDIO_NBUF];
static volatile int g_quit;
static HANDLE g_thread;

static DWORD WINAPI audio_thread(LPVOID unused)
{
    (void)unused;
    while (!g_quit) {
        for (int i = 0; i < AUDIO_NBUF && !g_quit; i++) {
            if (g_busy[i] && !(g_wh[i].dwFlags & WHDR_DONE)) continue;
            if (g_busy[i]) {
                waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
                g_busy[i] = 0;
            }
            audio_fill(g_abuf[i], AUDIO_NSAMP);
            memset(&g_wh[i], 0, sizeof g_wh[i]);
            g_wh[i].lpData = (LPSTR)g_abuf[i];
            g_wh[i].dwBufferLength = AUDIO_NSAMP * sizeof(int16_t);
            if (waveOutPrepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                continue;
            if (waveOutWrite(g_wo, &g_wh[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR)
                g_busy[i] = 1;
            else
                waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
        }
        Sleep(2);
    }
    return 0;
}

void audio_init(void)
{
    if (g_audio_ready) return;
    audio_offline_reset();
    audio_load_master_env();
    if (getenv("SIMEARTH_HEADLESS") && !getenv("SIMEARTH_AUDIO")) return;
    WAVEFORMATEX wf;
    memset(&wf, 0, sizeof wf);
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 1;
    wf.nSamplesPerSec = AUDIO_SR;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = (WORD)(wf.nChannels * wf.wBitsPerSample / 8);
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    if (waveOutOpen(&g_wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        trace_log("[AUDIO] waveOutOpen failed; running silently\n");
        g_wo = NULL;
        return;
    }
    g_audio_ready = 1;
    g_audio_backend_ok = 1;
    g_quit = 0;
    memset(g_wh, 0, sizeof g_wh);
    memset(g_busy, 0, sizeof g_busy);
    g_phase = 0.0;
    g_thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
}

void audio_shutdown(void)
{
    if (!g_audio_ready) return;
    g_quit = 1;
    if (g_thread) {
        WaitForSingleObject(g_thread, 1000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    if (g_wo) {
        waveOutReset(g_wo);
        for (int i = 0; i < AUDIO_NBUF; i++) {
            if (g_busy[i]) waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
        }
        waveOutClose(g_wo);
        g_wo = NULL;
    }
    g_audio_ready = 0;
}
#elif defined(SIMEARTH_USE_SDL2)
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>

static SDL_AudioDeviceID g_dev;
static char g_sdl_audio_driver[32];

static void SDLCALL audio_sdl_callback(void *userdata, Uint8 *stream, int len)
{
    (void)userdata;
    if (len <= 0) return;
    unsigned nsamp = (unsigned)len / (unsigned)sizeof(int16_t);
    audio_fill((int16_t *)(void *)stream, nsamp);
}

void audio_init(void)
{
    if (g_audio_ready) return;
    audio_offline_reset();
    audio_load_master_env();
    if (getenv("SIMEARTH_HEADLESS") && !getenv("SIMEARTH_AUDIO")) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        trace_log("[AUDIO] SDL_InitSubSystem(audio) failed: %s\n", SDL_GetError());
        return;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    SDL_zero(have);
    want.freq = AUDIO_SR;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = AUDIO_NSAMP;
    want.callback = audio_sdl_callback;
    g_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_dev == 0) {
        trace_log("[AUDIO] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return;
    }
    const char *drv = SDL_GetCurrentAudioDriver();
    snprintf(g_sdl_audio_driver, sizeof g_sdl_audio_driver, "%s",
             drv && *drv ? drv : "unknown");
    trace_log("[AUDIO] SDL audio opened driver=%s freq=%d channels=%u\n",
              g_sdl_audio_driver, have.freq, (unsigned)have.channels);
    g_phase = 0.0;
    g_audio_ready = 1;
    g_audio_backend_ok = 1;
    SDL_PauseAudioDevice(g_dev, 0);
}

void audio_shutdown(void)
{
    if (!g_audio_ready) return;
    if (g_dev) {
        SDL_PauseAudioDevice(g_dev, 1);
        SDL_CloseAudioDevice(g_dev);
        g_dev = 0;
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_audio_ready = 0;
}
#else
void audio_init(void)
{
    audio_offline_reset();
    audio_load_master_env();
}
void audio_shutdown(void) { }
#endif

void audio_report(void)
{
    if (!trace_enabled()) return;
    fprintf(stderr, "[AUDIO] backend=%s",
#ifdef _WIN32
            g_audio_backend_ok ? "winmm" : "silent"
#elif defined(SIMEARTH_USE_SDL2)
            g_audio_backend_ok ? "sdl2" : "silent"
#else
            "silent"
#endif
    );
#if defined(SIMEARTH_USE_SDL2) && !defined(_WIN32)
    if (g_audio_backend_ok && g_sdl_audio_driver[0])
        fprintf(stderr, " driver=%s", g_sdl_audio_driver);
#endif
    fprintf(stderr, " speaker=%s freq=%u\n",
            g_speaker_on ? "on" : "off", g_speaker_freq);
    if (g_opl_writes || g_opl_reads || g_covox_writes || g_covox_reads ||
        g_tandy_writes) {
        fprintf(stderr, "[AUDIO] ports: adlib=%lu/%lu(c%02X) covox=%lu/%lu@%04X tandy=%lu(last=%02X)\n",
                g_opl_writes, g_opl_reads, g_opl_status,
                g_covox_writes, g_covox_reads,
                g_covox_active >= 0 ? g_covox_bases[g_covox_active] : 0,
                g_tandy_writes, g_tandy_last);
        fprintf(stderr, "[AUDIO] synth: events=%lu dropped=%lu\n",
                g_ev_pushed, g_ev_dropped);
    }
}
