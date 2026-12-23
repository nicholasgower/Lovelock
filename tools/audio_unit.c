/*
 * audio_unit.c - deterministic offline synthesis checks for src/recomp/audio.c.
 *
 * Compiled by tools/audio_test.py with AUDIO_OFFLINE_TEST so no OS audio
 * backend is needed.  Feeds register/port traffic (matching the lifted drivers'
 * observed patterns) into audio_sound_port_out8()/audio_set_speaker(), renders
 * sample buffers with audio_offline_render(), checks non-silence / pitch /
 * mute / key-off / determinism / mode distinctness, and optionally writes WAV
 * files for inspection.
 */
#include "runtime16.h"
#include "audio_mixer.h"
#include "pit_timer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Minimal runtime trace stubs so audio.c links without the full runtime. */
int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

#define SR 44100u
#define MAX_FRAMES (SR * 2u)

static int16_t g_buf[MAX_FRAMES];
static int16_t g_base[MAX_FRAMES];
static int g_checks, g_failures;

static double sqrt_approx(double x);

typedef struct {
    double peak, rms, mean, pos_frac;
    int zc;
    unsigned long long hash;
} Feat;

static double unit_sin(double x)
{
    const double pi = 3.14159265358979323846;
    long long k = (long long)(x / (2.0 * pi));
    x -= (double)k * 2.0 * pi;
    double x2 = x * x;
    return x * (1.0 + x2 * (-1.0 / 6.0 + x2 * (1.0 / 120.0 + x2 *
           (-1.0 / 5040.0 + x2 * (1.0 / 362880.0 + x2 *
           (-1.0 / 39916800.0))))));
}

static double unit_cos(double x)
{
    return unit_sin(x + 3.14159265358979323846 / 2.0);
}

/* Single-bin DFT magnitude estimate (coherent sampling; no window needed for
 * the whole-cycle test tones). */
static double dft_mag(const int16_t *buf, unsigned n, double freq)
{
    const double twopi = 2.0 * 3.14159265358979323846;
    double re = 0.0, im = 0.0;
    for (unsigned i = 0; i < n; i++) {
        double ph = twopi * freq * (double)i / (double)SR;
        double v = (double)buf[i];
        re += v * unit_cos(ph);
        im += v * unit_sin(ph);
    }
    double scale = n ? 2.0 / (double)n : 0.0;
    return sqrt_approx(re * re + im * im) * scale;
}

static Feat analyze(const int16_t *buf, unsigned n)
{
    Feat f;
    memset(&f, 0, sizeof f);
    unsigned long long h = 1469598103934665603ULL;
    double sum = 0.0, sq = 0.0;
    int prev = 0, have_prev = 0;
    int pos = 0, neg = 0;
    for (unsigned i = 0; i < n; i++) {
        double v = (double)buf[i];
        double av = v < 0 ? -v : v;
        if (av > f.peak) f.peak = av;
        sum += v;
        sq += v * v;
        int s = (buf[i] > 0) - (buf[i] < 0);
        if (s > 0) pos++;
        else if (s < 0) neg++;
        if (have_prev && s != 0 && prev != 0 && s != prev) f.zc++;
        if (s != 0) { prev = s; have_prev = 1; }
        h ^= (unsigned char)((uint16_t)buf[i] & 0xFF);
        h *= 1099511628211ULL;
        h ^= (unsigned char)(((uint16_t)buf[i] >> 8) & 0xFF);
        h *= 1099511628211ULL;
    }
    f.mean = n ? sum / (double)n : 0.0;
    f.rms = n ? sqrt_approx(sq / (double)n) : 0.0;
    f.pos_frac = (pos + neg) ? (double)pos / (double)(pos + neg) : 0.0;
    f.hash = h;
    return f;
}

/* sqrt without <math.h> (avoids linking libm in the offline harness). */
static double sqrt_approx(double x)
{
    if (x <= 0.0) return 0.0;
    double g = x > 1.0 ? x : 1.0;
    for (int i = 0; i < 40; i++) g = 0.5 * (g + x / g);
    return g;
}

static void check(int ok, const char *name, const char *detail)
{
    g_checks++;
    if (ok) {
        printf("PASS %s\n", name);
    } else {
        g_failures++;
        printf("FAIL %s%s%s\n", name, detail && *detail ? ": " : "", detail ? detail : "");
    }
}

static void write_wav(const char *dir, const char *name, const int16_t *buf, unsigned n)
{
    if (!dir || !*dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t data = n * 2u;
    uint32_t riff = 36u + data;
    uint32_t fmt = 16u, sr = SR, brate = SR * 2u, one = 1u;
    uint16_t pcm = 1u, ch = 1u, bits = 16u, align = 2u;
    const char *riff_tag = "RIFF", *wave_tag = "WAVE", *fmt_tag = "fmt ", *data_tag = "data";
    fwrite(riff_tag, 1, 4, f); fwrite(&riff, 4, 1, f);
    fwrite(wave_tag, 1, 4, f); fwrite(fmt_tag, 1, 4, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&brate, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite(data_tag, 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(buf, 1, data, f);
    fclose(f);
}

static void port_out(uint16_t p, uint8_t v)
{
    audio_sound_port_out8(p, v);
}

#ifdef _MSC_VER
static void set_env(const char *name, const char *value)
{
    _putenv_s(name, value ? value : "");
}
#else
static void set_env(const char *name, const char *value)
{
    if (value) setenv(name, value, 1);
    else unsetenv(name);
}
#endif

static double abs_approx(double x)
{
    return x < 0.0 ? -x : x;
}

/* Relative comparison without <math.h>. */
static int near_ratio(double got, double base, double want)
{
    if (base <= 0.0) return 0;
    double r = got / base;
    return abs_approx(r - want) < 0.02;
}

/* ---- audio.pcm hook probe helpers -------------------------------------- */
typedef struct {
    int calls;
    unsigned last_samples;
    int last_muted;
    float last_gain;
    int mode;          /* 0 observe, 1 zero, 2 negate, 3 reentrant */
    int reentrant;
    int set_ret;
    int saw_nonzero;
} PcmProbe;

static void pcm_probe_cb(void *user, int16_t *pcm, unsigned samples,
                         int muted, float gain)
{
    PcmProbe *p = (PcmProbe *)user;
    p->calls++;
    p->last_samples = samples;
    p->last_muted = muted;
    p->last_gain = gain;
    if (p->mode == 1) {
        for (unsigned i = 0; i < samples; i++) pcm[i] = 0;
    } else if (p->mode == 2) {
        for (unsigned i = 0; i < samples; i++) pcm[i] = (int16_t)(-pcm[i]);
    } else if (p->mode == 3) {
        int16_t tmp[64];
        p->set_ret = audio_set_pcm_hook(NULL, NULL);
        audio_offline_render(tmp, 64);
        p->reentrant++;
    } else {
        for (unsigned i = 0; i < samples; i++)
            if (pcm[i] != 0) { p->saw_nonzero = 1; break; }
    }
}



/* ---- OPL2 helpers ------------------------------------------------------ */
static void opl_wr(uint8_t reg, uint8_t val)
{
    port_out(0x388, reg);
    port_out(0x389, val);
}

static void opl_setup_ch0(uint8_t mod_tl, uint8_t car_tl, uint8_t fb_con)
{
    opl_wr(0x20, 0x01);        /* op0 mult 1 */
    opl_wr(0x23, 0x01);        /* op1 (carrier) mult 1 */
    opl_wr(0x40, mod_tl);
    opl_wr(0x43, car_tl);
    opl_wr(0x60, 0xF0);        /* mod AR 15 DR 0 */
    opl_wr(0x63, 0xF0);        /* car AR 15 DR 0 */
    opl_wr(0x80, 0x37);        /* SL 3 RR 7 */
    opl_wr(0x83, 0x37);
    opl_wr(0xC0, fb_con);
    opl_wr(0xE0, 0x00);
    opl_wr(0xE3, 0x00);
    opl_wr(0x01, 0x20);        /* waveform select enable (as SimEarth does) */
}

static void opl_note(uint16_t fnum, int block, int on)
{
    opl_wr(0xA0, (uint8_t)(fnum & 0xFF));
    opl_wr(0xB0, (uint8_t)((on ? 0x20 : 0) | ((block & 7) << 2) | ((fnum >> 8) & 3)));
}

static uint8_t opl_status_read(void)
{
    uint8_t v = 0;
    audio_sound_port_in8(0x388, &v);
    return v;
}

/* ---- AY helpers -------------------------------------------------------- */
static void ay_wr_base(uint16_t base, uint8_t reg, uint8_t val)
{
    port_out(base, reg);
    port_out((uint16_t)(base + 1), val);
}

/* Read one AY register through the guest-visible index/data readback path. */
static uint8_t ay_read_reg(uint16_t base, uint8_t reg)
{
    uint8_t v = 0;
    port_out(base, reg);
    audio_sound_port_in8((uint16_t)(base + 1), &v);
    return v;
}

static void ay_enter_expanded(uint16_t base, uint8_t mode)
{
    ay_wr_base(base, 0x0D, mode);
}

/* Program AY8930 Bank B register (duty/noise mask/ext shape) while preserving
 * expanded Bank A mode afterwards. */
static void ay_wr_bank_b(uint16_t base, uint8_t reg, uint8_t val)
{
    ay_wr_base(base, 0x0D, 0xB0);
    ay_wr_base(base, reg, val);
    ay_wr_base(base, 0x0D, 0xA0);
}

/* ---- Tandy helpers ----------------------------------------------------- */
static void tandy_tone(int ch, unsigned period, unsigned vol)
{
    uint8_t vol_latch = (uint8_t)(0x90 | ((ch & 3) << 5) | (vol & 0x0F));
    port_out(0xC0, vol_latch);
    uint8_t lo = (uint8_t)(0x80 | ((ch & 3) << 5) | (period & 0x0F));
    uint8_t hi = (uint8_t)((period >> 4) & 0x3F);
    port_out(0xC0, lo);
    port_out(0xC1, hi);
}

/* ---- PIT channel 0 scheduler helpers ----------------------------------- */
static unsigned long pit_run_ticks(unsigned divisor, unsigned time_scale,
                                   unsigned seconds)
{
    PitTimer t;
    pit_timer_reset(&t, divisor);
    unsigned long total = 0;
    const unsigned long step_us = 10000UL;
    unsigned long long end = (unsigned long long)seconds * 1000000ULL;
    total += pit_timer_take(&t, 0, time_scale, 1000000UL);
    for (unsigned long long now = step_us; now <= end; now += step_us)
        total += pit_timer_take(&t, now, time_scale, 1000000UL);
    return total;
}

int main(int argc, char **argv)
{
    const char *wavdir = argc > 1 ? argv[1] : NULL;

    /* 1. Speaker mode I: square wave, then off -> silence. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat spk = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_speaker_i.wav", g_buf, SR / 2);
    double spk_hz = spk.zc / 2.0 / 0.5;
    check(spk.rms > 2000.0 && spk.peak > 4000.0,
          "speaker I produces non-silent tone", "expected RMS > 2000");
    check(spk_hz > 400.0 && spk_hz < 480.0,
          "speaker I tone frequency ~440 Hz", "zero-crossing estimate out of range");
    audio_set_speaker(0, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_off = analyze(g_buf, SR / 4);
    check(spk_off.peak == 0.0, "speaker I off is silent", "buffer not all zero");

    /* 2. Silent mode N equivalent: no ports and speaker off -> silence. */
    audio_offline_reset();
    audio_offline_render(g_buf, SR / 4);
    Feat sil = analyze(g_buf, SR / 4);
    check(sil.peak == 0.0 && sil.rms == 0.0, "silent mode N renders all zeros", "buffer not silent");

    /* 3. OPL2 mode A/B: game-like instrument, 440 Hz note on/off. */
    audio_offline_reset();
    opl_setup_ch0(0x4F, 0x00, 0x06);
    opl_note(0x241, 4, 1);             /* 577 block 4 ~ 440 Hz */
    audio_offline_render(g_buf, SR / 2);
    Feat opl_play = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_opl2_ab.wav", g_buf, SR / 2);
    check(opl_play.rms > 200.0 && opl_play.peak > 500.0,
          "OPL2 A/B produces non-silent FM tone", "expected RMS > 200");
    check(opl_play.peak < 32767.0, "OPL2 A/B does not clip", "peak reached int16 limit");
    /* Release path: clear key-on with a fast release rate and render a tail. */
    opl_wr(0x83, 0x3F);                /* carrier RR 15 */
    opl_wr(0x80, 0x3F);
    opl_note(0x241, 4, 0);
    audio_offline_render(g_buf, SR / 10);
    Feat opl_tail = analyze(g_buf, SR / 10);
    audio_offline_render(g_buf, SR / 10);
    Feat opl_after = analyze(g_buf, SR / 10);
    check(opl_after.peak == 0.0 && opl_tail.rms < opl_play.rms,
          "OPL2 key-off releases to silence", "sustain did not decay after key-off");

    /* 4. OPL2 deterministic + pitch sanity with a pure-carrier patch. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);   /* very low modulator level */
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 2);
    Feat opl_pure1 = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_opl2_pure.wav", g_buf, SR / 2);
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 2);
    Feat opl_pure2 = analyze(g_buf, SR / 2);
    check(opl_pure1.hash == opl_pure2.hash && opl_pure1.rms > 200.0,
          "OPL2 render is deterministic", "repeated run hash mismatch");
    double opl_hz = opl_pure1.zc / 2.0 / 0.5;
    check(opl_hz > 400.0 && opl_hz < 480.0,
          "OPL2 carrier frequency ~440 Hz", "zero-crossing estimate out of range");
    check(opl_pure1.hash != opl_play.hash,
          "OPL2 FM patch differs from pure carrier", "unexpected identical buffers");

    /* 5. AY Covox mode C: tone, register readback, noise, and mute. */
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x38);     /* all three tones enabled, noise off */
    ay_wr_base(0x220, 0x00, 0xFE);     /* period 0x0FE = 254 -> ~440 Hz */
    ay_wr_base(0x220, 0x01, 0x00);
    ay_wr_base(0x220, 0x08, 0x1F);     /* AY8930 5-bit max volume */
    uint8_t rd = 0;
    port_out(0x220, 0x00);
    audio_sound_port_in8(0x221, &rd);
    check(rd == 0xFE, "AY register readback matches written value", "readback mismatch");
    audio_offline_render(g_buf, SR / 2);
    Feat ay_tone = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_ay_covox.wav", g_buf, SR / 2);
    check(ay_tone.rms > 500.0 && ay_tone.peak > 1000.0,
          "AY Covox C produces non-silent tone", "expected RMS > 500");
    double ay_hz = ay_tone.zc / 2.0 / 0.5;
    check(ay_hz > 420.0 && ay_hz < 460.0,
          "AY Covox C tone frequency ~440 Hz", "zero-crossing estimate out of range");
    /* Noise-only channel A. */
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x37);     /* tones off, noise A enabled */
    ay_wr_base(0x220, 0x06, 0x0C);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 2);
    Feat ay_noise = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_ay_noise.wav", g_buf, SR / 2);
    check(ay_noise.rms > 200.0 && ay_noise.hash != ay_tone.hash,
          "AY Covox C noise channel produces distinct non-silent output",
          "noise silent or identical to tone");
    /* Mute channel A via amplitude 0. */
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFE);
    ay_wr_base(0x220, 0x08, 0x00);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_mute = analyze(g_buf, SR / 4);
    check(ay_mute.peak == 0.0, "AY Covox C amplitude 0 is silent", "buffer not silent");

    /* 6. Tandy mode T: 3-channel tone, noise, and mute. */
    audio_offline_reset();
    tandy_tone(0, 254, 0);             /* 0x0FE -> ~440 Hz, full volume */
    audio_offline_render(g_buf, SR / 2);
    Feat tandy_tone_f = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_tandy_t.wav", g_buf, SR / 2);
    check(tandy_tone_f.rms > 500.0 && tandy_tone_f.peak > 1000.0,
          "Tandy T produces non-silent tone", "expected RMS > 500");
    double tandy_hz = tandy_tone_f.zc / 2.0 / 0.5;
    check(tandy_hz > 420.0 && tandy_hz < 460.0,
          "Tandy T tone frequency ~440 Hz", "zero-crossing estimate out of range");
    /* Noise channel: latch 0xE4 (white noise, fastest rate), volume 0. */
    audio_offline_reset();
    port_out(0xC0, 0xF0);              /* noise volume 0 (full) */
    port_out(0xC0, 0xE4);              /* noise control white/rate 0 */
    audio_offline_render(g_buf, SR / 2);
    Feat tandy_noise = analyze(g_buf, SR / 2);
    write_wav(wavdir, "synth_tandy_noise.wav", g_buf, SR / 2);
    check(tandy_noise.rms > 200.0 && tandy_noise.hash != tandy_tone_f.hash,
          "Tandy T noise produces distinct non-silent output",
          "noise silent or identical to tone");
    /* Mute tone channel 0 (volume nibble 15). */
    audio_offline_reset();
    port_out(0xC0, 0x90);
    port_out(0xC0, 0x80);
    port_out(0xC1, 0x00);
    port_out(0xC0, 0x9F);
    audio_offline_render(g_buf, SR / 4);
    Feat tandy_mute = analyze(g_buf, SR / 4);
    check(tandy_mute.peak == 0.0, "Tandy T volume 15 is silent", "buffer not silent");

    /* 7. All synthesized modes are distinct from each other. */
    check(opl_play.hash != ay_tone.hash &&
          opl_play.hash != tandy_tone_f.hash &&
          ay_tone.hash != tandy_tone_f.hash &&
          spk.hash != opl_play.hash,
          "speaker/OPL2/AY/Tandy buffers are mode-distinct",
          "two modes produced identical sample buffers");

    /* 7b. Host master volume/mute at the final mixed PCM boundary. */
    /* Default (gain 1.0, unmuted) is byte-identical for every engine. */
    audio_offline_reset();
    audio_set_master_volume(1.0f);
    audio_set_master_mute(0);
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat spk_def = analyze(g_buf, SR / 2);
    check(spk_def.hash == spk.hash,
          "master default gain 1.0 keeps speaker output byte-identical",
          "default config changed baseline samples");
    audio_offline_reset();
    audio_set_master_volume(0.5f);
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat spk_half = analyze(g_buf, SR / 2);
    check(near_ratio(spk_half.peak, spk.peak, 0.5) &&
          near_ratio(spk_half.rms, spk.rms, 0.5) &&
          spk_half.hash != spk.hash,
          "master 50% halves speaker peak/RMS",
          "peak/RMS not ~0.5 of baseline");
    check(spk_half.peak > 2000.0 && spk_half.peak < 2500.0,
          "master 50% speaker peak is ~2250", "peak outside 2000..2500");
    audio_offline_reset();
    audio_set_master_volume(0.0f);
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_vol0 = analyze(g_buf, SR / 4);
    check(spk_vol0.peak == 0.0, "master volume 0 is silent", "buffer not silent");
    audio_offline_reset();
    audio_set_master_volume(1.0f);
    audio_set_master_mute(1);
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_muted = analyze(g_buf, SR / 4);
    check(spk_muted.peak == 0.0, "master mute is silent", "buffer not silent");
    audio_offline_reset();
    audio_set_master_volume(0.5f);
    audio_set_master_mute(1);
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_mute_over = analyze(g_buf, SR / 4);
    check(spk_mute_over.peak == 0.0,
          "master mute overrides non-zero volume", "buffer not silent");

    /* 50% scaling and mute across OPL2, AY and Tandy engines. */
    audio_offline_reset();
    opl_setup_ch0(0x4F, 0x00, 0x06);
    opl_note(0x241, 4, 1);
    audio_set_master_volume(0.5f);
    audio_offline_render(g_buf, SR / 2);
    Feat opl_half = analyze(g_buf, SR / 2);
    check(near_ratio(opl_half.peak, opl_play.peak, 0.5) &&
          near_ratio(opl_half.rms, opl_play.rms, 0.5),
          "master 50% halves OPL2 A/B peak/RMS",
          "peak/RMS not ~0.5 of baseline");
    audio_offline_reset();
    opl_setup_ch0(0x4F, 0x00, 0x06);
    opl_note(0x241, 4, 1);
    audio_set_master_mute(1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_muted = analyze(g_buf, SR / 4);
    check(opl_muted.peak == 0.0, "master mute silences OPL2 A/B",
          "buffer not silent");

    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFE);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_set_master_volume(0.5f);
    audio_offline_render(g_buf, SR / 2);
    Feat ay_half = analyze(g_buf, SR / 2);
    check(near_ratio(ay_half.peak, ay_tone.peak, 0.5) &&
          near_ratio(ay_half.rms, ay_tone.rms, 0.5),
          "master 50% halves AY Covox C peak/RMS",
          "peak/RMS not ~0.5 of baseline");
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0x0FE);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_set_master_volume(1.0f);
    audio_set_master_mute(1);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_muted = analyze(g_buf, SR / 4);
    check(ay_muted.peak == 0.0, "master mute silences AY Covox C",
          "buffer not silent");

    audio_offline_reset();
    tandy_tone(0, 254, 0);
    audio_set_master_volume(0.5f);
    audio_offline_render(g_buf, SR / 2);
    Feat tandy_half = analyze(g_buf, SR / 2);
    check(near_ratio(tandy_half.peak, tandy_tone_f.peak, 0.5) &&
          near_ratio(tandy_half.rms, tandy_tone_f.rms, 0.5),
          "master 50% halves Tandy T peak/RMS",
          "peak/RMS not ~0.5 of baseline");
    audio_offline_reset();
    tandy_tone(0, 254, 0);
    audio_set_master_mute(1);
    audio_offline_render(g_buf, SR / 4);
    Feat tandy_muted = analyze(g_buf, SR / 4);
    check(tandy_muted.peak == 0.0, "master mute silences Tandy T",
          "buffer not silent");

    /* 7c. Env parsing (SIMEARTH_VOLUME / SIMEARTH_MUTE) via audio_init():
     * defaults, 50%, clamping of out-of-range values, invalid text fallback,
     * volume 0, mute, and mute overriding volume. */
    set_env("SIMEARTH_VOLUME", NULL);
    set_env("SIMEARTH_MUTE", NULL);
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat env_default = analyze(g_buf, SR / 2);
    check(env_default.hash == spk.hash,
          "env: unset SIMEARTH_VOLUME/MUTE defaults to 100%/unmuted",
          "default env did not match baseline");

    set_env("SIMEARTH_VOLUME", "50");
    set_env("SIMEARTH_MUTE", "0");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat env_50 = analyze(g_buf, SR / 2);
    check(env_50.hash == spk_half.hash,
          "env: SIMEARTH_VOLUME=50 matches 50% API render",
          "env 50% output mismatch");

    set_env("SIMEARTH_VOLUME", "250");
    set_env("SIMEARTH_MUTE", "0");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat env_hi = analyze(g_buf, SR / 2);
    check(env_hi.hash == spk.hash,
          "env: SIMEARTH_VOLUME=250 clamps to 100%",
          "out-of-range high volume was not clamped");

    set_env("SIMEARTH_VOLUME", "-10");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat env_lo = analyze(g_buf, SR / 4);
    check(env_lo.peak == 0.0,
          "env: SIMEARTH_VOLUME=-10 clamps to 0% silent",
          "out-of-range low volume not clamped to silence");

    set_env("SIMEARTH_VOLUME", "abc");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat env_bad = analyze(g_buf, SR / 2);
    check(env_bad.hash == spk.hash,
          "env: invalid SIMEARTH_VOLUME falls back to 100%",
          "invalid volume text changed default output");

    set_env("SIMEARTH_VOLUME", "50");
    set_env("SIMEARTH_MUTE", "1");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 4);
    Feat env_mute = analyze(g_buf, SR / 4);
    check(env_mute.peak == 0.0,
          "env: SIMEARTH_MUTE=1 overrides SIMEARTH_VOLUME=50",
          "mute env not silent");

    set_env("SIMEARTH_VOLUME", "100");
    set_env("SIMEARTH_MUTE", "0");
    audio_init();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat env_100 = analyze(g_buf, SR / 2);
    check(env_100.hash == spk.hash,
          "env: volume=100 mute=0 matches baseline",
          "explicit default env changed output");

    set_env("SIMEARTH_VOLUME", NULL);
    set_env("SIMEARTH_MUTE", NULL);
    audio_offline_reset();

    /* 7c2. Mute sources (#69): all orders of six on/off events, repeats
     * included, checked against three independent flags. */
    {
        static const unsigned srcs[] = { AUDIO_MUTE_USER, AUDIO_MUTE_FOCUS,
                                         AUDIO_MUTE_MINIMIZED };
        int bad = 0, silent_bad = 0;
        for (int seq = 0; seq < 6 * 6 * 6 * 6 * 6 * 6; seq++) {
            int on[3] = { 0, 0, 0 };
            for (int k = 0; k < 3; k++) audio_set_mute_source(srcs[k], 0);
            for (int k = 0, s = seq; k < 6; k++, s /= 6) {
                int which = s % 6 / 2;
                on[which] = s % 2;
                if (which) audio_set_mute_source(srcs[which], on[which]);
                else audio_set_master_mute(on[which]);
                unsigned want = (on[0] ? AUDIO_MUTE_USER : 0) |
                                (on[1] ? AUDIO_MUTE_FOCUS : 0) |
                                (on[2] ? AUDIO_MUTE_MINIMIZED : 0);
                if (audio_mute_sources() != want ||
                    audio_get_master_mute() != on[0]) bad++;
            }
        }
        check(bad == 0, "mute sources end right in any order", "wrong mute state");
        for (unsigned m = 0; m < 8; m++) {
            audio_offline_reset();
            for (int k = 0; k < 3; k++)
                audio_set_mute_source(srcs[k], (m & srcs[k]) != 0);
            audio_set_speaker(1, 440);
            audio_offline_render(g_buf, SR / 2);
            Feat f = analyze(g_buf, SR / 2);
            if (m ? f.peak != 0.0 : f.hash != spk.hash) silent_bad++;
        }
        check(silent_bad == 0, "any mute source silences the output, none keeps it",
              "output does not match the mute sources");
        /* The window can be minimized before the audio starts. */
        audio_set_master_mute(1);
        audio_init();
        check(audio_mute_sources() == (AUDIO_MUTE_FOCUS | AUDIO_MUTE_MINIMIZED),
              "audio init resets only the user's mute", "window sources lost");
        for (int k = 0; k < 3; k++) audio_set_mute_source(srcs[k], 0);
        audio_offline_reset();
    }

    /* 7d. Fidelity: waveform shapes, envelopes, filters, timers, PSG chips. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, SR / 2);
    Feat spk_shape = analyze(g_buf, SR / 2);
    double spk_h1 = dft_mag(g_buf, SR / 2, 440.0);
    double spk_h3 = dft_mag(g_buf, SR / 2, 1320.0);
    check(abs_approx(spk_shape.rms / spk_shape.peak - 1.0) < 0.06 &&
          spk_shape.pos_frac > 0.45 && spk_shape.pos_frac < 0.55,
          "speaker I waveform is a 50% duty square",
          "RMS/peak or positive duty not square-like");
    check(spk_h1 > 4000.0 && spk_h3 / spk_h1 > 0.25 &&
          spk_h3 / spk_h1 < 0.42,
          "speaker square spectrum has 3rd harmonic ~1/3 fundamental",
          "square harmonic ratio not ~0.333");
    audio_offline_reset();
    audio_set_speaker(1, 1000);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_1k = analyze(g_buf, SR / 4);
    double spk_1k_hz = spk_1k.zc / 2.0 / 0.25;
    check(spk_1k_hz > 985.0 && spk_1k_hz < 1015.0,
          "speaker I frequency scaling ~1000 Hz",
          "zero-crossing estimate out of range");
    /* PIT rest/percussion divisor 4 is ~298 kHz: ultrasonic, so it must be
     * silent rather than clamped into an audible 16 kHz whine. */
    audio_offline_reset();
    audio_set_speaker(1, 1193182u / 4u);
    audio_offline_render(g_buf, SR / 4);
    Feat spk_rest = analyze(g_buf, SR / 4);
    check(spk_rest.peak == 0.0,
          "speaker I ultrasonic divisor-4 rest is silent",
          "ultrasonic PIT divisor produced audible output");

    /* OPL2: pure-carrier sine shape, waveform select, TL, multiplier, FM/AM. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);  /* SL0 RR0 hold */
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 2);
    Feat opl_sine = analyze(g_buf, SR / 2);
    double opl_f0 = 577.0 * 16.0 * 49716.0 / 1048576.0;
    double opl_h1 = dft_mag(g_buf, SR / 2, opl_f0);
    double opl_h3 = dft_mag(g_buf, SR / 2, opl_f0 * 3.0);
    check(opl_sine.rms / opl_sine.peak > 0.64 &&
          opl_sine.rms / opl_sine.peak < 0.76,
          "OPL2 pure carrier has sine waveform shape",
          "RMS/peak not near 0.707");
    check(opl_h1 > 1500.0 && opl_h3 < opl_h1 * 0.10,
          "OPL2 pure carrier spectrum is low-harmonic sine",
          "3rd harmonic too large relative to fundamental");
    check(spk_shape.rms / spk_shape.peak > 0.94,
          "speaker square is distinct from OPL2 sine shape",
          "square RMS/peak not near 1.0");

    /* Waveform select 0..3 under WSE (reg 0x01 bit 5). */
    unsigned long long oplot_wave_hash[4];
    double oplot_wave_mean[4];
    double oplot_wave_rms[4];
    for (int w = 0; w < 4; w++) {
        audio_offline_reset();
        opl_setup_ch0(0x3F, 0x00, 0x00);
        opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
        opl_wr(0xE0, (uint8_t)w); opl_wr(0xE3, (uint8_t)w);
        opl_note(0x241, 4, 1);
        audio_offline_render(g_buf, SR / 2);
        Feat fw = analyze(g_buf, SR / 2);
        oplot_wave_hash[w] = fw.hash;
        oplot_wave_mean[w] = fw.mean / (fw.peak > 1.0 ? fw.peak : 1.0);
        oplot_wave_rms[w] = fw.rms;
    }
    check(oplot_wave_rms[0] > 100.0 && oplot_wave_rms[1] > 100.0 &&
          oplot_wave_rms[2] > 100.0 && oplot_wave_rms[3] > 100.0 &&
          oplot_wave_hash[0] != oplot_wave_hash[1] &&
          oplot_wave_hash[0] != oplot_wave_hash[2] &&
          oplot_wave_hash[0] != oplot_wave_hash[3] &&
          oplot_wave_hash[1] != oplot_wave_hash[2] &&
          oplot_wave_hash[2] != oplot_wave_hash[3],
          "OPL2 waveform select 0..3 produce distinct non-silent buffers",
          "duplicate or silent waveform output");
    check(abs_approx(oplot_wave_mean[0]) < 0.05 &&
          oplot_wave_mean[2] > 0.35,
          "OPL2 abs-sine waveform has positive DC-like mean",
          "wave2 mean not positive or wave0 not centered");

    /* Total level 0 vs 24 (18 dB) -> ~0.1259 linear amplitude. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_tl0 = analyze(g_buf, SR / 4);
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x18, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_tl24 = analyze(g_buf, SR / 4);
    check(near_ratio(opl_tl24.rms, opl_tl0.rms, 0.12589),
          "OPL2 24-step total level attenuates ~18 dB",
          "RMS ratio not ~0.1259");

    /* Multiple 0 = 0.5x frequency (~220 Hz). */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x20, 0x00); opl_wr(0x23, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 2);
    Feat opl_half_freq = analyze(g_buf, SR / 2);
    double opl_half_hz = opl_half_freq.zc / 2.0 / 0.5;
    check(opl_half_hz > 210.0 && opl_half_hz < 230.0,
          "OPL2 multiple 0 halves carrier frequency",
          "zero-crossing estimate not ~220 Hz");

    /* FM connection vs additive connection and feedback difference. */
    audio_offline_reset();
    opl_setup_ch0(0x10, 0x00, 0x0E);   /* fb=7, con=0 (FM) */
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_fm = analyze(g_buf, SR / 4);
    audio_offline_reset();
    opl_setup_ch0(0x10, 0x00, 0x0F);   /* fb=7, con=1 (additive) */
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_add = analyze(g_buf, SR / 4);
    check(opl_fm.rms > 100.0 && opl_add.rms > 100.0 &&
          opl_fm.hash != opl_add.hash,
          "OPL2 FM and additive connection differ",
          "connection mode produced same/silent buffer");
    audio_offline_reset();
    opl_setup_ch0(0x10, 0x00, 0x00);   /* fb=0, con=0 */
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_fb0 = analyze(g_buf, SR / 4);
    check(opl_fb0.hash != opl_fm.hash && opl_fb0.rms > 100.0,
          "OPL2 feedback level changes FM tone",
          "feedback 0 vs 7 identical");

    /* OPL2 KSL: KSL=1 (3 dB/oct in hardware, bit6) attenuates high notes. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x43, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x3FF, 5, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_ksl0 = analyze(g_buf, SR / 4);
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x43, 0x40);                /* KSL=1 (3 dB/oct) TL0 */
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x00);
    opl_note(0x3FF, 5, 1);
    audio_offline_render(g_buf, SR / 4);
    Feat opl_ksl1 = analyze(g_buf, SR / 4);
    check(opl_ksl1.rms > 20.0 && opl_ksl1.rms < opl_ksl0.rms * 0.35,
          "OPL2 KSL attenuates high-frequency carrier",
          "KSL carrier RMS not reduced as expected");

    /* OPL2 envelope: EGT=1 sustain hold vs EGT=0 percussive auto-release. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x23, 0x21);                /* carrier mult1 + EGT=1 sustain */
    opl_wr(0x63, 0xFA);                /* AR15 DR10 */
    opl_wr(0x83, 0x4F);                /* SL4 RR15 */
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 20);
    audio_offline_render(g_buf, SR / 20);
    Feat opl_env_hold1 = analyze(g_buf, SR / 20);
    audio_offline_render(g_buf, SR / 20);
    Feat opl_env_hold2 = analyze(g_buf, SR / 20);
    check(opl_env_hold1.rms > 200.0 &&
          near_ratio(opl_env_hold2.rms, opl_env_hold1.rms, 1.0),
          "OPL2 EGT=1 holds sustain level while key stayed on",
          "sustain RMS changed or too quiet");
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x23, 0x01);                /* EGT=0 percussive */
    opl_wr(0x63, 0xFA);
    opl_wr(0x83, 0x4F);
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 20);
    audio_offline_render(g_buf, SR / 10);
    Feat opl_env_perc_tail = analyze(g_buf, SR / 10);
    check(opl_env_perc_tail.peak == 0.0,
          "OPL2 EGT=0 decay auto-releases to silence (percussive)",
          "percussive envelope did not reach silence");

    /* OPL2 key-off release: RR3 slow tail vs RR15 fast silence. */
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x23, 0x21);                /* EGT=1 hold */
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x03);  /* SL0 RR3 */
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 50);
    opl_note(0x241, 4, 0);
    audio_offline_render(g_buf, SR / 25);
    Feat opl_rel_slow = analyze(g_buf, SR / 25);
    audio_offline_reset();
    opl_setup_ch0(0x3F, 0x00, 0x00);
    opl_wr(0x23, 0x21);
    opl_wr(0x80, 0x00); opl_wr(0x83, 0x0F);  /* SL0 RR15 */
    opl_note(0x241, 4, 1);
    audio_offline_render(g_buf, SR / 50);
    opl_note(0x241, 4, 0);
    audio_offline_render(g_buf, SR / 100);
    audio_offline_render(g_buf, SR / 50);
    Feat opl_rel_fast = analyze(g_buf, SR / 50);
    check(opl_rel_slow.rms > 300.0 && opl_rel_fast.peak == 0.0,
          "OPL2 release rate RR3 slow vs RR15 fast",
          "RR3 not slow or RR15 not silent");

    /* OPL2 timer probe: status is initially clear, timer A expires after
     * poll reads and sets 0xC0, reset clears. */
    audio_offline_reset();
    opl_wr(0x04, 0x60);
    uint8_t st0 = opl_status_read();
    opl_wr(0x02, 0xFF);
    opl_wr(0x04, 0x21);                /* load timer A, mask B */
    uint8_t st1 = opl_status_read();
    uint8_t st_exp = st1;
    for (int i = 0; i < 6 && (st_exp & 0xE0) != 0xC0; i++)
        st_exp = opl_status_read();
    opl_wr(0x04, 0x80);
    uint8_t st_clr = opl_status_read();
    check((st0 & 0xE0) == 0 && (st1 & 0xE0) == 0 &&
          (st_exp & 0xE0) == 0xC0 && (st_clr & 0xE0) == 0,
          "OPL2 timer A status probe defers expiry then clears",
          "status bits did not follow expected probe sequence");
    audio_offline_reset();
    opl_wr(0x03, 0xFF);                /* timer B count -> 16 ticks */
    opl_wr(0x04, 0x42);                /* mask/reset A, load B unmasked */
    uint8_t stb0 = opl_status_read();
    uint8_t stb = stb0;
    for (int i = 0; i < 20 && (stb & 0xE0) != 0xA0; i++)
        stb = opl_status_read();
    check((stb0 & 0xE0) == 0 && (stb & 0xE0) == 0xA0,
          "OPL2 timer B expires after 16 poll ticks with IRQ bit",
          "timer B status bits not 0 -> 0xA0");

    /* AY8930 banking/mode switch clears registers except mode/shape. */
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x08, 0x1F);
    ay_wr_base(0x220, 0x00, 0xFE);
    ay_enter_expanded(0x220, 0xA0);
    check(ay_read_reg(0x220, 0x07) == 0x00 &&
          ay_read_reg(0x220, 0x08) == 0x00,
          "AY8930 entering expanded mode clears registers",
          "compat registers survived mode switch");
    ay_wr_base(0x220, 0x08, 0x1F);
    ay_wr_bank_b(0x220, 0x06, 0x02);
    uint8_t bankb_duty = ay_read_reg(0x220, 0x06);
    ay_enter_expanded(0x220, 0xB0);
    bankb_duty = ay_read_reg(0x220, 0x06);
    ay_enter_expanded(0x220, 0xA0);
    uint8_t banka_vol = ay_read_reg(0x220, 0x08);
    check(bankb_duty == 0x02 && banka_vol == 0x1F,
          "AY8930 Bank A/B registers are independently addressable",
          "banked readback mismatch");

    /* AY8930 expanded-mode frequency: same numeric period is one octave
     * above compat, 2*period matches compat pitch. */
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);   /* duty A = 50% */
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);     /* period 508 = 2*254 */
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 2);
    Feat ay_exp440 = analyze(g_buf, SR / 2);
    double ay_exp440_hz = ay_exp440.zc / 2.0 / 0.5;
    check(ay_exp440_hz > 420.0 && ay_exp440_hz < 460.0 &&
          ay_exp440.rms > 500.0,
          "AY8930 expanded 16-bit period 508 -> ~440 Hz",
          "expanded frequency formula or output wrong");
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFE);     /* same numeric 254 -> 880 Hz */
    ay_wr_base(0x220, 0x01, 0x00);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 2);
    Feat ay_exp880 = analyze(g_buf, SR / 2);
    double ay_exp880_hz = ay_exp880.zc / 2.0 / 0.5;
    check(ay_exp880_hz > 840.0 && ay_exp880_hz < 920.0,
          "AY8930 expanded same period is one octave above compat",
          "expanded 254 not ~880 Hz");

    /* AY8930 9 duty cycles: 3.125% vs 50% square. */
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x00);   /* 3.125% duty */
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_duty_short = analyze(g_buf, SR / 4);
    check(ay_duty_short.mean < -0.5 * ay_duty_short.peak &&
          ay_duty_short.pos_frac < 0.15,
          "AY8930 duty 0 produces 3.125% pulse",
          "pulse duty/mean not narrow-low");
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);   /* 50% duty */
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_duty_half = analyze(g_buf, SR / 4);
    check(abs_approx(ay_duty_half.mean) < 0.05 * ay_duty_half.peak &&
          ay_duty_half.pos_frac > 0.45 && ay_duty_half.pos_frac < 0.55,
          "AY8930 duty 4 produces 50% square",
          "50% duty mean/positive fraction off");

    /* AY8930 5-bit volume: 0x1F vs 0x0F -> 24 dB attenuation (~0.0631). */
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_vol31 = analyze(g_buf, SR / 4);
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x0F);
    audio_offline_render(g_buf, SR / 4);
    Feat ay_vol15 = analyze(g_buf, SR / 4);
    check(near_ratio(ay_vol15.rms, ay_vol31.rms, 0.063096),
          "AY8930 5-bit volume 0x0F is 24 dB below 0x1F",
          "volume ratio not ~0.0631");

    /* AY8930 envelope shape 9 (decay-hold) and period scaling. */
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x20);     /* channel A envelope mode */
    ay_wr_base(0x220, 0x0B, 0x00);
    ay_wr_base(0x220, 0x0C, 0x01);     /* EP=256 -> ~36.6 ms full decay */
    ay_wr_base(0x220, 0x0D, 0xA9);     /* mode A + shape 9 decay-hold */
    audio_offline_render(g_buf, SR / 50);   /* 20 ms: audible decay */
    Feat ay_env_early = analyze(g_buf, SR / 50);
    audio_offline_render(g_buf, SR / 20);   /* finish decay */
    audio_offline_render(g_buf, SR / 20);   /* next 50 ms: silent hold */
    Feat ay_env_late = analyze(g_buf, SR / 20);
    check(ay_env_early.rms > 150.0 && ay_env_late.peak == 0.0,
          "AY8930 envelope shape 9 decays and holds at silence",
          "envelope early/late levels wrong");
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFC);
    ay_wr_base(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x08, 0x20);
    ay_wr_base(0x220, 0x0B, 0x00);
    ay_wr_base(0x220, 0x0C, 0x02);     /* EP=512 -> ~73.3 ms decay */
    ay_wr_base(0x220, 0x0D, 0xA9);
    audio_offline_render(g_buf, SR / 25);   /* 40 ms: still decaying */
    Feat ay_env_slow = analyze(g_buf, SR / 25);
    check(ay_env_slow.peak > 50.0,
          "AY8930 envelope period 512 still audible at 40 ms",
          "long envelope decayed too early");

    /* AY8930 per-channel envelope using Bank B shape/period for channel B. */
    audio_offline_reset();
    ay_enter_expanded(0x220, 0xA0);
    ay_wr_bank_b(0x220, 0x07, 0x04);   /* duty B = 50% */
    ay_wr_bank_b(0x220, 0x04, 0x09);   /* channel B shape 9 */
    ay_wr_bank_b(0x220, 0x00, 0x00);   /* channel B envelope period 256 */
    ay_wr_bank_b(0x220, 0x01, 0x01);
    ay_wr_base(0x220, 0x07, 0x39);     /* tone A off, tone B/C on, noise off */
    ay_wr_base(0x220, 0x02, 0xFC);     /* channel B tone 508 */
    ay_wr_base(0x220, 0x03, 0x01);
    ay_wr_base(0x220, 0x09, 0x20);     /* channel B envelope mode */
    ay_wr_base(0x220, 0x08, 0x00);
    ay_wr_base(0x220, 0x0A, 0x00);
    audio_offline_render(g_buf, SR / 50);
    Feat ay_b_env_early = analyze(g_buf, SR / 50);
    audio_offline_render(g_buf, SR / 20);
    audio_offline_render(g_buf, SR / 20);
    Feat ay_b_env_late = analyze(g_buf, SR / 20);
    check(ay_b_env_early.rms > 100.0 && ay_b_env_late.peak == 0.0,
          "AY8930 channel B uses Bank B envelope shape/period",
          "per-channel envelope did not decay to hold");

    /* AY8930 noise LFSR: rate scales with noise period, balanced output. */
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x37);
    ay_wr_base(0x220, 0x06, 0x04);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 5);   /* 0.2 s */
    Feat ay_noise_fast = analyze(g_buf, SR / 5);
    audio_offline_reset();
    ay_wr_base(0x220, 0x07, 0x37);
    ay_wr_base(0x220, 0x06, 0x10);
    ay_wr_base(0x220, 0x08, 0x1F);
    audio_offline_render(g_buf, SR / 5);
    Feat ay_noise_slow = analyze(g_buf, SR / 5);
    check(ay_noise_fast.rms > 500.0 && ay_noise_slow.rms > 500.0 &&
          ay_noise_fast.pos_frac > 0.3 && ay_noise_fast.pos_frac < 0.7 &&
          ay_noise_fast.zc > (int)(ay_noise_slow.zc * 2.5) &&
          ay_noise_fast.zc < (int)(ay_noise_slow.zc * 5.5) &&
          ay_noise_fast.hash != ay_noise_slow.hash,
          "AY8930 LFSR noise period changes rate ~4x (4 vs 16)",
          "noise rate/balance mismatch");

    /* Tandy volume curve 2 dB/step and period 0 = 1024. */
    audio_offline_reset();
    tandy_tone(0, 254, 0);
    audio_offline_render(g_buf, SR / 5);
    Feat tandy_v0 = analyze(g_buf, SR / 5);
    audio_offline_reset();
    tandy_tone(0, 254, 5);
    audio_offline_render(g_buf, SR / 5);
    Feat tandy_v5 = analyze(g_buf, SR / 5);
    check(near_ratio(tandy_v5.rms, tandy_v0.rms, 0.316228) &&
          near_ratio(tandy_v5.peak, tandy_v0.peak, 0.316228),
          "Tandy volume step 5 attenuates 10 dB (~0.316)",
          "2 dB/step volume curve mismatch");
    audio_offline_reset();
    tandy_tone(0, 0, 0);
    audio_offline_render(g_buf, SR / 2);
    Feat tandy_p0 = analyze(g_buf, SR / 2);
    double tandy_p0_hz = tandy_p0.zc / 2.0 / 0.5;
    check(tandy_p0_hz > 100.0 && tandy_p0_hz < 120.0,
          "Tandy period 0 acts as 1024 (~109 Hz)",
          "zero period frequency out of range");

    /* Tandy noise: white rate 4x slower with ctrl 6 vs 4, periodic distinct. */
    audio_offline_reset();
    port_out(0xC0, 0xF0);
    port_out(0xC0, 0xE4);              /* white, fastest */
    audio_offline_render(g_buf, SR / 5);
    Feat tandy_nfast = analyze(g_buf, SR / 5);
    audio_offline_reset();
    port_out(0xC0, 0xF0);
    port_out(0xC0, 0xE6);              /* white, period 128 */
    audio_offline_render(g_buf, SR / 5);
    Feat tandy_nslow = analyze(g_buf, SR / 5);
    check(tandy_nfast.rms > 500.0 && tandy_nslow.rms > 500.0 &&
          tandy_nfast.pos_frac > 0.3 && tandy_nfast.pos_frac < 0.7 &&
          tandy_nfast.zc > (int)(tandy_nslow.zc * 2.5) &&
          tandy_nfast.zc < (int)(tandy_nslow.zc * 5.5) &&
          tandy_nfast.hash != tandy_nslow.hash,
          "Tandy white noise rate scales ~4x with control period",
          "white noise rate/balance mismatch");
    audio_offline_reset();
    port_out(0xC0, 0xF0);
    port_out(0xC0, 0xE0);              /* periodic mode */
    audio_offline_render(g_buf, SR / 5);
    Feat tandy_nper = analyze(g_buf, SR / 5);
    check(tandy_nper.rms > 500.0 && tandy_nper.hash != tandy_nfast.hash &&
          tandy_nper.zc < tandy_nfast.zc,
          "Tandy periodic noise differs from white noise",
          "periodic/white noise unexpectedly same");

    /* 7e. audio.pcm hook: default off/no-op invariance, mutes/gain payload,
     * in-place processing, reentrancy, unregister, mixed path identity. */
    PcmProbe probe;
    memset(&probe, 0, sizeof probe);
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_offline_render(g_base, 512);
    Feat pcm_base = analyze(g_base, 512);

    audio_offline_reset();
    audio_set_speaker(1, 440);
    memset(&probe, 0, sizeof probe);
    probe.mode = 0;
    check(audio_set_pcm_hook(pcm_probe_cb, &probe) == 0,
          "audio.pcm hook installs", "audio_set_pcm_hook failed");
    audio_offline_render(g_buf, 512);
    Feat pcm_obs = analyze(g_buf, 512);
    check(pcm_obs.hash == pcm_base.hash && probe.calls == 1 &&
          probe.last_samples == 512 && probe.last_muted == 0 &&
          abs_approx((double)probe.last_gain - 1.0) < 1e-6 &&
          probe.saw_nonzero,
          "audio.pcm no-op hook observes block and preserves bytes",
          "hook changed output or payload metadata wrong");

    /* Gain/mute values are visible to the hook; muted buffer is zeros. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_set_master_volume(0.5f);
    memset(&probe, 0, sizeof probe);
    probe.mode = 0;
    audio_offline_render(g_buf, 512);
    Feat pcm_half = analyze(g_buf, 512);
    check(probe.calls == 1 && abs_approx((double)probe.last_gain - 0.5) < 1e-6 &&
          probe.last_muted == 0 &&
          near_ratio(pcm_half.rms, pcm_base.rms, 0.5),
          "audio.pcm observes master gain 0.5 and 50% output",
          "hook gain metadata or rendered level wrong");
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_set_master_mute(1);
    memset(&probe, 0, sizeof probe);
    probe.mode = 0;
    audio_offline_render(g_buf, 256);
    Feat pcm_muted = analyze(g_buf, 256);
    check(probe.calls == 1 && probe.last_muted == 1 &&
          pcm_muted.peak == 0.0 && !probe.saw_nonzero,
          "audio.pcm observes mute and sees zeroed buffer",
          "mute metadata/buffer mismatch");

    /* Modifying hook negates mixed PCM in place. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    memset(&probe, 0, sizeof probe);
    probe.mode = 2;
    audio_offline_render(g_buf, 512);
    int inverted_ok = 1;
    for (int i = 0; i < 512; i++)
        if (g_buf[i] != (int16_t)(-g_base[i])) { inverted_ok = 0; break; }
    check(probe.calls == 1 && inverted_ok,
          "audio.pcm modifying hook negates mixed PCM in place",
          "buffer not exact inversion of baseline");

    /* Zeroing hook silences output. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    memset(&probe, 0, sizeof probe);
    probe.mode = 1;
    audio_offline_render(g_buf, 256);
    Feat pcm_zero = analyze(g_buf, 256);
    check(probe.calls == 1 && pcm_zero.peak == 0.0,
          "audio.pcm zeroing hook silences output",
          "buffer not silent");

    /* Reentrant render from callback skips the hook; hook swap during
     * callback is rejected. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    memset(&probe, 0, sizeof probe);
    probe.mode = 3;
    probe.set_ret = 0;
    audio_offline_render(g_buf, 128);
    check(probe.calls == 1 && probe.reentrant == 1 &&
          probe.set_ret == -1,
          "audio.pcm callback reentrancy skipped and swap rejected",
          "recursive hook fired or swap was allowed");

    /* Unregister restores byte-identical output. */
    check(audio_set_pcm_hook(NULL, NULL) == 0,
          "audio.pcm hook clears", "clear failed");
    audio_offline_reset();
    audio_set_speaker(1, 440);
    audio_offline_render(g_buf, 512);
    Feat pcm_after = analyze(g_buf, 512);
    check(pcm_after.hash == pcm_base.hash,
          "audio.pcm cleared path is byte-identical to default",
          "output changed after clearing hook");

    /* Mixed-mode path (speaker + AY + Tandy) no-op hook invariance. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFE);
    ay_wr_base(0x220, 0x08, 0x1F);
    tandy_tone(0, 254, 0);
    audio_offline_render(g_base, 512);
    Feat mix_base = analyze(g_base, 512);
    audio_offline_reset();
    audio_set_speaker(1, 440);
    ay_wr_base(0x220, 0x07, 0x38);
    ay_wr_base(0x220, 0x00, 0xFE);
    ay_wr_base(0x220, 0x08, 0x1F);
    tandy_tone(0, 254, 0);
    memset(&probe, 0, sizeof probe);
    probe.mode = 0;
    audio_set_pcm_hook(pcm_probe_cb, &probe);
    audio_offline_render(g_buf, 512);
    Feat mix_hook = analyze(g_buf, 512);
    check(mix_hook.hash == mix_base.hash && probe.calls == 1 &&
          probe.saw_nonzero,
          "audio.pcm no-op hook preserves mixed-mode bytes",
          "mixed output changed with observing hook");
    audio_set_pcm_hook(NULL, NULL);
    audio_offline_reset();

    /* 8. PIT channel 0 scheduler: BIOS 18.2 Hz default, sound driver 0x4800
     * (64.73 Hz), 0x4800 carry chains (~18.2 Hz), divisor-change continuity,
     * and TIME_SCALE=4 fast-forward.  Deterministic, wall-clock-independent. */
    unsigned long pit_def = pit_run_ticks(65536u, 1, 60);
    check(pit_def >= 1090UL && pit_def <= 1094UL,
          "PIT0 default divisor 65536 runs ~18.2 Hz",
          "60s tick count outside 1090..1094");
    unsigned long pit_snd = pit_run_ticks(0x4800u, 1, 60);
    check(pit_snd >= 3880UL && pit_snd <= 3888UL,
          "PIT0 sound divisor 0x4800 runs ~64.7 Hz",
          "60s tick count outside 3880..3888");
    unsigned acc = 0, chained = 0;
    for (unsigned long i = 0; i < pit_snd; i++) {
        unsigned next = acc + 0x4800u;
        if (next > 0xFFFFu) { next -= 0x10000u; chained++; }
        acc = next;
    }
    check(chained >= 1090u && chained <= 1094u,
          "PIT0 0x4800 ticks chain game timer at ~18.2 Hz",
          "60s chained tick count outside 1090..1094");
    PitTimer pt;
    pit_timer_reset(&pt, 65536u);
    unsigned long phase_a = 0, phase_b = 0;
    pit_timer_take(&pt, 0, 1, 1000000UL);
    for (unsigned long long now = 10000ULL; now <= 1000000ULL; now += 10000ULL)
        phase_a += pit_timer_take(&pt, now, 1, 1000000UL);
    pit_timer_set_divisor(&pt, 0x4800u, 1000000ULL, 1);
    for (unsigned long long now = 1010000ULL; now <= 2000000ULL; now += 10000ULL)
        phase_b += pit_timer_take(&pt, now, 1, 1000000UL);
    check(phase_a >= 17UL && phase_a <= 19UL &&
          phase_b >= 63UL && phase_b <= 65UL,
          "PIT0 divisor change preserves normal-speed timing",
          "1s phases expected ~18 then ~64 ticks");
    unsigned long pit_snd_1x = pit_run_ticks(0x4800u, 1, 10);
    unsigned long pit_snd_4x = pit_run_ticks(0x4800u, 4, 10);
    check(pit_snd_4x >= 2575UL && pit_snd_4x <= 2600UL &&
          pit_snd_4x >= pit_snd_1x * 4UL - 2UL &&
          pit_snd_4x <= pit_snd_1x * 4UL + 2UL,
          "PIT0 TIME_SCALE=4 is a consistent 4x fast-forward",
          "10s tick count not 4x scale-1 count");

    printf("audio_unit: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
