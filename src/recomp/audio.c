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
 * Signal path (audio_mixer.h, docs/AUDIO.md sections 7 and 8): the speaker has
 * an optional low-pass filter, each engine has a gain, their sum gets master gain/mute, the optional limiter and int16
 * conversion, then the audio.pcm hook.  All of that is mono.  Balance and mono
 * only decide how much of the result each output channel gets.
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
#include "audio_mixer.h"
#include "audio_output.h"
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

/* AUDIO_FORCE_SDL lets a test build the SDL2 backend on Windows. */
#if defined(AUDIO_OFFLINE_TEST) || defined(AUDIO_TEST_BACKEND)
#elif defined(_WIN32) && !defined(AUDIO_FORCE_SDL)
#define AUDIO_BACKEND_WINMM
#elif defined(SIMEARTH_USE_SDL2)
#define AUDIO_BACKEND_SDL
#endif

static volatile int g_speaker_on;
static volatile unsigned g_speaker_freq = 291;
static int g_audio_ready;         /* an output stream is running */
static int g_audio_backend_ok;   /* one was opened; kept for reporting */

/* Host-side master output gain/mute.  Applied only at the final mixed PCM
 * sample boundary (audio_fill); guest timing and synth amplitudes are
 * untouched.  Defaults (1.0, unmuted) are a bit-exact pass-through. */
static volatile float g_master_gain = 1.0f;
static volatile unsigned g_mute_sources;     /* AUDIO_MUTE_*, 0 = not muted */

void audio_set_master_volume(float gain)
{
    if (!(gain >= 0.0f)) gain = 0.0f;   /* also catches NaN */
    else if (gain > 1.0f) gain = 1.0f;
    g_master_gain = gain;
}

void audio_set_mute_source(unsigned source, int on)
{
    g_mute_sources = on ? g_mute_sources | source : g_mute_sources & ~source;
}

unsigned audio_mute_sources(void)
{
    return g_mute_sources;
}

void audio_set_master_mute(int mute)
{
    audio_set_mute_source(AUDIO_MUTE_USER, mute);
}

int audio_get_master_mute(void)
{
    return (g_mute_sources & AUDIO_MUTE_USER) != 0;
}

/* Mixer controls.  The main thread writes them and the audio thread reads each
 * one once per block.  Every value is an independent aligned int, so a read is
 * never torn on x64 or ARM64 and no ordering between them is needed. */
static volatile int g_mix_gain[AUDIO_SRC_COUNT] = { 100, 100, 100, 100 };
static volatile int g_mix_balance, g_mix_mono, g_mix_limiter;
static volatile int g_mix_speaker_tone, g_mix_speaker_cutoff = AUDIO_CUTOFF_DEFAULT;
static volatile int g_tone_requests, g_speaker_tone_requests;

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void audio_set_source_gain(AudioSource src, int percent)
{
    if ((unsigned)src < AUDIO_SRC_COUNT)
        g_mix_gain[src] = clamp_int(percent, 0, AUDIO_GAIN_MAX);
}

int audio_get_source_gain(AudioSource src)
{
    return (unsigned)src < AUDIO_SRC_COUNT ? g_mix_gain[src] : 0;
}

void audio_set_balance(int balance) { g_mix_balance = clamp_int(balance, -100, 100); }
int  audio_get_balance(void) { return g_mix_balance; }
void audio_set_mono(int on) { g_mix_mono = on ? 1 : 0; }
int  audio_get_mono(void) { return g_mix_mono; }
void audio_set_limiter(int on) { g_mix_limiter = on ? 1 : 0; }
int  audio_get_limiter(void) { return g_mix_limiter; }

void audio_set_speaker_tone(int tone)
{
    if (tone >= 0 && tone < AUDIO_SPEAKER_TONE_COUNT) g_mix_speaker_tone = tone;
}

int audio_get_speaker_tone(void) { return g_mix_speaker_tone; }

void audio_set_speaker_cutoff(int hz)
{
    g_mix_speaker_cutoff = clamp_int(hz, AUDIO_CUTOFF_MIN, AUDIO_CUTOFF_MAX);
}

int audio_get_speaker_cutoff(void) { return g_mix_speaker_cutoff; }

int audio_get_master_volume(void)
{
    return (int)(g_master_gain * 100.0f + 0.5f);
}

int audio_play_test_tone(void)
{
    if (!g_audio_ready) return 0;
    g_tone_requests++;
    return 1;
}

int audio_play_speaker_tone(void)
{
    if (!g_audio_ready) return 0;
    g_speaker_tone_requests++;
    return 1;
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

/* An integer variable clamped to lo..hi; unset or malformed gives def. */
static int audio_env_int(const char *name, int def, int lo, int hi)
{
    const char *s = getenv(name);
    char *end = NULL;
    long v = s ? strtol(s, &end, 10) : 0;
    if (!s || end == s) return def;
    while (*end == ' ' || *end == '\t') end++;
    if (*end) return def;
    return v < lo ? lo : v > hi ? hi : (int)v;
}

static int audio_env_flag(const char *name)
{
    return audio_env_int(name, 0, -1, 1) != 0;
}

/* Values of SIMEARTH_SPEAKER_TONE, as in host_settings.c. */
static const char *const g_speaker_tone_names[AUDIO_SPEAKER_TONE_COUNT] = {
    "authentic", "softened", "low-pass",
};

static int audio_env_speaker_tone(void)
{
    const char *s = getenv("SIMEARTH_SPEAKER_TONE");
    for (int i = 0; s && i < AUDIO_SPEAKER_TONE_COUNT; i++) {
        const char *a = s, *b = g_speaker_tone_names[i];
        while (*b && (*a == *b || *a + ('a' - 'A') == *b)) { a++; b++; }
        if (!*a && !*b) return i;
    }
    return AUDIO_SPEAKER_AUTHENTIC;
}

/* Read the SIMEARTH_* audio variables once at audio init. */
static void audio_load_env(void)
{
    static const char *const gain_env[AUDIO_SRC_COUNT] = {
        "SIMEARTH_GAIN_SPEAKER", "SIMEARTH_GAIN_ADLIB",
        "SIMEARTH_GAIN_COVOX", "SIMEARTH_GAIN_TANDY",
    };
    int volume = audio_env_int("SIMEARTH_VOLUME", 100, 0, 100);
    int mute = audio_env_flag("SIMEARTH_MUTE");
    audio_set_master_volume((float)volume / 100.0f);
    audio_set_master_mute(mute);
    trace_log("[AUDIO] master volume=%d%% mute=%d\n", volume, mute);
    for (int i = 0; i < AUDIO_SRC_COUNT; i++)
        audio_set_source_gain((AudioSource)i,
                              audio_env_int(gain_env[i], 100, 0, AUDIO_GAIN_MAX));
    audio_set_balance(audio_env_int("SIMEARTH_BALANCE", 0, -100, 100));
    audio_set_mono(audio_env_flag("SIMEARTH_MONO"));
    audio_set_limiter(audio_env_flag("SIMEARTH_LIMITER"));
    trace_log("[AUDIO] mixer speaker=%d adlib=%d covox=%d tandy=%d balance=%d "
              "mono=%d limiter=%d\n", g_mix_gain[AUDIO_SRC_SPEAKER],
              g_mix_gain[AUDIO_SRC_OPL2], g_mix_gain[AUDIO_SRC_AY],
              g_mix_gain[AUDIO_SRC_TANDY], g_mix_balance, g_mix_mono,
              g_mix_limiter);
    audio_set_speaker_tone(audio_env_speaker_tone());
    audio_set_speaker_cutoff(audio_env_int("SIMEARTH_SPEAKER_CUTOFF",
        AUDIO_CUTOFF_DEFAULT, AUDIO_CUTOFF_MIN, AUDIO_CUTOFF_MAX));
    trace_log("[AUDIO] speaker tone=%s cutoff=%d\n",
              g_speaker_tone_names[g_mix_speaker_tone], g_mix_speaker_cutoff);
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
typedef struct {
    uint8_t kind, reg, val;
    unsigned at;                /* aud_now_us() */
} AudEvent;
#define AUD_EVQ_SIZE 4096u
static AudEvent g_evq[AUD_EVQ_SIZE];
static volatile unsigned g_ev_head, g_ev_tail;
static volatile unsigned long g_ev_pushed, g_ev_dropped;

/* Microseconds, wrapping around; 0 if this backend does not need them. */
static unsigned aud_now_us(void);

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
    g_evq[h].at = aud_now_us();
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
static void mix_reset(void);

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

/* Also returns each chip's own output for the meters. */
static double psg_ref_next_sample(double ay_gain, double tandy_gain,
                                  double *ay_out, double *tandy_out)
{
    double sum = 0.0, ay = 0.0, tandy = 0.0;
    for (int i = 0; i < PSG_OVERSAMPLE; i++) {
        double a = ay_next_sample((double)AUDIO_SR * PSG_OVERSAMPLE) * ay_gain;
        double t = tandy_next_sample((double)AUDIO_SR * PSG_OVERSAMPLE) * tandy_gain;
        sum += a;
        sum += t;
        ay += a;
        tandy += t;
    }
    *ay_out = ay / PSG_OVERSAMPLE;
    *tandy_out = tandy / PSG_OVERSAMPLE;
    return sum / PSG_OVERSAMPLE;
}

/* ---- event drain / state reset ---------------------------------------- */

/* Apply queued writes: all of them, or with a limit those made by then. */
static void audio_drain_events(const unsigned *until)
{
    unsigned t = g_ev_tail;
    while (t != g_ev_head) {
        AUD_BARRIER();   /* read the entry only after seeing the new head */
        AudEvent e = g_evq[t];
        if (until && (int)(e.at - *until) > 0) break;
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
    audio_set_master_mute(0);   /* the other sources follow the window */
    mix_reset();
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

/* Speaker changes with their times.  Same rules as the event ring. */
#define SPK_LOG 256u
static struct { unsigned at, freq; int on; } g_spk_log[SPK_LOG];
static volatile unsigned g_spk_head, g_spk_tail;

/* ---- output mixer ------------------------------------------------------ */

void audio_set_speaker(int on, unsigned freq)
{
    if (freq < 20u) freq = 20u;
    /* Keep the real PIT frequency; audio_fill gates ultrasonic values to
     * silence instead of clamping them down into the audible range. */
    if (freq > 1200000u) freq = 1200000u;
    if (g_speaker_on == (on ? 1 : 0) && g_speaker_freq == freq) return;
    g_speaker_on = on ? 1 : 0;
    g_speaker_freq = freq;
    unsigned h = g_spk_head, next = (h + 1u) & (SPK_LOG - 1u);
    if (next == g_spk_tail) return;     /* only its exact time is lost */
    g_spk_log[h].at = aud_now_us();
    g_spk_log[h].on = on ? 1 : 0;
    g_spk_log[h].freq = freq;
    AUD_BARRIER();
    g_spk_head = next;
}

/* The speaker as it was at a time, for blocks that are rendered in parts;
 * without a time as it is now. */
static void speaker_state(const unsigned *until, int *on, unsigned *freq)
{
    static int was_on;
    static unsigned was_freq;
    unsigned t = g_spk_tail, head = g_spk_head;
    AUD_BARRIER();
    if (!until) {
        t = head;
        was_on = g_speaker_on;
        was_freq = g_speaker_freq;
    }
    while (t != head && (int)(g_spk_log[t].at - *until) <= 0) {
        was_on = g_spk_log[t].on;
        was_freq = g_spk_log[t].freq;
        t = (t + 1u) & (SPK_LOG - 1u);
    }
    AUD_BARRIER();
    g_spk_tail = t;
    *on = was_on;
    *freq = was_freq;
}

/* A gain that moves to each new target in a straight 10 ms line. */
#define MIX_RAMP_SAMPLES (AUDIO_SR / 100u)
typedef struct { double value, target, step; unsigned left; } MixRamp;

static void mix_ramp_to(MixRamp *r, double target, int now)
{
    if (now) {
        r->value = r->target = target;
        r->left = 0;
    } else if (target != r->target) {
        r->target = target;
        r->step = (target - r->value) / MIX_RAMP_SAMPLES;
        r->left = MIX_RAMP_SAMPLES;
    }
}

static double mix_ramp_next(MixRamp *r)
{
    if (r->left) {
        r->value += r->step;
        if (--r->left == 0) r->value = r->target;
    }
    return r->value;
}

/* Peak limiter without look-ahead, so it adds no delay.  It turns down at once
 * when a peak passes the ceiling, holds for 20 ms and then recovers with a
 * time constant of 0.2 s (95% after 0.6 s). */
#define MIX_LIMIT_CEILING 29204.0       /* -1 dBFS */
#define MIX_LIMIT_HOLD    (AUDIO_SR / 50u)
#define MIX_LIMIT_RELEASE (1.0 / (0.2 * AUDIO_SR))

/* A test tone: its waveform's phase and a level that fades in and out. */
typedef struct {
    int seen;                   /* requests handled so far */
    unsigned left;
    double phase;
    MixRamp level;
} MixTone;

#define MIX_TONE_SAMPLES  AUDIO_SR
#define MIX_TONE_HZ       440.0
#define MIX_METER_FALL    (0.3 * AUDIO_SR)

/* Audio thread only. */
static struct {
    int fresh, fresh_out;       /* take the first settings without a fade */
    MixRamp gain[AUDIO_SRC_COUNT], master, limit, left, right;
    double limit_gain;
    unsigned limit_hold;
    MixTone tone, speaker_tone;
    /* Speaker filter: two one-pole stages, their coefficients and how much of
     * the filtered signal is used. */
    MixRamp wet, coef[2];
    double pole[2];
} g_mix;

/* Written by the audio thread, read by anyone; independent ints as above. */
static volatile int g_meter_src[AUDIO_SRC_COUNT], g_meter_out[2];
static volatile int g_meter_limit = 100;
static volatile unsigned g_meter_clipped;

static void mix_reset(void)
{
    memset(&g_mix, 0, sizeof g_mix);
    g_mix.fresh = g_mix.fresh_out = 1;
    g_mix.limit_gain = 1.0;
    g_mix.tone.seen = g_tone_requests;
    g_mix.speaker_tone.seen = g_speaker_tone_requests;
    g_mix_speaker_tone = AUDIO_SPEAKER_AUTHENTIC;
    g_mix_speaker_cutoff = AUDIO_CUTOFF_DEFAULT;
    for (int i = 0; i < AUDIO_SRC_COUNT; i++) {
        g_mix_gain[i] = 100;
        g_meter_src[i] = 0;
    }
    g_mix_balance = g_mix_mono = g_mix_limiter = 0;
    g_meter_out[0] = g_meter_out[1] = 0;
    g_meter_limit = 100;
    g_meter_clipped = 0;
}

static double mix_abs(double v) { return v < 0.0 ? -v : v; }

static void mix_peak(double *peak, double v)
{
    v = mix_abs(v);
    if (v > *peak) *peak = v;
}

static int16_t mix_round(double v)
{
    return (int16_t)(v >= 0.0 ? v + 0.5 : v - 0.5);
}

static int mix_meter(int old, double peak, unsigned nsamp)
{
    double keep = 1.0 - (double)nsamp / MIX_METER_FALL;
    int fallen = keep > 0.0 ? (int)(old * keep) : 0;
    int now = (int)(peak + 0.5);
    return now > fallen ? now : fallen;
}

/* The gain that keeps this sample at or below the ceiling. */
static double mix_limit_gain(double sample)
{
    double mag = mix_abs(sample);
    double need = mag > MIX_LIMIT_CEILING ? MIX_LIMIT_CEILING / mag : 1.0;
    double g = g_mix.limit_gain;
    if (need < 1.0 && need <= g) {
        g = need;
        g_mix.limit_hold = MIX_LIMIT_HOLD;
    } else if (g_mix.limit_hold) {
        g_mix.limit_hold--;
    } else if (g < 1.0) {
        g += (1.0 - g) * MIX_LIMIT_RELEASE;
        if (g > 0.9999) g = 1.0;
        if (g > need) g = need;
    }
    g_mix.limit_gain = g;
    return g;
}

/* Start or extend a tone that was asked for since the last block. */
static void mix_tone_poll(MixTone *t, int requests)
{
    if (requests == t->seen) return;
    t->seen = requests;
    if (!t->left) t->phase = 0.0;
    t->left = MIX_TONE_SAMPLES;
    mix_ramp_to(&t->level, 1.0, 0);
}

static double mix_tone_next(MixTone *t, int square)
{
    if (!t->left) return 0.0;
    if (t->left == MIX_RAMP_SAMPLES) mix_ramp_to(&t->level, 0.0, 0);
    t->left--;
    double v = square ? (t->phase < 0.5 ? 1.0 : -1.0)
                      : g_sin_tab[(int)(t->phase * 1024.0) & 1023];
    t->phase += MIX_TONE_HZ / (double)AUDIO_SR;
    if (t->phase >= 1.0) t->phase -= 1.0;
    return v * mix_ramp_next(&t->level) * AUDIO_AMPLITUDE;
}

/* ---- PC speaker filter ---- */

#define SPEAKER_SOFT_HZ 2000

/* The a in y += a * (x - y) that makes `stages` equal stages together 3 dB
 * down at hz.  With b = 1 - cos(w) and k = g / (1 - g), where g is the power
 * one stage passes at hz, it solves a^2 + 2kb*a - 2kb = 0. */
static double speaker_coef(int hz, int stages)
{
    double s = poly_sin(AUDIO_PI * (double)hz / (double)AUDIO_SR);
    double k = stages == 2 ? 2.414213562373095 : 1.0;
    double kb = k * 2.0 * s * s;
    double v = kb * kb + 2.0 * kb, r = 1.0;
    for (int i = 0; i < 12; i++) r = 0.5 * (r + v / r);     /* sqrt(v) */
    return r - kb;
}

/* Take this block's settings.  Softened uses one stage: with coefficient 1 the
 * second one passes everything. */
static void speaker_filter_update(int fresh)
{
    int tone = g_mix_speaker_tone;
    if (tone != AUDIO_SPEAKER_AUTHENTIC) {
        int now = fresh || (!g_mix.wet.left && g_mix.wet.value == 0.0);
        int low = tone == AUDIO_SPEAKER_LOWPASS;
        double a = low ? speaker_coef(g_mix_speaker_cutoff, 2)
                       : speaker_coef(SPEAKER_SOFT_HZ, 1);
        mix_ramp_to(&g_mix.coef[0], a, now);
        mix_ramp_to(&g_mix.coef[1], low ? a : 1.0, now);
    }
    mix_ramp_to(&g_mix.wet, tone != AUDIO_SPEAKER_AUTHENTIC ? 1.0 : 0.0, fresh);
}

/* Each stage moves part of the way to its input, so the output never leaves
 * the input's range, whatever the coefficients do meanwhile. */
static double speaker_filter_next(double x)
{
    double wet = mix_ramp_next(&g_mix.wet), y = x;
    if (wet <= 0.0) {
        g_mix.pole[0] = g_mix.pole[1] = x;
        return x;
    }
    for (int i = 0; i < 2; i++) {
        double p = g_mix.pole[i];
        p += mix_ramp_next(&g_mix.coef[i]) * (y - p);
        /* End a decay before it gets denormal; also drops NaN. */
        if (!(mix_abs(p) >= 1e-6)) p = 0.0;
        g_mix.pole[i] = y = p;
    }
    return x + wet * (y - x);
}

/* Render one mono block up to and including the audio.pcm hook, with what the
 * game did until then (NULL = until now). */
static void audio_fill_until(int16_t *buf, unsigned nsamp, const unsigned *until)
{
    if (!nsamp) return;
    audio_drain_events(until);
    int on;
    unsigned freq;
    speaker_state(until, &on, &freq);
    int speaker_audible = on && freq <= AUDIO_SPEAKER_MAX_HZ;
    double step = (double)freq / (double)AUDIO_SR;
    int mute = g_mute_sources != 0;
    double gain = (double)g_master_gain;
    double peak[AUDIO_SRC_COUNT] = { 0.0 };
    double limit_min = 1.0;
    unsigned clipped = 0;

    int fresh = g_mix.fresh;
    g_mix.fresh = 0;
    for (int s = 0; s < AUDIO_SRC_COUNT; s++)
        mix_ramp_to(&g_mix.gain[s], g_mix_gain[s] / 100.0, fresh);
    mix_ramp_to(&g_mix.master, mute ? 0.0 : gain, fresh);
    mix_ramp_to(&g_mix.limit, g_mix_limiter ? 1.0 : 0.0, fresh);
    speaker_filter_update(fresh);
    mix_tone_poll(&g_mix.tone, g_tone_requests);
    mix_tone_poll(&g_mix.speaker_tone, g_speaker_tone_requests);

    for (unsigned i = 0; i < nsamp; i++) {
        double src[AUDIO_SRC_COUNT], g[AUDIO_SRC_COUNT];
        for (int s = 0; s < AUDIO_SRC_COUNT; s++)
            g[s] = mix_ramp_next(&g_mix.gain[s]);
        double sample = 0.0;
        if (speaker_audible) {
            sample = (g_phase < 0.5) ? AUDIO_AMPLITUDE : -AUDIO_AMPLITUDE;
            g_phase += step;
            if (g_phase >= 1.0) g_phase -= 1.0;
        } else {
            g_phase = 0.0;
        }
        if (g_mix.speaker_tone.left) sample += mix_tone_next(&g_mix.speaker_tone, 1);
        sample = speaker_filter_next(sample);
        /* Keep this order of additions: it decides the last bit. */
        sample *= g[AUDIO_SRC_SPEAKER];
        src[AUDIO_SRC_SPEAKER] = sample;
        src[AUDIO_SRC_OPL2] = opl_next_sample() * g[AUDIO_SRC_OPL2];
        sample += src[AUDIO_SRC_OPL2];
        if (g_ref_synth) {
            sample += psg_ref_next_sample(g[AUDIO_SRC_AY], g[AUDIO_SRC_TANDY],
                                          &src[AUDIO_SRC_AY],
                                          &src[AUDIO_SRC_TANDY]);
        } else {
            src[AUDIO_SRC_AY] = ay_next_sample((double)AUDIO_SR) * g[AUDIO_SRC_AY];
            src[AUDIO_SRC_TANDY] = tandy_next_sample((double)AUDIO_SR) *
                                   g[AUDIO_SRC_TANDY];
            sample += src[AUDIO_SRC_AY];
            sample += src[AUDIO_SRC_TANDY];
        }
        for (int s = 0; s < AUDIO_SRC_COUNT; s++) mix_peak(&peak[s], src[s]);

        sample += mix_tone_next(&g_mix.tone, 0);
        sample *= mix_ramp_next(&g_mix.master);
        double wet = mix_ramp_next(&g_mix.limit);
        if (wet > 0.0) {
            double lg = 1.0 + wet * (mix_limit_gain(sample) - 1.0);
            if (lg < limit_min) limit_min = lg;
            sample *= lg;
        } else {
            g_mix.limit_gain = 1.0;
            g_mix.limit_hold = 0;
        }
        if (sample > 32767.0) { sample = 32767.0; clipped++; }
        else if (sample < -32768.0) { sample = -32768.0; clipped++; }
        buf[i] = mix_round(sample);
    }

    for (int s = 0; s < AUDIO_SRC_COUNT; s++)
        g_meter_src[s] = mix_meter(g_meter_src[s], peak[s], nsamp);
    g_meter_limit = (int)(limit_min * 100.0 + 0.5);
    if (clipped) g_meter_clipped += clipped;

    AudPcmHook *hook = aud_ptr_load(&g_pcm_hook_active);
    if (hook && hook->fn && !g_pcm_hook_busy) {
        g_pcm_hook_busy = 1;
        AUD_BARRIER();
        hook->fn(hook->user, buf, nsamp, mute, (float)gain);
        AUD_BARRIER();
        g_pcm_hook_busy = 0;
    }
}

static void audio_fill(int16_t *buf, unsigned nsamp)
{
    audio_fill_until(buf, nsamp, NULL);
}

/* Render interleaved stereo.  Balance only turns one side down, so centre
 * sends the mono mix to both sides unchanged and nothing can clip here.
 *
 * The parts of a large block are rendered at once but stand for the time since
 * the last one.  With `now` each part gets what the game did up to its place in
 * that time, so a short note is neither lost nor stretched to the whole block.
 * The last part takes everything, so nothing is ever left behind. */
static void audio_fill_stereo_at(int16_t *lr, unsigned frames, const unsigned *now)
{
    int16_t mono[AUDIO_NSAMP];
    while (frames) {
        unsigned n = frames < AUDIO_NSAMP ? frames : AUDIO_NSAMP;
        double peak[2] = { 0.0, 0.0 };
        unsigned until = now ? *now - (unsigned)((uint64_t)(frames - n) * 1000000u /
                                                 AUDIO_SR) : 0;
        audio_fill_until(mono, n, now && frames > n ? &until : NULL);
        int bal = g_mix_mono ? 0 : g_mix_balance;
        mix_ramp_to(&g_mix.left, bal > 0 ? (100 - bal) / 100.0 : 1.0, g_mix.fresh_out);
        mix_ramp_to(&g_mix.right, bal < 0 ? (100 + bal) / 100.0 : 1.0, g_mix.fresh_out);
        g_mix.fresh_out = 0;
        for (unsigned i = 0; i < n; i++) {
            lr[2 * i] = mix_round(mono[i] * mix_ramp_next(&g_mix.left));
            lr[2 * i + 1] = mix_round(mono[i] * mix_ramp_next(&g_mix.right));
            mix_peak(&peak[0], lr[2 * i]);
            mix_peak(&peak[1], lr[2 * i + 1]);
        }
        for (int c = 0; c < 2; c++)
            g_meter_out[c] = mix_meter(g_meter_out[c], peak[c], n);
        lr += 2 * n;
        frames -= n;
    }
}

static void audio_fill_stereo(int16_t *lr, unsigned frames)
{
    audio_fill_stereo_at(lr, frames, NULL);
}

void audio_get_meters(AudioMeters *out)
{
    for (int i = 0; i < AUDIO_SRC_COUNT; i++) out->source[i] = g_meter_src[i];
    out->left = g_meter_out[0];
    out->right = g_meter_out[1];
    out->limiter_percent = g_meter_limit;
    out->clipped = g_meter_clipped;
}

void audio_offline_render(int16_t *buf, unsigned nsamp)
{
    audio_fill(buf, nsamp);
}

void audio_offline_render_stereo(int16_t *lr, unsigned frames)
{
    audio_fill_stereo(lr, frames);
}

/* ---- output backends --------------------------------------------------- */

/* A backend opens a stream without playing it, so that a new device can be
 * tried while the old one still plays.  Exactly one thing may call
 * audio_fill_stereo() at a time: the running stream, or audio_output_service()
 * while there is none. */
#if defined(AUDIO_BACKEND_WINMM) || defined(AUDIO_BACKEND_SDL) || \
    defined(AUDIO_TEST_BACKEND)
#define AUDIO_HAS_OUTPUT
typedef struct BeStream BeStream;
/* By AudioLatency.  Buffers 0 = the driver decides. */
typedef struct { unsigned frames, buffers; } BeSize;
static const BeSize g_be_size[AUDIO_LATENCY_COUNT];
static unsigned be_ms(void);
/* As audio_output_devices(). */
static int  be_list(AudioDevice *out, int max);
/* id NULL = system default.  Returns 1 if open. */
static int  be_open(const char *id, const BeSize *size, BeStream *s);
static void be_discard(BeStream *s);        /* close one that never started */
/* be_open() for repeated attempts while nothing is open.  Must not hold up the
 * game: returns -1 if it goes on by itself.  Then use no other be_*() except
 * be_ms() until be_try_end() has returned 0 or 1; wait = at exit. */
static int  be_try(const char *id, const BeSize *size, BeStream *s);
static int  be_try_end(BeStream *s, int wait);
static int  be_can_list(void);              /* without starting a driver first */
static void be_start(const BeStream *s);
/* Close the running stream.  Returns 0 if its thread did not end in time; call
 * again later.  force closes it anyway, for exit. */
static int  be_stop(int force);
static int  be_lost(void);                  /* it cannot play any more */
#endif

#ifndef AUDIO_HAS_OUTPUT
static unsigned aud_now_us(void) { return 0; }
#endif

#if defined(AUDIO_TEST_BACKEND)
/* tools/audio_output_test.c defines the functions. */
#define BE_NAME "test"
struct BeStream { int device; };
#elif defined(AUDIO_BACKEND_WINMM)
#include <windows.h>
#include <mmsystem.h>

#define BE_NAME "winmm"
/* The game's sound is sampled once per buffer, so more latency means more
 * buffers, not larger ones: those would swallow short speaker notes. */
#define AUDIO_NBUF      16
static const BeSize g_be_size[AUDIO_LATENCY_COUNT] = {
    { 256, 4 }, { 512, 4 }, { 512, 8 }, { 512, AUDIO_NBUF },
};
#define AUDIO_FAILED_MAX 4      /* writes in a row: the device is gone */
/* mmddk.h is not in every SDK. */
#define WAVE_QUERY_ID      (0x0800 + 17)    /* DRV_QUERYFUNCTIONINSTANCEID */
#define WAVE_QUERY_ID_SIZE (0x0800 + 18)
#define AUDIO_STALL_MS  2000u     /* no progress for this long: the device is gone */
#define AUDIO_PASS_MS   100u      /* the most that one pass of the thread counts */

struct BeStream { HWAVEOUT wo; BeSize size; };

static HWAVEOUT g_wo;
static WAVEHDR g_wh[AUDIO_NBUF];
static int16_t g_abuf[AUDIO_NBUF][AUDIO_NSAMP * 2];
static int g_busy[AUDIO_NBUF];
static BeSize g_size;
static volatile int g_quit, g_lost;
static HANDLE g_thread;

static unsigned be_ms(void) { return (unsigned)GetTickCount(); }
static unsigned aud_now_us(void) { return 0; }

static DWORD WINAPI audio_thread(LPVOID unused)
{
    int failed = 0;
    unsigned last = be_ms(), idle = 0;
    (void)unused;
    while (!g_quit) {
        for (int i = 0; i < (int)g_size.buffers && !g_quit; i++) {
            if (g_busy[i] && !(g_wh[i].dwFlags & WHDR_DONE)) continue;
            if (g_busy[i]) {
                waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
                g_busy[i] = 0;
            }
            idle = 0;
            audio_fill_stereo(g_abuf[i], g_size.frames);
            memset(&g_wh[i], 0, sizeof g_wh[i]);
            g_wh[i].lpData = (LPSTR)g_abuf[i];
            g_wh[i].dwBufferLength = g_size.frames * 2u * (DWORD)sizeof(int16_t);
            if (waveOutPrepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                if (waveOutWrite(g_wo, &g_wh[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                    g_busy[i] = 1;
                    failed = 0;
                    continue;
                }
                waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
            }
            if (++failed >= AUDIO_FAILED_MAX) {
                g_lost = 1;
                return 0;
            }
        }
        /* What Windows does with the buffers of an unplugged device is not
         * documented, so taking none for this long also counts as lost.  The
         * clock goes on while the PC sleeps, and this thread does not: that
         * must not look like a device that stopped. */
        unsigned now = be_ms(), pass = now - last;
        last = now;
        idle += pass < AUDIO_PASS_MS ? pass : AUDIO_PASS_MS;
        if (idle > AUDIO_STALL_MS) {
            g_lost = 1;
            return 0;
        }
        Sleep(2);
    }
    return 0;
}

static int utf8_from_wide(const WCHAR *w, char *out, int cap)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL);
    if (n <= 0) out[0] = '\0';
    return n > 0;
}

static int wave_device(UINT i, AudioDevice *d)
{
    WAVEOUTCAPSW caps;
    WCHAR wid[200];
    char id[AUDIO_DEVICE_ID_MAX - AUDIO_DEVICE_NAME_MAX];
    ULONG size = 0;
    HWAVEOUT dev = (HWAVEOUT)(UINT_PTR)i;
    memset(d, 0, sizeof *d);
    memset(wid, 0, sizeof wid);
    if (waveOutGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR ||
        !utf8_from_wide(caps.szPname, d->name, sizeof d->name))
        return 0;
    if (waveOutMessage(dev, WAVE_QUERY_ID_SIZE, (DWORD_PTR)&size, 0) == MMSYSERR_NOERROR &&
        size && size <= sizeof wid - sizeof wid[0] &&
        waveOutMessage(dev, WAVE_QUERY_ID, (DWORD_PTR)wid, size) == MMSYSERR_NOERROR &&
        wid[0] == L'{' && utf8_from_wide(wid, id, sizeof id))
        snprintf(d->id, sizeof d->id, "%s %s", id, d->name);
    else
        snprintf(d->id, sizeof d->id, "%s", d->name);
    return 1;
}

static int be_list(AudioDevice *out, int max)
{
    int n = 0;
    UINT count = waveOutGetNumDevs();
    for (UINT i = 0; i < count && n < max; i++)
        if (wave_device(i, &out[n])) n++;
    return n;
}

static int be_open(const char *id, const BeSize *size, BeStream *s)
{
    UINT dev = WAVE_MAPPER;
    if (id) {
        /* Device numbers move when something is plugged in: look it up now. */
        UINT count = waveOutGetNumDevs(), i;
        AudioDevice d;
        for (i = 0; i < count; i++)
            if (wave_device(i, &d) && audio_output_find(&d, 1, id) == 0) break;
        if (i == count) return 0;
        dev = i;
    }
    WAVEFORMATEX wf;
    memset(&wf, 0, sizeof wf);
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = AUDIO_SR;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = (WORD)(wf.nChannels * wf.wBitsPerSample / 8);
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    s->size = *size;
    if (waveOutOpen(&s->wo, dev, &wf, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR)
        return 1;
    s->wo = NULL;
    trace_log("[AUDIO] waveOutOpen failed\n");
    return 0;
}

static void be_discard(BeStream *s)
{
    waveOutClose(s->wo);
}

static int be_try(const char *id, const BeSize *size, BeStream *s)
{
    return waveOutGetNumDevs() ? be_open(id, size, s) : 0;
}

static int be_try_end(BeStream *s, int wait) { (void)s; (void)wait; return 0; }
static int be_can_list(void) { return 1; }

static void be_start(const BeStream *s)
{
    g_wo = s->wo;
    g_size = s->size;
    g_quit = g_lost = 0;
    memset(g_wh, 0, sizeof g_wh);
    memset(g_busy, 0, sizeof g_busy);
    g_thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    if (!g_thread) g_lost = 1;
}

static int be_stop(int force)
{
    if (g_thread) {
        /* Only the first call waits. */
        DWORD wait = g_quit ? 0 : 1000;
        g_quit = 1;
        if (WaitForSingleObject(g_thread, wait) != WAIT_OBJECT_0 && !force)
            return 0;
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    if (g_wo) {
        waveOutReset(g_wo);
        for (int i = 0; i < AUDIO_NBUF; i++) {
            if (g_busy[i]) waveOutUnprepareHeader(g_wo, &g_wh[i], sizeof(WAVEHDR));
            g_busy[i] = 0;
        }
        waveOutClose(g_wo);
        g_wo = NULL;
    }
    return 1;
}

static int be_lost(void) { return g_lost; }

#elif defined(AUDIO_BACKEND_SDL)
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include "platform/sdl_video_start.h"

#define BE_NAME "sdl2"
/* Only the block can be chosen; the driver decides how many it queues. */
static const BeSize g_be_size[AUDIO_LATENCY_COUNT] = {
    { 256, 0 }, { 512, 0 }, { 1024, 0 }, { 2048, 0 },
};

struct BeStream { SDL_AudioDeviceID dev; };

static SDL_AudioDeviceID g_dev;
static int g_sdl_audio_on;          /* the subsystem is started */
static char g_sdl_audio_driver[32];

static unsigned be_ms(void) { return (unsigned)SDL_GetTicks(); }

static unsigned aud_now_us(void)
{
    static Uint64 hz;
    if (!hz) hz = SDL_GetPerformanceFrequency();
    Uint64 c = SDL_GetPerformanceCounter();
    return (unsigned)(c / hz * 1000000u + c % hz * 1000000u / hz);
}

static void SDLCALL audio_sdl_callback(void *userdata, Uint8 *stream, int len)
{
    (void)userdata;
    if (len <= 0) return;
    unsigned frames = (unsigned)len / (unsigned)(2 * sizeof(int16_t));
    unsigned now = aud_now_us();
    audio_fill_stereo_at((int16_t *)(void *)stream, frames, &now);
}

static int be_list(AudioDevice *out, int max)
{
    if (!g_sdl_audio_on) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return -1;
        g_sdl_audio_on = 1;
    }
    /* -1 if the driver only knows its default device. */
    int count = SDL_GetNumAudioDevices(0), n = 0;
    if (count < 0) return -1;
    for (int i = 0; i < count && n < max; i++) {
        const char *name = SDL_GetAudioDeviceName(i, 0);
        if (!name || !*name) continue;
        memset(&out[n], 0, sizeof out[n]);
        snprintf(out[n].name, sizeof out[n].name, "%s", name);
        snprintf(out[n].id, sizeof out[n].id, "%s", name);
        n++;
    }
    return n;
}

static int sdl_open(const char *id, const BeSize *size, BeStream *s)
{
    SDL_AudioSpec want, have;
    SDL_zero(want);
    SDL_zero(have);
    want.freq = AUDIO_SR;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = (Uint16)size->frames;
    want.callback = audio_sdl_callback;
    if (!g_sdl_audio_on && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return 0;
    g_sdl_audio_on = 1;
    s->dev = SDL_OpenAudioDevice(id, 0, &want, &have, 0);
    if (s->dev == 0) return 0;
    const char *drv = SDL_GetCurrentAudioDriver();
    snprintf(g_sdl_audio_driver, sizeof g_sdl_audio_driver, "%s",
             drv && *drv ? drv : "unknown");
    trace_log("[AUDIO] SDL audio opened driver=%s freq=%d channels=%u\n",
              g_sdl_audio_driver, have.freq, (unsigned)have.channels);
    return 1;
}

static int be_open(const char *id, const BeSize *size, BeStream *s)
{
    while (!sdl_open(id, size, s)) {
        if (id || g_dev) return 0;          /* the default may still work */
        if (g_sdl_audio_on) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_sdl_audio_on = 0;
        if (!sdl_drop_driver("SDL_AUDIODRIVER")) return 0;
    }
    return 1;
}

static void be_discard(BeStream *s)
{
    SDL_CloseAudioDevice(s->dev);
}

/* Starting a driver can mean waiting for a sound server, so a thread does it. */
static struct {
    SDL_Thread *thread;
    SDL_atomic_t done;
    char id[AUDIO_DEVICE_ID_MAX];
    int named, ok;
    BeSize size;
    BeStream stream;
} g_try;

static int SDLCALL try_thread(void *unused)
{
    (void)unused;
    if (!g_try.named && g_sdl_audio_on) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);      /* another driver may work now */
        g_sdl_audio_on = 0;
    }
    g_try.ok = sdl_open(g_try.named ? g_try.id : NULL, &g_try.size, &g_try.stream);
    SDL_AtomicSet(&g_try.done, 1);
    return 0;
}

static int be_try(const char *id, const BeSize *size, BeStream *s)
{
    g_try.named = id != NULL;
    snprintf(g_try.id, sizeof g_try.id, "%s", id ? id : "");
    g_try.size = *size;
    SDL_AtomicSet(&g_try.done, 0);
    g_try.thread = SDL_CreateThread(try_thread, "audio open", NULL);
    (void)s;
    return g_try.thread ? -1 : 0;
}

static int be_try_end(BeStream *s, int wait)
{
    for (int i = 0; wait && i < 100 && !SDL_AtomicGet(&g_try.done); i++) SDL_Delay(10);
    if (!SDL_AtomicGet(&g_try.done)) return -1;
    SDL_WaitThread(g_try.thread, NULL);
    *s = g_try.stream;
    return g_try.ok;
}

static int be_can_list(void) { return g_sdl_audio_on; }

static void be_start(const BeStream *s)
{
    g_dev = s->dev;
    SDL_PauseAudioDevice(g_dev, 0);
}

static int be_stop(int force)
{
    if (g_dev) {
        SDL_PauseAudioDevice(g_dev, 1);
        SDL_CloseAudioDevice(g_dev);        /* waits for the callback */
        g_dev = 0;
    }
    if (force && g_sdl_audio_on) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_sdl_audio_on = 0;
    }
    return 1;
}

/* SDL keeps calling back for a device that was unplugged. */
static int be_lost(void)
{
    return SDL_GetAudioDeviceStatus(g_dev) == SDL_AUDIO_STOPPED;
}
#endif

/* ---- choosing the output (audio_output.h) ------------------------------- */

#define OUT_CHECK_MS   500u     /* is the stream still alive? */
#define OUT_SCAN_MS    2000u    /* is the chosen device there?  Takes 1-2 ms */
/* After a device failed, wait 1 s and then twice as long each time: up to 10 s if
 * it does not open, up to 60 s if it opens and then fails, which costs a gap. */
#define OUT_RETRY_MS   1000u
#define OUT_OPEN_MAX   10000u
#define OUT_PLAY_MAX   60000u
#define OUT_STABLE_MS  5000u    /* playing this long, it counts as working */

/* The device of the running stream.  OTHER: chosen before the last change. */
enum { PLAY_OTHER = 0, PLAY_DEFAULT, PLAY_CHOSEN };

/* The unsigned times wrap around; only differences are used. */
static struct {
    char device[AUDIO_DEVICE_ID_MAX];       /* "" = system default */
    char found[AUDIO_DEVICE_ID_MAX];        /* its id in the last list */
    char play[AUDIO_DEVICE_ID_MAX];         /* id of the device that plays */
    int latency;
    int started;                /* audio_init() ran and may use a device */
    int playing;                /* PLAY_*; only while g_audio_ready */
    int stopping;               /* an old stream has not ended yet */
    int opening;                /* be_try() goes on: 1 = default, 2 = chosen */
    int redo;                   /* the settings changed meanwhile */
    int asked;                  /* the list was asked for meanwhile */
    int missing;                /* that the device is missing was reported */
    int size;                   /* latency of the running stream */
    unsigned opened, checked, scanned, pumped;
    struct { int wait; unsigned since, delay; } hold[2];    /* default, chosen */
    unsigned changes;
} g_out = { .latency = AUDIO_LATENCY_NORMAL };

static int out_find(const AudioDevice *list, int n, const char *text)
{
    size_t len = audio_output_id_len(text);
    for (int i = 0; i < n; i++) {
        const AudioDevice *d = &list[i];
        if (len ? audio_output_id_len(d->id) == len && !memcmp(d->id, text, len) :
                  !strcmp(d->name, text) || !strcmp(d->id, text))
            return i;
    }
    return -1;
}

#ifndef AUDIO_BACKEND_WINMM
/* Length of a name without the " (2)" that SDL adds to the second device of a
 * name.  It also does so when the same device is plugged in again. */
static size_t out_base_len(const char *name)
{
    size_t len = strlen(name), i = len;
    if (!i || name[--i] != ')') return len;
    size_t end = i;
    while (i && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
    if (i == end || i < 3 || name[i - 1] != '(' || name[i - 2] != ' ' ||
        name[i] == '0' || (end - i == 1 && name[i] == '1'))
        return len;
    return i - 2;
}
#endif

int audio_output_find(const AudioDevice *list, int n, const char *text)
{
    int found = out_find(list, n, text);
#ifndef AUDIO_BACKEND_WINMM
    if (found >= 0 || audio_output_id_len(text)) return found;
    size_t len = out_base_len(text);
    for (int i = 0; i < n; i++) {
        if (out_base_len(list[i].name) != len || memcmp(list[i].name, text, len))
            continue;
        if (found >= 0) return -1;      /* which of them is not known */
        found = i;
    }
#endif
    return found;
}

unsigned audio_output_changes(void) { return g_out.changes; }

#ifdef AUDIO_HAS_OUTPUT
static void out_hold(int chosen, unsigned max)
{
    unsigned delay = g_out.hold[chosen].delay * 2;
    g_out.hold[chosen].delay = !delay ? OUT_RETRY_MS : delay < max ? delay : max;
    g_out.hold[chosen].wait = 1;
    g_out.hold[chosen].since = be_ms();
}

static void out_unhold(int chosen)
{
    g_out.hold[chosen].wait = 0;
    g_out.hold[chosen].delay = 0;
}

static int out_adopt(BeStream s, int chosen);

static int out_open(int chosen)
{
    BeStream s;
    const char *id = chosen ? g_out.found : NULL;
    memset(&s, 0, sizeof s);
    if (!be_open(id, &g_be_size[g_out.latency], &s)) {
        out_hold(chosen, OUT_OPEN_MAX);
        return 0;
    }
    return out_adopt(s, chosen);
}

/* Play a new stream instead of the old one. */
static int out_adopt(BeStream s, int chosen)
{
    if (g_audio_ready) {
        g_audio_ready = 0;
        if (!be_stop(0)) {      /* two streams must never render together */
            g_out.stopping = 1;
            g_out.changes++;
            be_discard(&s);
            return 0;
        }
    }
    g_out.playing = chosen ? PLAY_CHOSEN : PLAY_DEFAULT;
    memcpy(g_out.play, g_out.found, sizeof g_out.play);
    g_out.size = g_out.latency;
    g_out.opened = be_ms();
    g_out.hold[chosen].wait = 0;
    g_out.changes++;
    g_audio_ready = 1;
    g_audio_backend_ok = 1;
    be_start(&s);
    return 1;
}

static int out_on_chosen(void)
{
    return g_audio_ready && g_out.playing == PLAY_CHOSEN;
}

/* Once more, after it failed or was lost. */
static void out_retry(int chosen)
{
    BeStream s;
    if (g_audio_ready || !g_out.hold[chosen].delay) {
        (void)out_open(chosen);
        return;
    }
    memset(&s, 0, sizeof s);
    int r = be_try(chosen ? g_out.found : NULL, &g_be_size[g_out.latency], &s);
    if (r < 0) g_out.opening = 1 + chosen;
    else if (r) (void)out_adopt(s, chosen);
    else out_hold(chosen, OUT_OPEN_MAX);
}

static void out_close(void)
{
    if (!g_audio_ready) return;
    g_audio_ready = 0;
    g_out.stopping = !be_stop(0);
    g_out.pumped = be_ms();
    g_out.scanned = g_out.pumped - OUT_SCAN_MS;     /* look at once */
    g_out.changes++;
}

/* As audio_output_devices(). */
static int out_list(AudioDevice *out, int max)
{
    int n = be_list(out, max);
    /* Equal names get a number.  The id is not changed. */
    for (int i = 1; i < n; i++) {
        int same = 1;
        for (int k = 0; k < i; k++) {
            size_t len = strlen(out[i].name);
            same += !strncmp(out[k].name, out[i].name, len) &&
                    (!out[k].name[len] || !strncmp(out[k].name + len, " (#", 3));
        }
        if (same > 1) {
            char tail[16];
            int t = snprintf(tail, sizeof tail, " (#%d)", same);
            size_t len = strlen(out[i].name);
            if (len + (size_t)t < sizeof out[i].name)
                memcpy(out[i].name + len, tail, (size_t)t + 1);
        }
    }
    return n;
}

/* 1 = the chosen device is there, 0 = not, -1 = the driver cannot tell.
 * *gone: the one that plays is not there. */
static int out_present(int *gone)
{
    static AudioDevice list[AUDIO_DEVICES_MAX];
    int n = out_list(list, AUDIO_DEVICES_MAX);
    g_out.scanned = be_ms();
    int i = n < 0 ? -1 : audio_output_find(list, n, g_out.device);
    *gone = n >= 0 && out_on_chosen() && out_find(list, n, g_out.play) < 0;
    memcpy(g_out.found, i < 0 ? g_out.device : list[i].id, sizeof g_out.found);
    return n < 0 ? -1 : i >= 0;
}

static int out_held(int chosen)
{
    if (g_out.hold[chosen].wait &&
        be_ms() - g_out.hold[chosen].since >= g_out.hold[chosen].delay)
        g_out.hold[chosen].wait = 0;
    return g_out.hold[chosen].wait;
}

static void out_report_missing(int present)
{
    if (g_out.missing) return;
    g_out.missing = 1;
    fprintf(stderr, "warning: sound device '%s' %s; %s\n",
            audio_output_text_name(g_out.device),
            present ? "cannot be used" : "not found",
            g_audio_ready ? "using the system default" : "playing without sound");
}

/* Open what is set now: the chosen device, else the default.  While something
 * plays it goes on until the new stream is ready. */
static void out_reopen(void)
{
    g_out.missing = 0;
    out_unhold(0);
    out_unhold(1);
    if (g_out.opening) g_out.redo = 1;
    if (g_out.opening || g_out.stopping) return;    /* the service continues */
    int gone, present = g_out.device[0] ? out_present(&gone) : 0;
    /* Some drivers play one stream at a time, so if opening the new one fails,
     * try again with the old one closed. */
    if (present && out_open(1)) return;
    if (present && g_audio_ready) {
        out_close();
        if (!g_out.stopping && out_open(1)) return;
    }
    if (!g_out.stopping &&
        !(g_audio_ready && g_out.playing == PLAY_DEFAULT &&
          g_out.size == g_out.latency) &&
        !out_open(0) && g_audio_ready) {
        out_close();
        if (!g_out.stopping) (void)out_open(0);
    }
    if (g_out.device[0] && !g_out.stopping) out_report_missing(present);
}

/* Render and drop what would have played, so that registers, envelopes and the
 * event ring stay current.  After a long pause it only catches up a little. */
static void out_pump(void)
{
    static int16_t drop[AUDIO_NSAMP * 2];
    unsigned now = be_ms(), ms = now - g_out.pumped;
    if (ms < 10) return;
    g_out.pumped = now;
    if (ms > 100) ms = 100;
    for (unsigned left = ms * AUDIO_SR / 1000u; left; ) {
        unsigned n = left < AUDIO_NSAMP ? left : AUDIO_NSAMP;
        audio_fill_stereo(drop, n);
        left -= n;
    }
}

void audio_output_service(void)
{
    if (!g_out.started) return;
    if (!g_audio_ready && !g_out.stopping) out_pump();
    unsigned now = be_ms();
    if (now - g_out.checked < OUT_CHECK_MS) return;
    if (g_out.opening) {
        BeStream s;
        int chosen = g_out.opening == 2, r = be_try_end(&s, 0);
        if (r < 0) return;
        g_out.opening = 0;
        if (g_out.asked) g_out.changes++;
        g_out.asked = 0;
        if (g_out.redo) {
            g_out.redo = 0;
            if (r) be_discard(&s);
            out_reopen();
        } else if (r) {
            (void)out_adopt(s, chosen);
        } else {
            out_hold(chosen, OUT_OPEN_MAX);
        }
    }
    g_out.checked = now;
    if (g_out.stopping) {
        if (!be_stop(0)) return;
        g_out.stopping = 0;
        g_out.pumped = now;
        g_out.scanned = now - OUT_SCAN_MS;
    }
    if (g_audio_ready && be_lost()) {
        int c = g_out.playing == PLAY_CHOSEN;
        trace_log("[AUDIO] output lost chosen=%d after %u ms\n", c, now - g_out.opened);
        /* One that fails right after it opened would do so again. */
        if (now - g_out.opened < OUT_STABLE_MS) out_hold(c, OUT_PLAY_MAX);
        else out_unhold(c);
        out_close();
        if (g_out.stopping) return;
    }
    if (g_audio_ready && now - g_out.opened >= OUT_STABLE_MS)
        out_unhold(g_out.playing == PLAY_CHOSEN);
    /* Only once it has worked for a while, so a device that keeps failing is
     * reported once. */
    if (g_out.missing && out_on_chosen() && now - g_out.opened >= OUT_STABLE_MS) {
        g_out.missing = 0;
        fprintf(stderr, "note: sound device '%s' is back\n",
                audio_output_text_name(g_out.device));
    }
    if (g_out.device[0] && be_can_list() && now - g_out.scanned >= OUT_SCAN_MS) {
        int gone, present = out_present(&gone);
        if (gone) {
            trace_log("[AUDIO] output unplugged\n");
            out_close();
            if (g_out.stopping) return;
        }
        if (!out_on_chosen() && present && !out_held(1)) {
            out_retry(1);
        }
        if (g_out.stopping || g_out.opening) return;
        if (!g_audio_ready && !out_held(0)) out_retry(0);
        if (!g_out.stopping && !g_out.opening && !out_on_chosen())
            out_report_missing(present);
    } else if (!g_audio_ready && !out_held(0)) {
        out_retry(0);
    }
}

int audio_output_devices(AudioDevice *out, int max)
{
    static AudioDevice last[AUDIO_DEVICES_MAX];
    static int last_n;
    if (!g_out.started) return -1;
    if (g_out.opening) {
        g_out.asked = 1;                    /* changes goes up when it is over */
        int n = last_n < max ? last_n : max;
        if (n > 0) memcpy(out, last, (size_t)n * sizeof *out);
        return n;
    }
    int n = out_list(out, max);
    last_n = n < AUDIO_DEVICES_MAX ? n : AUDIO_DEVICES_MAX;
    if (last_n > 0) memcpy(last, out, (size_t)last_n * sizeof *out);
    return n;
}

void audio_init(void)
{
    if (g_audio_ready) return;
    audio_offline_reset();
    audio_load_env();
    if (getenv("SIMEARTH_HEADLESS") && !getenv("SIMEARTH_AUDIO")) return;
    g_out.started = 1;
    g_out.pumped = g_out.checked = be_ms();
    out_reopen();
    if (!g_audio_ready) {
#ifdef AUDIO_BACKEND_SDL
        fprintf(stderr, "warning: playing without sound: %s\n", SDL_GetError());
#else
        trace_log("[AUDIO] no output device; running silently\n");
#endif
    }
}

void audio_shutdown(void)
{
    if (!g_out.started) return;
    g_out.started = 0;
    if (g_out.opening) {
        BeStream s;
        int r = be_try_end(&s, 1);
        if (r < 0) return;                  /* it hangs: leave it alone */
        if (r) be_discard(&s);
    }
    g_out.opening = g_out.redo = g_out.stopping = 0;
    g_audio_ready = 0;
    (void)be_stop(1);
}
#else
void audio_output_service(void) { }
int audio_output_devices(AudioDevice *out, int max)
{
    (void)out; (void)max;
    return -1;
}

void audio_init(void)
{
    audio_offline_reset();
    audio_load_env();
}
void audio_shutdown(void) { }
#endif

void audio_output_set_device(const char *text)
{
    char next[AUDIO_DEVICE_ID_MAX];
    if (!text || !strcmp(text, "default")) text = "";
    snprintf(next, sizeof next, "%s", text);
    if (!strcmp(next, g_out.device)) return;
    memcpy(g_out.device, next, sizeof next);
    if (g_out.playing == PLAY_CHOSEN) g_out.playing = PLAY_OTHER;
    g_out.changes++;
#ifdef AUDIO_HAS_OUTPUT
    if (g_out.started) out_reopen();
#endif
}

void audio_output_set_latency(int latency)
{
    latency = clamp_int(latency, 0, AUDIO_LATENCY_COUNT - 1);
    if (latency == g_out.latency) return;
    g_out.latency = latency;
#ifdef AUDIO_HAS_OUTPUT
    if (g_out.started) out_reopen();
#endif
}

void audio_output_status(AudioOutputStatus *out)
{
    memset(out, 0, sizeof *out);
    out->enabled = g_out.started;
    out->open = g_audio_ready;
    snprintf(out->backend, sizeof out->backend, "silent");
    int chosen = g_audio_ready && g_out.playing == PLAY_CHOSEN;
    out->fallback = g_out.device[0] && !chosen;
    if (!g_audio_ready) return;
#ifdef AUDIO_HAS_OUTPUT
#ifdef AUDIO_BACKEND_SDL
    snprintf(out->backend, sizeof out->backend, BE_NAME " (%s)", g_sdl_audio_driver);
#else
    snprintf(out->backend, sizeof out->backend, BE_NAME);
#endif
    out->rate = AUDIO_SR;
    out->frames = g_be_size[g_out.size].frames;
    out->buffers = g_be_size[g_out.size].buffers;
#endif
    if (chosen)
        snprintf(out->device, sizeof out->device, "%s",
                 audio_output_text_name(g_out.play));
}

void audio_report(void)
{
    if (!trace_enabled()) return;
    fprintf(stderr, "[AUDIO] backend=%s",
#if defined(AUDIO_BACKEND_WINMM)
            g_audio_backend_ok ? "winmm" : "silent"
#elif defined(AUDIO_BACKEND_SDL)
            g_audio_backend_ok ? "sdl2" : "silent"
#else
            "silent"
#endif
    );
#ifdef AUDIO_BACKEND_SDL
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
