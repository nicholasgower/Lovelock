/*
 * audio.c - PC-speaker, AdLib/OPL2, Covox/AY PSG and Tandy SN76489 synthesis.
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
 * Those ports feed a lightweight but real synthesis engine each:
 *   - OPL2: 9 two-operator FM channels with the standard operator/slot
 *     register map, 4 OPL2 waveforms, attack/decay/sustain/release envelopes,
 *     feedback and additive/FM connection.  The OPL2 timer/status registers
 *     keep the probe semantics required by the driver's detection routine.
 *   - AY-3-8910/8930: three square-wave tone channels, an LFSR noise source,
 *     the standard mixer register, and 5-bit AY8930 amplitudes (the Covox
 *     driver writes 0x1F and uses bit 5 as envelope enable).  A basic envelope
 *     generator is included for the extended amplitude bit.
 *   - SN76489: three 10-bit tone channels plus the noise channel, fed from the
 *     byte stream formed by port 0xC0/0xC1 writes (including both bytes of the
 *     driver's out 0xC0, ax).
 *
 * Port writes are queued in a small lock-free ring so the real-time audio
 * thread/offline test renderer applies register changes in order without
 * blocking the lifted guest.  Mixing is additive and clamped; each engine is
 * kept quiet enough that one active sound mode cannot clip.
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _MSC_VER
#include <intrin.h>
#define AUD_BARRIER() _ReadWriteBarrier()
#else
#define AUD_BARRIER() __asm__ __volatile__("" ::: "memory")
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

/* Covox Sound Master (AY-3-8910/8930 PSG) at 0x220/0x240/0x280/0x2C0.  The
 * driver probes bases in that order and checks that the data port reads back
 * the selected register; keep a 16-byte register file per candidate base. */
static const uint16_t g_covox_bases[4] = { 0x220, 0x240, 0x280, 0x2C0 };
static uint8_t g_covox_addr[4];
static uint8_t g_covox_regs[4][16];
static volatile int g_covox_active = -1;
static unsigned long g_covox_writes, g_covox_reads;

/* Tandy SN76489 write port.  The driver uses both out 0xC0,al and 16-bit
 * out 0xC0,ax (which the runtime splits into port 0xC0 = AL then 0xC1 = AH);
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
#define AUDIO_PI        3.14159265358979323846

static double g_phase;
static void audio_fill(int16_t *buf, unsigned nsamp);

static int g_tables_ready;
static double g_sin_tab[1024];
static double g_op_tl_gain[64];
static double g_op_sl_gain[16];
static double g_op_attack[16];
static double g_op_decay[16];
static double g_ay_gain[32];
static double g_tandy_gain[16];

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
    double tl_step = 0.9172759353897796;   /* 10^(-0.75/20) */
    g_op_tl_gain[0] = 1.0;
    for (int i = 1; i < 64; i++) g_op_tl_gain[i] = g_op_tl_gain[i - 1] * tl_step;
    double sl_step = 0.7079457843841379;   /* 10^(-3/20) */
    g_op_sl_gain[0] = 1.0;
    for (int i = 1; i < 16; i++) g_op_sl_gain[i] = g_op_sl_gain[i - 1] * sl_step;
    for (int r = 0; r < 16; r++) {
        double pow2 = 1.0;
        for (int k = 0; k < r; k++) pow2 *= 2.0;
        if (r == 0) g_op_attack[r] = 0.0;
        else if (r == 15) g_op_attack[r] = 1.0;
        else g_op_attack[r] = pow2 / (0.00005 * 32768.0 * (double)AUDIO_SR);
        if (r == 0) g_op_decay[r] = 0.0;
        else g_op_decay[r] = pow2 / (0.00008 * 32768.0 * (double)AUDIO_SR);
    }
    double ay_step = 0.8413951416453492;   /* 10^(-1.5/20) */
    g_ay_gain[0] = 0.0;
    g_ay_gain[31] = 1.0;
    for (int i = 30; i >= 1; i--) g_ay_gain[i] = g_ay_gain[i + 1] * ay_step;
    double tandy_step = 0.7943282347242815; /* 10^(-2/20) */
    g_tandy_gain[0] = 1.0;
    for (int i = 1; i < 15; i++) g_tandy_gain[i] = g_tandy_gain[i - 1] * tandy_step;
    g_tandy_gain[15] = 0.0;
    g_tables_ready = 1;
}

/* ---- OPL2 (AdLib / Sound Blaster) FM engine --------------------------- */

#define OPL_CHANNELS 9
#define OPL_AMP_DEFAULT 2600.0

/* Operator slot register offsets for the two operators of each channel. */
static const uint8_t g_opl_slot[OPL_CHANNELS][2] = {
    { 0x00, 0x03 }, { 0x01, 0x04 }, { 0x02, 0x05 },
    { 0x08, 0x0B }, { 0x09, 0x0C }, { 0x0A, 0x0D },
    { 0x10, 0x13 }, { 0x11, 0x14 }, { 0x12, 0x15 },
};

enum { OPL_OFF = 0, OPL_ATTACK = 1, OPL_DECAY = 2, OPL_SUSTAIN = 3, OPL_RELEASE = 4 };

typedef struct {
    double phase;       /* cycles, 0..1 */
    double env;         /* linear amplitude, 0..1 */
    int stage;
} OplOp;

typedef struct {
    OplOp op[2];
    double prev_mod1, prev_mod2;
} OplChan;

static uint8_t g_opl_synth_regs[256];
static OplChan g_opl_ch[OPL_CHANNELS];

static void opl_key_on(int ch)
{
    OplChan *c = &g_opl_ch[ch];
    for (int o = 0; o < 2; o++) {
        c->op[o].phase = 0.0;
        c->op[o].env = 0.0;
        c->op[o].stage = OPL_ATTACK;
    }
    c->prev_mod1 = 0.0;
    c->prev_mod2 = 0.0;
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

/* Returns the operator output (already scaled by envelope and total level) and
 * advances its phase/envelope by one output sample. */
static double opl_op_step(int ch, int opi, double phase_mod)
{
    OplOp *o = &g_opl_ch[ch].op[opi];
    if (o->stage == OPL_OFF) return 0.0;
    int slot = g_opl_slot[ch][opi];

    uint8_t a = g_opl_synth_regs[0x60 + slot];
    uint8_t d = g_opl_synth_regs[0x80 + slot];
    int ar = (a >> 4) & 0x0F;
    int dr = a & 0x0F;
    int sl = (d >> 4) & 0x0F;
    int rr = d & 0x0F;

    switch (o->stage) {
        case OPL_ATTACK:
            if (ar == 15) {
                o->env = 1.0;
                o->stage = OPL_DECAY;
            } else if (ar != 0) {
                o->env += g_op_attack[ar];
                if (o->env >= 1.0) {
                    o->env = 1.0;
                    o->stage = OPL_DECAY;
                }
            }
            break;
        case OPL_DECAY:
            if (dr == 0) {
                o->stage = OPL_SUSTAIN;
            } else {
                double target = g_op_sl_gain[sl];
                o->env -= g_op_decay[dr];
                if (o->env <= target) {
                    o->env = target;
                    o->stage = OPL_SUSTAIN;
                }
            }
            break;
        case OPL_SUSTAIN:
            break;
        case OPL_RELEASE:
            if (rr == 0) break;             /* hold indefinitely */
            o->env -= g_op_decay[rr];
            if (o->env <= 0.0) {
                o->env = 0.0;
                o->stage = OPL_OFF;
                return 0.0;
            }
            break;
        default:
            return 0.0;
    }

    uint8_t mreg = g_opl_synth_regs[0x20 + slot];
    int mult = mreg & 0x0F;
    double multf = mult ? (double)mult : 0.5;
    uint8_t fnum_lo = g_opl_synth_regs[0xA0 + ch];
    uint8_t b = g_opl_synth_regs[0xB0 + ch];
    int fnum = (int)fnum_lo | ((int)(b & 0x03) << 8);
    int block = (b >> 2) & 0x07;
    double step = (double)fnum * (double)(1 << block) * 49716.0 * multf /
                  (1048576.0 * (double)AUDIO_SR);
    double ph = o->phase + phase_mod;
    o->phase += step;
    if (o->phase >= 1.0) o->phase -= (double)(long long)o->phase;
    else if (o->phase < 0.0) o->phase += 1.0;
    ph -= (double)(long long)ph;
    if (ph < 0.0) ph += 1.0;

    int idx = ((int)(ph * 1024.0)) & 1023;
    double s = g_sin_tab[idx];
    int wave = g_opl_synth_regs[0xE0 + slot] & 0x03;
    if (!(g_opl_synth_regs[0x01] & 0x20)) wave = 0;  /* WSE off: wave 0 only */
    switch (wave) {
        case 1: s = (s > 0.0) ? s : 0.0; break;      /* half sine */
        case 2: s = (s < 0.0) ? -s : s; break;       /* abs sine */
        case 3: s = (ph < 0.25 || (ph >= 0.5 && ph < 0.75)) ? s : 0.0; break;
        default: break;
    }
    int tl = g_opl_synth_regs[0x40 + slot] & 0x3F;
    return s * o->env * g_op_tl_gain[tl];
}

static double opl_next_sample(void)
{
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

/* ---- AY-3-8910 / AY8930 (Covox Sound Master) PSG engine --------------- */

#define AY_CLOCK 1789772.5
#define AY_AMP_DEFAULT 2500.0

typedef struct {
    uint8_t reg[16];
    double tone_phase[3];
    uint32_t noise_lfsr;
    double noise_phase;
    double env_phase;
    int env_step;
} AyChip;

static AyChip g_ay[4];

static void ay_apply_reg(int idx, uint8_t reg, uint8_t val)
{
    reg &= 0x0F;
    g_ay[idx].reg[reg] = val;
    if (reg == 0x0D) {
        g_ay[idx].env_phase = 0.0;
        g_ay[idx].env_step = 0;
    }
}

/* Simplified AY envelope level (0..31) for the amplitude bit-5 enable path;
 * SimEarth keeps bit 5 clear and uses the 5-bit fixed volume instead. */
static double ay_envelope_level(AyChip *c)
{
    unsigned period = (unsigned)c->reg[11] | ((unsigned)c->reg[12] << 8);
    if (period == 0) period = 1;
    double step = (AY_CLOCK / (256.0 * 16.0 * (double)period)) / (double)AUDIO_SR;
    c->env_phase += step;
    if (c->env_phase >= 1.0) {
        c->env_phase -= (double)(long long)c->env_phase;
        c->env_step = (c->env_step + 1) & 15;
    }
    int shape = c->reg[13] & 0x0F;
    int pos = c->env_step;
    int level;
    if (shape & 0x08) {                 /* triangle families */
        level = (pos < 8) ? pos * 2 : (15 - pos) * 2;
    } else if (shape & 0x04) {          /* attack families */
        level = (pos < 8) ? pos * 2 : 30;
    } else {                            /* decay families */
        level = (pos < 8) ? (15 - pos) * 2 : 0;
    }
    if ((shape & 0x01) && (pos >= 8)) level = 0;
    if (level < 0) level = 0;
    if (level > 30) level = 30;
    return (double)level;
}

static double ay_next_sample(void)
{
    int active = g_covox_active;
    if (active < 0 || active >= 4) return 0.0;
    AyChip *c = &g_ay[active];
    uint8_t mixer = c->reg[7];
    int env_enabled = (c->reg[8] & 0x20) || (c->reg[9] & 0x20) || (c->reg[10] & 0x20);
    int env_level = env_enabled ? (int)ay_envelope_level(c) : 31;

    unsigned noise_period = c->reg[6] & 0x1F;
    if (noise_period == 0) noise_period = 1;
    double noise_step = (AY_CLOCK / (16.0 * (double)noise_period)) / (double)AUDIO_SR;
    c->noise_phase += noise_step;
    while (c->noise_phase >= 1.0) {
        c->noise_phase -= 1.0;
        uint32_t lfsr = c->noise_lfsr;
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 3)) & 1u;
        lfsr = (lfsr >> 1) | (bit << 16);
        if (lfsr == 0) lfsr = 1;
        c->noise_lfsr = lfsr;
    }
    double noise = (c->noise_lfsr & 1u) ? 1.0 : -1.0;

    double sum = 0.0;
    for (int ch = 0; ch < 3; ch++) {
        int amp = (int)(c->reg[8 + ch] & 0x1F);
        if (c->reg[8 + ch] & 0x20) amp = env_level;
        double gain = g_ay_gain[amp & 31];
        if (gain <= 0.0) continue;
        int tone_dis = (mixer >> ch) & 1;
        int noise_dis = (mixer >> (ch + 3)) & 1;
        if (tone_dis && noise_dis) continue;
        unsigned period = (unsigned)c->reg[2 * ch] |
                          (((unsigned)c->reg[2 * ch + 1] & 0x0F) << 8);
        if (period == 0) period = 1;
        double freq = AY_CLOCK / (16.0 * (double)period);
        double tone = 0.0;
        if (!tone_dis) {
            c->tone_phase[ch] += freq / (double)AUDIO_SR;
            if (c->tone_phase[ch] >= 1.0)
                c->tone_phase[ch] -= (double)(long long)c->tone_phase[ch];
            if (freq <= 20000.0)
                tone = (c->tone_phase[ch] < 0.5) ? 1.0 : -1.0;
        }
        if (!tone_dis && !noise_dis) sum += (tone + noise) * 0.5 * gain;
        else if (!tone_dis) sum += tone * gain;
        else sum += noise * gain;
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
    int periodic_bit;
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

static double tandy_next_sample(void)
{
    static const unsigned noise_div[4] = { 16, 32, 64, 128 };
    double sum = 0.0;
    for (int ch = 0; ch < 3; ch++) {
        unsigned v = g_tandy.vol[ch];
        if (v >= 15) continue;
        unsigned p = g_tandy.period[ch] & 0x3FFu;
        if (p == 0) p = 1024;
        double freq = TANDY_CLOCK / (32.0 * (double)p);
        if (freq > 20000.0) continue;       /* ultrasonic (driver's off value) */
        g_tandy.phase[ch] += freq / (double)AUDIO_SR;
        if (g_tandy.phase[ch] >= 1.0)
            g_tandy.phase[ch] -= (double)(long long)g_tandy.phase[ch];
        double sq = (g_tandy.phase[ch] < 0.5) ? 1.0 : -1.0;
        sum += sq * g_tandy_gain[v];
    }
    if (g_tandy.vol[3] < 15) {
        unsigned ctrl = g_tandy.noise_ctrl & 0x07;
        double shift_rate = (TANDY_CLOCK / 16.0) / (double)noise_div[ctrl & 3];
        g_tandy.noise_phase += shift_rate / (double)AUDIO_SR;
        while (g_tandy.noise_phase >= 1.0) {
            g_tandy.noise_phase -= 1.0;
            if (ctrl & 0x04) {              /* white noise: 15-bit LFSR */
                uint32_t lfsr = g_tandy.lfsr;
                uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 1)) & 1u;
                lfsr = (lfsr >> 1) | (bit << 14);
                if (lfsr == 0) lfsr = 1;
                g_tandy.lfsr = lfsr;
            } else {
                g_tandy.periodic_bit ^= 1;
            }
        }
        int bit = (ctrl & 0x04) ? (int)(g_tandy.lfsr & 1u) : g_tandy.periodic_bit;
        double n = bit ? 1.0 : -1.0;
        sum += n * g_tandy_gain[g_tandy.vol[3]] * 0.7;
    }
    return sum * TANDY_AMP_DEFAULT;
}

/* ---- event drain / state reset ---------------------------------------- */

static void audio_drain_events(void)
{
    unsigned t = g_ev_tail;
    while (t != g_ev_head) {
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
    memset(g_opl_regs, 0, sizeof g_opl_regs);
    g_opl_writes = g_opl_reads = 0;
    memset(g_opl_synth_regs, 0, sizeof g_opl_synth_regs);
    memset(g_opl_ch, 0, sizeof g_opl_ch);
    memset(g_covox_addr, 0, sizeof g_covox_addr);
    memset(g_covox_regs, 0, sizeof g_covox_regs);
    g_covox_active = -1;
    g_covox_writes = g_covox_reads = 0;
    g_tandy_last = 0;
    g_tandy_writes = 0;
    memset(&g_tandy, 0, sizeof g_tandy);
    for (int i = 0; i < 4; i++) g_tandy.vol[i] = 15;
    g_tandy.lfsr = 1;
    for (int i = 0; i < 4; i++) {
        memset(&g_ay[i], 0, sizeof g_ay[i]);
        g_ay[i].noise_lfsr = 1;
    }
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

int audio_sound_port_in8(uint16_t port, uint8_t *val)
{
    if (port == 0x388) {
        g_opl_reads++;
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
            *val = g_covox_regs[idx][g_covox_addr[idx] & 0x0F];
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
            if (val & 0x80) g_opl_status = 0;        /* IRQ reset */
            if (val & 0x01) g_opl_status |= 0xC0;    /* timer 1 expired */
            if (val & 0x02) g_opl_status |= 0xA0;    /* timer 2 expired */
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
            uint8_t reg = g_covox_addr[idx] & 0x0F;
            g_covox_regs[idx][reg] = val;
            audio_ev_push((uint8_t)(AUD_EV_AY0 + idx), reg, val);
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
    if (freq > 16000u) freq = 16000u;
    g_speaker_on = on ? 1 : 0;
    g_speaker_freq = freq;
}

static void audio_fill(int16_t *buf, unsigned nsamp)
{
    audio_drain_events();
    int on = g_speaker_on;
    unsigned freq = g_speaker_freq;
    double step = (double)freq / (double)AUDIO_SR;
    int mute = g_master_mute;
    double gain = (double)g_master_gain;
    int scale = !mute && gain != 1.0;
    for (unsigned i = 0; i < nsamp; i++) {
        double sample = 0.0;
        if (on) {
            sample = (g_phase < 0.5) ? AUDIO_AMPLITUDE : -AUDIO_AMPLITUDE;
            g_phase += step;
            if (g_phase >= 1.0) g_phase -= 1.0;
        } else {
            g_phase = 0.0;
        }
        sample += opl_next_sample();
        sample += ay_next_sample();
        sample += tandy_next_sample();
        if (mute) sample = 0.0;
        else if (scale) sample *= gain;
        if (sample > 32767.0) sample = 32767.0;
        else if (sample < -32768.0) sample = -32768.0;
        buf[i] = (int16_t)(sample >= 0.0 ? sample + 0.5 : sample - 0.5);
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
