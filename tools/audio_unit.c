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
static int g_checks, g_failures;

static double sqrt_approx(double x);

typedef struct {
    double peak, rms, mean;
    int zc;
    unsigned long long hash;
} Feat;

static Feat analyze(const int16_t *buf, unsigned n)
{
    Feat f;
    memset(&f, 0, sizeof f);
    unsigned long long h = 1469598103934665603ULL;
    double sum = 0.0, sq = 0.0;
    int prev = 0, have_prev = 0;
    for (unsigned i = 0; i < n; i++) {
        double v = (double)buf[i];
        double av = v < 0 ? -v : v;
        if (av > f.peak) f.peak = av;
        sum += v;
        sq += v * v;
        int s = (buf[i] > 0) - (buf[i] < 0);
        if (have_prev && s != 0 && prev != 0 && s != prev) f.zc++;
        if (s != 0) { prev = s; have_prev = 1; }
        h ^= (unsigned char)((uint16_t)buf[i] & 0xFF);
        h *= 1099511628211ULL;
        h ^= (unsigned char)(((uint16_t)buf[i] >> 8) & 0xFF);
        h *= 1099511628211ULL;
    }
    f.mean = n ? sum / (double)n : 0.0;
    f.rms = n ? sqrt_approx(sq / (double)n) : 0.0;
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

/* ---- AY helpers -------------------------------------------------------- */
static void ay_wr_base(uint16_t base, uint8_t reg, uint8_t val)
{
    port_out(base, reg);
    port_out((uint16_t)(base + 1), val);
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
