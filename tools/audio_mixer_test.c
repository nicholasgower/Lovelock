/*
 * audio_mixer_test.c - mixer checks for src/recomp/audio.c (docs/AUDIO.md
 * section 7).  Built and run by tools/audio_mixer_test.py in three variants:
 *
 *   AUDIO_OFFLINE_TEST   the mixer itself, rendered to memory
 *   MIXER_TEST_WINMM     the winmm backend on a fake device in this file
 *   MIXER_TEST_SDL       the SDL2 backend on SDL's "dummy" audio driver
 *
 * None of them can make a sound.
 */
#ifdef MIXER_TEST_WINMM
#include <windows.h>
#include <mmsystem.h>
static MMRESULT fake_open(HWAVEOUT *wo, UINT id, const WAVEFORMATEX *wf,
                          DWORD_PTR cb, DWORD_PTR inst, DWORD flags);
static MMRESULT fake_write(HWAVEOUT wo, WAVEHDR *h, UINT size);
static MMRESULT fake_ok(void);
static MMRESULT fake_close(void);
static UINT fake_count(void);
static MMRESULT fake_caps(UINT_PTR id, WAVEOUTCAPSW *caps);
static MMRESULT fake_message(HWAVEOUT wo, UINT msg, DWORD_PTR a, DWORD_PTR b);
static DWORD fake_ticks(void);
#define GetTickCount fake_ticks
#define waveOutGetNumDevs fake_count
#define waveOutGetDevCapsW(id, caps, n) fake_caps(id, caps)
#define waveOutMessage fake_message
#define waveOutOpen fake_open
#define waveOutWrite fake_write
#define waveOutPrepareHeader(wo, h, n) fake_ok()
#define waveOutUnprepareHeader(wo, h, n) fake_ok()
#define waveOutReset(wo) fake_ok()
#define waveOutClose(wo) fake_close()
#endif
#ifdef MIXER_TEST_SDL
#define SDL_MAIN_HANDLED
#include <SDL.h>
static SDL_AudioDeviceID test_sdl_open(const char *dev, int cap,
                                       const SDL_AudioSpec *want,
                                       SDL_AudioSpec *have, int allowed);
#define SDL_OpenAudioDevice test_sdl_open
#endif
#include "recomp/audio.c"
#include "host_test.h"
#include <math.h>

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

#define N 8192
#define SETTLE 1024     /* longer than one block plus the 10 ms fade */
static int16_t a[2 * N], b[2 * N], m[N];

static int iabs(int v) { return v < 0 ? -v : v; }

static int peak(const int16_t *p, int n, int stride)
{
    int v = 0;
    for (int i = 0; i < n; i++)
        if (iabs(p[i * stride]) > v) v = iabs(p[i * stride]);
    return v;
}

static int max_step(const int16_t *p, int n, int stride)
{
    int v = 0;
    for (int i = 1; i < n; i++) {
        int d = iabs(p[i * stride] - p[(i - 1) * stride]);
        if (d > v) v = d;
    }
    return v;
}

#ifdef AUDIO_OFFLINE_TEST
static void opl(int reg, int val)
{
    audio_sound_port_out8(0x388, (uint8_t)reg);
    audio_sound_port_out8(0x389, (uint8_t)val);
}

static void ay(int reg, int val)
{
    audio_sound_port_out8(0x220, (uint8_t)reg);
    audio_sound_port_out8(0x221, (uint8_t)val);
}

/* Start a steady 440 Hz-ish note on one engine. */
static void play(int src)
{
    switch (src) {
    case AUDIO_SRC_SPEAKER: audio_set_speaker(1, 440); break;
    case AUDIO_SRC_OPL2:
        opl(0x20, 0x21); opl(0x23, 0x21); opl(0x40, 0x3F); opl(0x43, 0x00);
        opl(0x60, 0xF0); opl(0x63, 0xF0); opl(0x80, 0x0F); opl(0x83, 0x0F);
        opl(0xA0, 0x44); opl(0xB0, 0x32);
        break;
    case AUDIO_SRC_AY:
        ay(0x0D, 0xA0); ay(7, 0xFE); ay(0, 508 & 255); ay(1, 508 >> 8); ay(8, 0x1F);
        break;
    default:
        audio_sound_port_out8(0xC0, 0x80 | (254 & 15));
        audio_sound_port_out8(0xC0, 254 >> 4);
        audio_sound_port_out8(0xC0, 0x90);
        break;
    }
}

static void play_all(void)
{
    audio_offline_reset();
    for (int s = 0; s < AUDIO_SRC_COUNT; s++) play(s);
}

static void test_unity(void)
{
    for (int ref = 0; ref < 2; ref++) {
        audio_set_reference_synth(ref);
        play_all();
        audio_offline_render(m, N);
        play_all();
        audio_offline_render_stereo(a, N);
        int diff = 0;
        for (int i = 0; i < N; i++) diff += a[2 * i] != m[i] || a[2 * i + 1] != m[i];
        CHECKF(peak(m, N, 1) > 8000, "ref=%d mix is not silent", ref);
        CHECKF(diff == 0, "ref=%d both channels equal the mono mix (%d differ)", ref, diff);
        /* The defaults, set explicitly, take the same path. */
        play_all();
        for (int s = 0; s < AUDIO_SRC_COUNT; s++) audio_set_source_gain(s, 100);
        audio_set_balance(0);
        audio_set_limiter(1);   /* below the ceiling the limiter is exact too */
        audio_offline_render(b, N);
        CHECKF(peak(m, N, 1) < 29204, "ref=%d mix stays below the ceiling", ref);
        CHECKF(memcmp(m, b, N * 2) == 0, "ref=%d idle limiter changes nothing", ref);
    }
    audio_set_reference_synth(0);
}

static void test_source_gain(void)
{
    AudioMeters mt;
    for (int s = 0; s < AUDIO_SRC_COUNT; s++) {
        int full, half, twice;
        audio_offline_reset(); play(s);
        audio_offline_render(m, N); full = peak(m, N, 1);
        audio_get_meters(&mt);
        for (int o = 0; o < AUDIO_SRC_COUNT; o++)
            CHECKF((mt.source[o] > 0) == (o == s), "only source %d meters (%d=%d)",
                   s, o, mt.source[o]);
        audio_offline_reset(); play(s); audio_set_source_gain(s, 50);
        audio_offline_render(m, N); half = peak(m, N, 1);
        audio_offline_reset(); play(s); audio_set_source_gain(s, 200);
        audio_offline_render(m, N); twice = peak(m, N, 1);
        CHECKF(iabs(half * 2 - full) <= 2, "source %d 50%%: %d of %d", s, half, full);
        CHECKF(iabs(twice - full * 2) <= 2, "source %d 200%%: %d of %d", s, twice, full);
        /* Silencing one source leaves the others exactly as they were. */
        play_all(); audio_set_source_gain(s, 0);
        audio_offline_render(a, N);
        audio_offline_reset();
        for (int o = 0; o < AUDIO_SRC_COUNT; o++) if (o != s) play(o);
        audio_offline_render(b, N);
        CHECKF(memcmp(a, b, N * 2) == 0, "source %d at 0%% is absent", s);
        CHECK(audio_get_source_gain(s) == 100);
    }
    audio_set_source_gain(AUDIO_SRC_AY, 999);
    CHECK(audio_get_source_gain(AUDIO_SRC_AY) == AUDIO_GAIN_MAX);
    audio_set_source_gain(AUDIO_SRC_AY, -5);
    CHECK(audio_get_source_gain(AUDIO_SRC_AY) == 0);
    audio_set_source_gain((AudioSource)99, 5);
    CHECK(audio_get_source_gain((AudioSource)99) == 0);
}

static void test_balance_mono(void)
{
    static const int bal[] = { -100, -50, -25, 0, 25, 50, 100 };
    AudioMeters mt;
    for (int k = 0; k < 7; k++) {
        int v = bal[k];
        int want_l = 4500 * (v > 0 ? 100 - v : 100) / 100;
        int want_r = 4500 * (v < 0 ? 100 + v : 100) / 100;
        audio_offline_reset(); play(AUDIO_SRC_SPEAKER); audio_set_balance(v);
        audio_offline_render_stereo(a, N);
        CHECKF(peak(a, N, 2) == want_l && peak(a + 1, N, 2) == want_r,
               "balance %d: %d/%d", v, peak(a, N, 2), peak(a + 1, N, 2));
        audio_get_meters(&mt);
        CHECKF(mt.left == want_l && mt.right == want_r, "balance %d meters %d/%d",
               v, mt.left, mt.right);
        audio_set_mono(1);
        audio_offline_render_stereo(a, SETTLE);
        audio_offline_render_stereo(a, N);
        int same = 1;
        for (int i = 0; i < N; i++) same &= a[2 * i] == a[2 * i + 1];
        CHECKF(same && peak(a, N, 2) == 4500, "mono at balance %d has the full mix", v);
    }
    audio_set_balance(-300); CHECK(audio_get_balance() == -100);
    audio_set_balance(300); CHECK(audio_get_balance() == 100);
}

static void test_limiter(void)
{
    AudioMeters mt;
    /* All engines at 200% is far beyond full scale. */
    play_all();
    for (int s = 0; s < AUDIO_SRC_COUNT; s++) audio_set_source_gain(s, 200);
    audio_set_source_gain(AUDIO_SRC_SPEAKER, 200);
    for (int c = 1; c < 9; c++) {   /* more OPL voices: a chord over full scale */
        static const uint8_t slot[9] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };
        opl(0x43 + slot[c], 0); opl(0x63 + slot[c], 0xF0); opl(0x83 + slot[c], 0x0F);
        opl(0x23 + slot[c], 0x21); opl(0x40 + slot[c], 0x3F);
        opl(0xA0 + c, 0x44 + c * 9); opl(0xB0 + c, 0x32);
    }
    audio_offline_render(m, N);
    audio_get_meters(&mt);
    CHECK(peak(m, N, 1) >= 32767);
    CHECK(mt.clipped > 0 && mt.limiter_percent == 100);
    unsigned clipped = mt.clipped;
    audio_set_limiter(1);
    audio_offline_render(m, SETTLE);
    audio_get_meters(&mt);
    clipped = mt.clipped;
    int worst = 0;
    for (int r = 0; r < 20; r++) {
        audio_offline_render(m, N);
        if (peak(m, N, 1) > worst) worst = peak(m, N, 1);
    }
    audio_get_meters(&mt);
    CHECKF(worst <= 29204, "limiter ceiling: peak %d", worst);
    CHECKF(worst > 27000, "limiter does not over-reduce: peak %d", worst);
    CHECK(mt.clipped == clipped);
    CHECK(mt.limiter_percent < 100);

    /* A steady loud tone settles at a constant gain: it is turned down, not
     * flattened, so the output is the input times one factor. */
    audio_offline_reset(); play(AUDIO_SRC_OPL2);
    opl(0x40, 0x3F); opl(0xC0, 1);
    audio_offline_render(b, N);
    double in = peak(b, N, 1);
    g_mix.limit_gain = 1.0; g_mix.limit_hold = 0;
    double lo = 9.0, hi = 0.0;
    int over = 0;
    for (int i = 0; i < 44100; i++) {
        double x = b[i % 4096] * (60000.0 / in);
        double g = mix_limit_gain(x);
        over += mix_abs(x * g) > MIX_LIMIT_CEILING + 1e-6;
        if (i > 22050) { if (g < lo) lo = g; if (g > hi) hi = g; }
    }
    CHECKF(over == 0, "%d samples over the ceiling", over);
    CHECKF(hi - lo < 0.001, "steady tone gain varies %.5f..%.5f", lo, hi);
    for (int i = 0; i < 3 * 44100; i++) mix_limit_gain(0.0);
    CHECK(g_mix.limit_gain == 1.0);
}

/* Change one control while a steady level plays and look at the sample steps.
 * A 20 Hz speaker square is constant for 1102 samples, so any step other than
 * its own edges comes from the control. */
static int quiet_change(void (*change)(void), int *before, int *after)
{
    audio_offline_reset();
    audio_set_speaker(1, 20);
    audio_offline_render_stereo(a, 64);
    *before = a[127];
    change();
    audio_offline_render_stereo(a, 900);
    *after = a[2 * 899 + 1];
    int l = max_step(a, 900, 2), r = max_step(a + 1, 900, 2);
    return l > r ? l : r;
}

static void ch_vol0(void) { audio_set_master_volume(0.0f); }
static void ch_mute(void) { audio_set_master_mute(1); }
static void ch_gain(void) { audio_set_source_gain(AUDIO_SRC_SPEAKER, 0); }
static void ch_gain2(void) { audio_set_source_gain(AUDIO_SRC_SPEAKER, 200); }
static void ch_left(void) { audio_set_balance(-100); }
static void ch_limit(void) { audio_set_limiter(1); }

static void test_ramps(void)
{
    static const struct { const char *name; void (*fn)(void); int end; } t[] = {
        { "volume 0", ch_vol0, 0 }, { "mute", ch_mute, 0 },
        { "source gain 0", ch_gain, 0 }, { "source gain 200", ch_gain2, 9000 },
        { "balance left", ch_left, 0 }, { "limiter on", ch_limit, 4500 },
    };
    for (int i = 0; i < 6; i++) {
        int before, after, step = quiet_change(t[i].fn, &before, &after);
        CHECKF(before == 4500 && after == t[i].end, "%s: %d -> %d", t[i].name,
               before, after);
        CHECKF(step <= 12, "%s: largest step %d", t[i].name, step);
    }
    /* Changing the target every block, like a dragged slider, stays smooth. */
    audio_offline_reset();
    audio_set_speaker(1, 20);
    int worst = 0;
    audio_offline_render(m, 32);
    for (int k = 0; k < 8; k++) {
        audio_set_master_volume(k & 1 ? 1.0f : 0.2f);
        audio_offline_render(m + 32 + k * 100, 100);
    }
    worst = max_step(m, 832, 1);
    CHECKF(worst <= 12, "reversed fades: largest step %d", worst);
    /* Limiter switching while it is working hard. */
    audio_offline_reset();
    audio_set_speaker(1, 20);
    audio_set_source_gain(AUDIO_SRC_SPEAKER, 200);
    g_mix.fresh = 1;
    audio_set_limiter(1);
    audio_offline_render(m, 32);
    g_mix.limit_gain = 0.5; g_mix.limit_hold = 1000;
    audio_set_limiter(0);
    audio_offline_render(m, 900);
    CHECKF(max_step(m, 900, 1) <= 12 && m[899] == 9000, "limiter off: step %d end %d",
           max_step(m, 900, 1), m[899]);
}

static void test_mute_exact(void)
{
    play_all();
    audio_offline_render(m, 512);
    audio_set_master_mute(1);
    audio_offline_render(m, SETTLE);
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);
    /* A guest that keeps playing while muted resumes in step. */
    audio_set_master_mute(0);
    audio_offline_render(m, SETTLE);
    audio_offline_render(a, N);
    play_all();
    audio_offline_render(m, 512 + SETTLE);
    audio_offline_render(m, N);
    audio_offline_render(m, SETTLE);
    audio_offline_render(b, N);
    CHECK(memcmp(a, b, N * 2) == 0);
}

static struct { unsigned calls, samples; int first; } g_hook;
static void hook_fn(void *user, int16_t *pcm, unsigned samples, int muted, float gain)
{
    (void)user; (void)muted; (void)gain;
    g_hook.calls++;
    g_hook.samples += samples;
    g_hook.first = pcm[0];
    for (unsigned i = 0; i < samples; i++) pcm[i] = 1000;
}

static void test_hook(void)
{
    /* The hook still gets mono int16 before balance, and what it writes
     * reaches both channels. */
    audio_offline_reset(); play(AUDIO_SRC_SPEAKER);
    audio_set_balance(50);
    CHECK(audio_set_pcm_hook(hook_fn, NULL) == 0);
    audio_offline_render_stereo(a, 1024);
    CHECK(g_hook.calls == 2 && g_hook.samples == 1024);
    CHECK(iabs(g_hook.first) == 4500);
    CHECK(a[0] == 500 && a[1] == 1000);
    audio_set_pcm_hook(NULL, NULL);
}

static void test_tone(void)
{
    audio_offline_reset();
    CHECK(audio_play_test_tone() == 0);     /* no device */
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);
    g_audio_ready = 1;
    CHECK(audio_play_test_tone() == 1);
    int total = 0, step = 0, top = 0, last = 0;
    for (int k = 0; k < 7; k++) {
        audio_offline_render(m, N);
        for (int i = 0; i < N; i++) {
            if (m[i]) last = k * N + i;
            if (iabs(m[i] - total) > step) step = iabs(m[i] - total);
            total = m[i];
        }
        if (peak(m, N, 1) > top) top = peak(m, N, 1);
    }
    CHECKF(top > 4400 && top <= 4500, "tone peak %d", top);
    CHECKF(last > 43000 && last < 44100, "tone ends at %d", last);
    CHECKF(step < 330, "tone has no click: step %d", step);
    /* Asking again while it plays extends it without a jump. */
    audio_play_test_tone();
    audio_offline_render(m, 5000);
    audio_play_test_tone();
    audio_offline_render(m + 5000, 2000);
    CHECKF(max_step(m, 7000, 1) < 330, "tone repeat: step %d", max_step(m, 7000, 1));
    audio_offline_render(m, 4096);
    audio_set_master_mute(1);
    audio_offline_render(m, SETTLE);
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);
    audio_offline_reset();
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);              /* reset drops a playing tone */
    g_audio_ready = 0;
}

static void test_volume_env(void)
{
    AudioMeters mt;
    audio_offline_reset();
    for (int i = 0; i <= 100; i++) {
        audio_set_master_volume((float)i / 100.0f);
        CHECKF(audio_get_master_volume() == i, "volume %d", i);
    }

    set_env("SIMEARTH_GAIN_SPEAKER", "150"); set_env("SIMEARTH_GAIN_ADLIB", "900");
    set_env("SIMEARTH_GAIN_COVOX", "junk"); set_env("SIMEARTH_GAIN_TANDY", "-3");
    set_env("SIMEARTH_BALANCE", "-40"); set_env("SIMEARTH_MONO", "1");
    set_env("SIMEARTH_LIMITER", "1");
    audio_init();
    CHECK(audio_get_source_gain(AUDIO_SRC_SPEAKER) == 150);
    CHECK(audio_get_source_gain(AUDIO_SRC_OPL2) == 200);
    CHECK(audio_get_source_gain(AUDIO_SRC_AY) == 100);
    CHECK(audio_get_source_gain(AUDIO_SRC_TANDY) == 0);
    CHECK(audio_get_balance() == -40 && audio_get_mono() && audio_get_limiter());
    /* Startup values apply from the first sample, without a fade. */
    audio_set_speaker(1, 440);
    audio_offline_render(m, 64);
    CHECK(m[0] == 6750);
    set_env("SIMEARTH_GAIN_SPEAKER", NULL); set_env("SIMEARTH_GAIN_ADLIB", NULL);
    set_env("SIMEARTH_GAIN_COVOX", NULL); set_env("SIMEARTH_GAIN_TANDY", NULL);
    set_env("SIMEARTH_BALANCE", NULL); set_env("SIMEARTH_MONO", NULL);
    set_env("SIMEARTH_LIMITER", NULL);
    audio_init();
    CHECK(audio_get_source_gain(AUDIO_SRC_TANDY) == 100 && !audio_get_limiter());

    /* Meters fall back to zero after the sound stops. */
    audio_set_speaker(1, 440);
    audio_offline_render_stereo(a, N);
    audio_set_speaker(0, 440);
    audio_offline_render_stereo(a, 4096);
    audio_get_meters(&mt);
    CHECK(mt.source[0] > 0 && mt.source[0] < 4500 && mt.left == mt.right);
    for (int k = 0; k < 20; k++) audio_offline_render_stereo(a, N);
    audio_get_meters(&mt);
    CHECK(mt.source[0] == 0 && mt.left == 0 && mt.right == 0);
}

/* ---- PC speaker filter (docs/AUDIO.md section 8) ---- */

/* Authentic, Softened, then low-pass at the ends and middle of its range. */
static const struct { const char *name; int tone, hz; } g_tone[] = {
    { "authentic", AUDIO_SPEAKER_AUTHENTIC, 2000 },
    { "softened", AUDIO_SPEAKER_SOFTENED, 2000 },
    { "low-pass-500", AUDIO_SPEAKER_LOWPASS, 500 },
    { "low-pass-2000", AUDIO_SPEAKER_LOWPASS, 2000 },
    { "low-pass-8000", AUDIO_SPEAKER_LOWPASS, 8000 },
};
#define TONES 5

static void set_tone(int k)
{
    audio_set_speaker_tone(g_tone[k].tone);
    audio_set_speaker_cutoff(g_tone[k].hz);
}

/* Share of the power of p[0..4095] in dB that lies above split Hz (Hann
 * window), relative to the power of a full-amplitude square. */
static double high_db(const int16_t *p, double split)
{
    enum { L = 4096 };
    double sum = 0.0, norm = 0.0;
    static double x[L];
    for (int i = 0; i < L; i++) {
        double w = 0.5 - 0.5 * cos(2.0 * AUDIO_PI * i / L);
        x[i] = p[i] * w;
        norm += w * w * 4500.0 * 4500.0;
    }
    for (int k = (int)(split * L / AUDIO_SR) + 1; k < L / 2; k++) {
        double c = 2.0 * cos(2.0 * AUDIO_PI * k / L), s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < L; i++) {
            double s0 = x[i] + c * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        sum += 2.0 * (s1 * s1 + s2 * s2 - c * s1 * s2) / L;
    }
    return 10.0 * log10(sum / norm + 1e-12);
}

static void write_wav(const char *path, const int16_t *p, unsigned n)
{
    uint32_t rate = AUDIO_SR, bytes = n * 2;
    uint8_t h[44] = "RIFF....WAVEfmt ";
    uint32_t v[7] = { 36 + bytes, 16, 1 | 1 << 16, rate, rate * 2, 2 | 16 << 16, bytes };
    static const int at[7] = { 4, 16, 20, 24, 28, 32, 40 };
    for (int i = 0; i < 7; i++)
        for (int b = 0; b < 4; b++) h[at[i] + b] = (uint8_t)(v[i] >> (8 * b));
    memcpy(h + 36, "data", 4);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(h, 1, 44, f);
    fwrite(p, 2, n, f);     /* little-endian hosts only, like the players */
    fclose(f);
}

static void test_speaker_authentic(void)
{
    static const unsigned freq[] = { 20, 440, 1234, 19999, 298295 };
    for (int ref = 0; ref < 2; ref++) {
        audio_set_reference_synth(ref);
        for (int f = 0; f < 5; f++) {
            /* Every sample is the bare square wave. */
            audio_offline_reset();
            CHECK(audio_get_speaker_tone() == AUDIO_SPEAKER_AUTHENTIC);
            audio_set_speaker(1, freq[f]);
            audio_offline_render(m, N);
            double ph = 0.0;
            int bad = 0;
            for (int i = 0; i < N; i++) {
                bad += m[i] != (freq[f] > 20000 ? 0 : ph < 0.5 ? 4500 : -4500);
                ph += (double)freq[f] / AUDIO_SR;
                if (ph >= 1.0) ph -= 1.0;
            }
            CHECKF(bad == 0, "ref=%d %u Hz: %d samples changed", ref, freq[f], bad);
        }
        /* A cutoff alone, or leaving a filter, changes nothing either. */
        play_all();
        audio_offline_render(a, SETTLE);
        audio_offline_render(a, N);
        play_all();
        set_tone(3);
        audio_offline_render(b, 300);
        audio_set_speaker_tone(AUDIO_SPEAKER_AUTHENTIC);
        audio_set_speaker_cutoff(500);
        audio_offline_render(b, SETTLE - 300);
        audio_offline_render(b, N);
        CHECKF(memcmp(a, b, N * 2) == 0, "ref=%d authentic again is exact", ref);
        /* The other engines never pass through the filter. */
        for (int k = 1; k < TONES; k++) {
            for (int on = 0; on < 2; on++) {
                audio_offline_reset();
                for (int s = 1; s < AUDIO_SRC_COUNT; s++) play(s);
                if (on) set_tone(k);
                audio_offline_render(on ? b : a, N);
            }
            CHECKF(peak(a, N, 1) > 4500 && memcmp(a, b, N * 2) == 0,
                   "ref=%d %s leaves the other engines alone", ref, g_tone[k].name);
        }
    }
    audio_set_reference_synth(0);
}

/* The filter itself: response to one impulse. */
static void test_speaker_response(void)
{
    enum { L = 4096 };
    static double h[L];
    for (int k = 1; k < TONES; k++) {
        audio_offline_reset();
        set_tone(k);
        speaker_filter_update(1);
        double sum = 0.0, low = 0.0, re = 0.0, im = 0.0;
        for (int i = 0; i < L; i++) {
            h[i] = speaker_filter_next(i ? 0.0 : 1.0);
            double w = 2.0 * AUDIO_PI * g_tone[k].hz * i / AUDIO_SR;
            sum += h[i];
            if (h[i] < low) low = h[i];
            re += h[i] * cos(w);
            im += h[i] * sin(w);
        }
        double db3 = 10.0 * log10(re * re + im * im);
        CHECKF(fabs(sum - 1.0) < 1e-4, "%s: DC gain %.6f", g_tone[k].name, sum);
        CHECKF(low == 0.0, "%s: does not ring (%.6f)", g_tone[k].name, low);
        CHECKF(fabs(db3 + 3.0103) < 0.01, "%s: %.3f dB at the cutoff",
               g_tone[k].name, db3);
        CHECKF(h[L - 1] == 0.0 && g_mix.pole[0] == 0.0 && g_mix.pole[1] == 0.0,
               "%s: decays to exactly zero", g_tone[k].name);
        /* A damaged state repairs itself on the next sample. */
        g_mix.pole[0] = g_mix.pole[1] = NAN;
        double v = speaker_filter_next(100.0);
        CHECKF(v >= 0.0 && v <= 100.0, "%s: NaN gives %f", g_tone[k].name, v);
    }
}

static void test_speaker_spectrum(void)
{
    static const unsigned note[] = { 220, 440, 1000, 2000 };
    /* Required cut of the power above 4 kHz, dB. */
    static const double need[TONES] = { 0.0, 9.0, 30.0, 12.0, 1.0 };
    static int16_t song[4 * N];
    for (int k = 0; k < TONES; k++) {
        double cut_min = 99.0, cut_max = 0.0;
        for (int f = 0; f < 4; f++) {
            audio_offline_reset();
            audio_set_speaker(1, note[f]);
            audio_offline_render(m, SETTLE);
            audio_offline_render(m, N);
            double before = high_db(m, 4000.0);
            audio_offline_reset();
            set_tone(k);
            audio_set_speaker(1, note[f]);
            audio_offline_render(song + f * N, N);
            CHECKF(peak(song + f * N, N, 1) <= 4500, "%s %u Hz: peak %d",
                   g_tone[k].name, note[f], peak(song + f * N, N, 1));
            double cut = before - high_db(song + f * N + SETTLE, 4000.0);
            if (cut < cut_min) cut_min = cut;
            if (cut > cut_max) cut_max = cut;
        }
        printf("speaker %-14s power above 4 kHz: %.1f to %.1f dB lower\n",
               g_tone[k].name, cut_min, cut_max);
        CHECKF(cut_min >= need[k] && (k || cut_max < 0.01), "%s: cut %.1f..%.1f",
               g_tone[k].name, cut_min, cut_max);
        char path[64];
        snprintf(path, sizeof path, "speaker_%s.wav", g_tone[k].name);
        write_wav(path, song, 4 * N);       /* for listening */
    }
}

/* The filter runs after the square wave, so notes, rests and the other
 * engines' register writes happen on the same samples as before. */
static void test_speaker_timing(void)
{
    static const unsigned seq[] = { 440, 0, 880, 298295, 660, 1234, 0, 300 };
    static double phase[64], env[64];
    static unsigned tail[64];
    for (int k = 0; k < TONES; k++) {
        int16_t *out = k ? b : a;
        play_all();
        for (int s = 1; s < AUDIO_SRC_COUNT; s++) audio_set_source_gain(s, 0);
        set_tone(k);
        int same = 1;
        for (int i = 0; i < 64; i++) {
            if (i % 8 == 0) audio_set_speaker(seq[i / 8] != 0, seq[i / 8]);
            if (i % 5 == 0) opl(0xA0, 0x40 + i);
            audio_offline_render(out + i * 256, 256);
            if (!k) {
                phase[i] = g_phase;
                env[i] = g_opl_ch[0].op[1].phase;
                tail[i] = g_ev_tail;
            }
            same &= phase[i] == g_phase && env[i] == g_opl_ch[0].op[1].phase &&
                    tail[i] == g_ev_tail;
        }
        CHECKF(same, "%s: waveform position and events unchanged", g_tone[k].name);
        if (!k) continue;
        /* After each edge of the square the filtered wave turns the same way
         * within a few samples: at once with one stage, up to 0.2 ms later
         * with two at the lowest cutoff. */
        int lag = 0, edges = 0;
        for (int i = 1; i < 64 * 256 - 32; i++) {
            int d = a[i] - a[i - 1], n = 0;
            if (iabs(d) < 4500) continue;
            edges++;
            while (n < 32 && (b[i + n] - b[i + n - 1] > 0) != (d > 0)) n++;
            if (n > lag) lag = n;
        }
        CHECKF(edges > 200 && lag <= (g_tone[k].tone == AUDIO_SPEAKER_SOFTENED ? 0 : 8),
               "%s: an edge turns the wave %d samples late", g_tone[k].name, lag);
        /* Rests stay silent once the last edge has faded. */
        CHECKF(peak(b + 3 * 2048 + 1024, 1024, 1) == 0 &&
               peak(b + 6 * 2048 + 1024, 1024, 1) == 0, "%s: rests are silent",
               g_tone[k].name);
    }
}

/* Switch between all presets at many points of a note.  The difference from
 * not switching must start at almost nothing and grow with the fade. */
static void test_speaker_changes(void)
{
    double worst = 0.0;
    int top = 0;
    for (int from = 0; from < TONES; from++)
        for (int to = 0; to < TONES; to++)
            for (int at = 0; at < 40; at++) {
                for (int sw = 0; sw < 2; sw++) {
                    audio_offline_reset();
                    set_tone(from);
                    audio_set_speaker(1, 440);
                    audio_offline_render(sw ? b : a, 700 + at * 7);
                    if (sw) set_tone(to);
                    audio_offline_render(sw ? b : a, 900);
                }
                if (peak(b, 900, 1) > top) top = peak(b, 900, 1);
                for (int i = 0; i < 441; i++) {
                    double d = iabs(b[i] - a[i]) / (9000.0 * (i + 1) / 441.0 + 1.0);
                    if (d > worst) worst = d;
                }
            }
    CHECKF(worst <= 4.0, "live changes grow %.2f times as fast as a plain fade", worst);
    CHECKF(top <= 4500, "live changes peak at %d", top);

    /* A dragged cutoff and quick preset changes stay in range too. */
    audio_offline_reset();
    audio_set_speaker(1, 440);
    for (int i = 0; i < 400; i++) {
        audio_set_speaker_tone(i / 3 % 3);
        audio_set_speaker_cutoff(500 + i * 1700 % 7500);
        audio_offline_render(m, 64);
        CHECK(peak(m, 64, 1) <= 4500);
    }

    /* Loudest case: 200% stays unclipped, as without the filter. */
    AudioMeters mt;
    for (int k = 0; k < TONES; k++) {
        audio_offline_reset();
        set_tone(k);
        audio_set_source_gain(AUDIO_SRC_SPEAKER, 200);
        audio_set_speaker(1, 100);
        audio_offline_render(m, N);
        audio_get_meters(&mt);
        CHECKF(peak(m, N, 1) >= 8990 && peak(m, N, 1) <= 9000 && !mt.clipped,
               "%s at 200%%: %d", g_tone[k].name, peak(m, N, 1));
    }

    /* A new start does not inherit filter state or settings. */
    audio_offline_reset();
    CHECK(audio_get_speaker_tone() == AUDIO_SPEAKER_AUTHENTIC &&
          audio_get_speaker_cutoff() == AUDIO_CUTOFF_DEFAULT);
    set_tone(2);
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);
    audio_set_speaker_tone(99);
    CHECK(audio_get_speaker_tone() == AUDIO_SPEAKER_LOWPASS);
    audio_set_speaker_cutoff(1);
    CHECK(audio_get_speaker_cutoff() == AUDIO_CUTOFF_MIN);
    audio_set_speaker_cutoff(99999);
    CHECK(audio_get_speaker_cutoff() == AUDIO_CUTOFF_MAX);
}

static void test_speaker_preview(void)
{
    audio_offline_reset();
    CHECK(audio_play_speaker_tone() == 0);  /* no device */
    audio_offline_render(m, N);
    CHECK(peak(m, N, 1) == 0);
    g_audio_ready = 1;
    double high[2];
    for (int k = 0; k < 2; k++) {
        audio_offline_reset();
        if (k) set_tone(3);
        audio_set_source_gain(AUDIO_SRC_SPEAKER, 50);
        CHECK(audio_play_speaker_tone() == 1);
        audio_offline_render(m, 64);
        CHECKF(iabs(m[0]) <= 12, "preview %d fades in: %d", k, m[0]);
        audio_offline_render(m, SETTLE);
        audio_offline_render(m, N);
        CHECKF(peak(m, N, 1) > 2000 && peak(m, N, 1) <= 2250,
               "preview %d follows the speaker level: %d", k, peak(m, N, 1));
        high[k] = high_db(m, 4000.0);
        for (int i = 0; i < 6; i++) audio_offline_render(m, N);
        CHECK(peak(m, N, 1) == 0);          /* about a second, then silence */
    }
    CHECKF(high[0] - high[1] > 12.0, "preview is filtered: %.1f dB", high[0] - high[1]);
    /* It does not move the game's own note. */
    audio_offline_reset();
    audio_set_speaker(1, 330);
    audio_offline_render(a, N);
    double ph = g_phase;
    audio_offline_reset();
    audio_set_speaker(1, 330);
    audio_play_speaker_tone();
    audio_offline_render(b, N);
    CHECK(g_phase == ph && memcmp(a, b, N * 2) != 0);
    audio_offline_reset();
    g_audio_ready = 0;
}

static void test_speaker_env(void)
{
    static const struct { const char *tone, *hz; int want, want_hz; } t[] = {
        { NULL, NULL, 0, 2000 }, { "authentic", "3000", 0, 3000 },
        { "Softened", "10", 1, 500 }, { "LOW-PASS", "99999", 2, 8000 },
        { "low-pass-", "junk", 0, 2000 }, { "", "", 0, 2000 },
    };
    for (int i = 0; i < 6; i++) {
        set_env("SIMEARTH_SPEAKER_TONE", t[i].tone);
        set_env("SIMEARTH_SPEAKER_CUTOFF", t[i].hz);
        audio_init();
        CHECKF(audio_get_speaker_tone() == t[i].want &&
               audio_get_speaker_cutoff() == t[i].want_hz, "env %d: %d %d", i,
               audio_get_speaker_tone(), audio_get_speaker_cutoff());
    }
    set_env("SIMEARTH_SPEAKER_TONE", NULL);
    set_env("SIMEARTH_SPEAKER_CUTOFF", NULL);
}

int main(void)
{
    test_unity();
    test_source_gain();
    test_balance_mono();
    test_limiter();
    test_ramps();
    test_mute_exact();
    test_hook();
    test_tone();
    test_volume_env();
    test_speaker_authentic();
    test_speaker_response();
    test_speaker_spectrum();
    test_speaker_timing();
    test_speaker_changes();
    test_speaker_preview();
    test_speaker_env();
    return ht_finish("mixer_offline");
}

#else /* a real backend on a silent device */

#define CAP_FRAMES (SR_CAP * 24)
#define SR_CAP 44100
static int16_t g_cap[CAP_FRAMES * 2];
static volatile unsigned g_cap_frames;
static volatile int g_channels, g_underruns;

static void capture(const void *data, unsigned bytes)
{
    unsigned n = bytes / 4, at = g_cap_frames;
    if (at + n > CAP_FRAMES) return;
    memcpy(g_cap + 2 * at, data, bytes);
    AUD_BARRIER();
    g_cap_frames = at + n;
}

#ifdef MIXER_TEST_WINMM
/* Plays buffers in order at the real rate; reports a gap as an underrun. */
static volatile int g_frozen;   /* takes no more sound */
static WAVEHDR *volatile g_q[64];
static volatile LONG g_q_head, g_q_tail;
static double g_q_end[64];      /* when each buffer ends, ms */
static double g_free_at;        /* when the last queued buffer ends, ms */

static double now_ms(void)
{
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return 1000.0 * (double)c.QuadPart / (double)f.QuadPart;
}

static DWORD WINAPI fake_device(LPVOID unused)
{
    /* Sleep(1) can take 16 ms, which would make this device late, not the
     * backend. */
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL,
                                          0x2 /* high resolution */, TIMER_ALL_ACCESS);
    (void)unused;
    for (;;) {
        if (g_q_tail == g_q_head) { Sleep(1); continue; }
        AUD_BARRIER();
        WAVEHDR *h = g_q[g_q_tail & 63];
        double t, end = g_q_end[g_q_tail & 63];
        while ((t = now_ms()) < end) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((end - t) * 10000.0) - 1;
            if (!timer || !SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
                Sleep(1);
            else
                WaitForSingleObject(timer, INFINITE);
        }
        while (g_frozen) Sleep(1);
        AUD_BARRIER();
        g_q_tail++;
        h->dwFlags |= WHDR_DONE;
    }
    return 0;
}

/* The PC slept: the clock is ahead, and the device may need a moment. */
static volatile unsigned g_slept;
static DWORD fake_ticks(void) { return (DWORD)GetTickCount64() + g_slept; }

static MMRESULT fake_ok(void) { return MMSYSERR_NOERROR; }

/* Two devices with one name.  The endpoint id of the second is g_pulled's. */
static volatile int g_pulled, g_streams;
static volatile UINT g_open_id;

static MMRESULT fake_close(void) { g_streams--; return MMSYSERR_NOERROR; }
static UINT fake_count(void) { return g_pulled ? 1 : 2; }

static MMRESULT fake_caps(UINT_PTR id, WAVEOUTCAPSW *caps)
{
    if (id >= fake_count()) return MMSYSERR_BADDEVICEID;
    memset(caps, 0, sizeof *caps);
    wcscpy(caps->szPname, L"K\u00f6pfe");
    return MMSYSERR_NOERROR;
}

static MMRESULT fake_message(HWAVEOUT wo, UINT msg, DWORD_PTR a, DWORD_PTR b)
{
    static const WCHAR *const ids[2] = { L"{0.0}.{one}", L"{0.0}.{two}" };
    UINT_PTR i = (UINT_PTR)wo;
    if (i >= fake_count()) return MMSYSERR_BADDEVICEID;
    if (msg == WAVE_QUERY_ID_SIZE) {
        *(ULONG *)a = (ULONG)((wcslen(ids[i]) + 1) * sizeof(WCHAR));
        return MMSYSERR_NOERROR;
    }
    if (msg != WAVE_QUERY_ID || b < (wcslen(ids[i]) + 1) * sizeof(WCHAR))
        return MMSYSERR_NOTSUPPORTED;
    wcscpy((WCHAR *)a, ids[i]);
    return MMSYSERR_NOERROR;
}

static MMRESULT fake_open(HWAVEOUT *wo, UINT id, const WAVEFORMATEX *wf,
                          DWORD_PTR cb, DWORD_PTR inst, DWORD flags)
{
    static int device_running;
    (void)cb; (void)inst; (void)flags;
    if (id != WAVE_MAPPER && id >= fake_count()) return MMSYSERR_BADDEVICEID;
    g_open_id = id;
    g_streams++;
    g_channels = wf->nBlockAlign == 4 && wf->nAvgBytesPerSec == 4 * SR_CAP ?
                 wf->nChannels : -1;
    *wo = (HWAVEOUT)(uintptr_t)1;
    if (!device_running) CloseHandle(CreateThread(NULL, 0, fake_device, NULL, 0, NULL));
    device_running = 1;
    return MMSYSERR_NOERROR;
}

static MMRESULT fake_write(HWAVEOUT wo, WAVEHDR *h, UINT size)
{
    (void)wo; (void)size;
    if (g_pulled && g_open_id == 1) return MMSYSERR_NODRIVER;
    double t = now_ms();
    if (g_free_at && g_free_at < t) g_underruns++;
    if (g_free_at < t) g_free_at = t;
    g_free_at += 1000.0 * h->dwBufferLength / (4.0 * SR_CAP);
    capture(h->lpData, h->dwBufferLength);
    g_q[g_q_head & 63] = h;
    g_q_end[g_q_head & 63] = g_free_at;
    AUD_BARRIER();
    g_q_head++;
    return MMSYSERR_NOERROR;
}

static void nap(void) { Sleep(5); }
#else
static SDL_AudioCallback g_real_cb;

/* The dummy driver asks for a block at the real rate.  Filling one must take
 * less time than playing it, or a real device would run dry. */
static void SDLCALL capture_cb(void *user, Uint8 *stream, int len)
{
    Uint64 t = SDL_GetPerformanceCounter();
    g_real_cb(user, stream, len);
    double ms = 1000.0 * (double)(SDL_GetPerformanceCounter() - t) /
                (double)SDL_GetPerformanceFrequency();
    if (ms > 1000.0 * len / (4.0 * SR_CAP)) g_underruns++;
    capture(stream, (unsigned)len);
}

static volatile int g_no_device;        /* opening takes a while and fails */
static SDL_threadID g_main_thread;

#undef SDL_OpenAudioDevice
static SDL_AudioDeviceID test_sdl_open(const char *dev, int cap,
                                       const SDL_AudioSpec *want,
                                       SDL_AudioSpec *have, int allowed)
{
    SDL_AudioSpec w = *want;
    const char *drv = SDL_GetCurrentAudioDriver();
    if (!drv || strcmp(drv, "dummy") != 0) {
        printf("FAIL refusing to open audio driver %s\n", drv ? drv : "(none)");
        exit(1);
    }
    if (g_no_device) {
        if (SDL_ThreadID() != g_main_thread) SDL_Delay(400);
        return 0;
    }
    g_channels = want->channels;
    g_real_cb = want->callback;
    w.callback = capture_cb;
    return SDL_OpenAudioDevice(dev, cap, &w, have, allowed);
}

static void nap(void) { SDL_Delay(5); }
#endif

/* Wait for more output; returns the frame it starts at. */
static unsigned advance(unsigned frames)
{
    unsigned from = g_cap_frames;
    for (int i = 0; i < 1000 && g_cap_frames < from + frames; i++) nap();
    AUD_BARRIER();
    return from;
}

int main(void)
{
#ifdef MIXER_TEST_SDL
    SDL_SetMainReady();
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
#endif
    set_env("SIMEARTH_HEADLESS", NULL);
    audio_init();
    CHECK(g_audio_ready);
    CHECK(g_channels == 2);
    audio_set_speaker(1, 20);
    advance(4096);
    unsigned f = advance(8192);
    int same = 1;
    for (unsigned i = f; i < f + 8192; i++) same &= g_cap[2 * i] == g_cap[2 * i + 1];
    CHECK(same && peak(g_cap + 2 * f, 8192, 2) == 4500);

    /* Every control, live.  Edges of the 20 Hz square aside, no sample may
     * step further than three fades at once do: 9000 / 441 each. */
    f = g_cap_frames;
    for (int k = 0; k < 24; k++) {
        audio_set_balance(k % 3 * 100 - 100);
        audio_set_source_gain(AUDIO_SRC_SPEAKER, k & 1 ? 40 : 200);
        audio_set_master_volume(k & 2 ? 0.3f : 1.0f);
        audio_set_mono(k & 4);
        audio_set_limiter(k & 8);
        audio_set_master_mute(k % 5 == 4);
        advance(1500);
    }
    unsigned end = g_cap_frames;
    int clicks = 0;
    for (unsigned i = 2 * f + 2; i < 2 * end; i++) {
        int now = g_cap[i], was = g_cap[i - 2];
        if ((now ^ was) >= 0 && iabs(now - was) > 62) clicks++;
    }
    CHECKF(clicks == 0, "live changes: %d clicks in %u frames", clicks, end - f);

    /* Speaker filter settings, live: always within the square's own range. */
    audio_set_source_gain(AUDIO_SRC_SPEAKER, 100);
    audio_set_master_volume(1.0f);
    audio_set_speaker(1, 440);
    advance(4096);
    f = g_cap_frames;
    for (int k = 0; k < 12; k++) {
        audio_set_speaker_tone(k % 3);
        audio_set_speaker_cutoff(500 + k * 1700 % 7500);
        advance(700);
    }
    CHECKF(peak(g_cap + 2 * f, (int)(g_cap_frames - f), 2) <= 4500,
           "live speaker tone: peak %d", peak(g_cap + 2 * f, (int)(g_cap_frames - f), 2));

    /* Each setting really reaches the running backend: only the raw square sits
     * at +-4500 all the time, and the lowest cutoff never gets there. */
    static const struct { int tone, hz; } live[4] = {
        { AUDIO_SPEAKER_AUTHENTIC, 500 }, { AUDIO_SPEAKER_SOFTENED, 500 },
        { AUDIO_SPEAKER_LOWPASS, 8000 }, { AUDIO_SPEAKER_LOWPASS, 500 },
    };
    int top[4], flat[4];
    for (int k = 0; k < 4; k++) {
        audio_set_speaker_tone(live[k].tone);
        audio_set_speaker_cutoff(live[k].hz);
        advance(2048);          /* the change and its fade */
        f = advance(2048);
        top[k] = peak(g_cap + 2 * f, 2048, 2);
        flat[k] = 0;
        for (unsigned i = f; i < f + 2048; i++) flat[k] += iabs(g_cap[2 * i]) == 4500;
        CHECKF(top[k] > 2000 && top[k] <= 4500, "live tone %d: peak %d", k, top[k]);
        CHECKF(k ? flat[k] < 1800 : flat[k] == 2048,
               "live tone %d: %d of 2048 samples at full level", k, flat[k]);
    }
    CHECKF(flat[3] == 0 && flat[2] > 500,
           "live cutoff: %d samples at full level at 500 Hz, %d at 8000 Hz",
           flat[3], flat[2]);

    audio_set_mono(0); audio_set_balance(100); audio_set_master_mute(0);
    audio_set_speaker(0, 20);
    CHECK(audio_play_test_tone() == 1);
    advance(4096);
    f = advance(8192);
    CHECK(peak(g_cap + 2 * f, 8192, 2) == 0 && peak(g_cap + 2 * f + 1, 8192, 2) > 1000);
    advance(16384);
    AudioMeters mt;
    audio_get_meters(&mt);
    CHECKF(mt.left < mt.right, "meters %d/%d", mt.left, mt.right);
    /* A busy machine may delay a thread once; a slow mixer would fail often. */
    CHECKF(g_underruns <= 2, "%d underruns in %u frames", g_underruns, g_cap_frames);

    /* Another device and another block size, live. */
    AudioDevice dev[4];
    AudioOutputStatus st;
#ifdef MIXER_TEST_WINMM
    static const char second[] = "{0.0}.{two} K\xC3\xB6pfe";
    CHECK(audio_output_devices(dev, 4) == 2 && !strcmp(dev[1].id, second) &&
          !strcmp(dev[1].name, "K\xC3\xB6pfe (#2)"));
    CHECK(g_open_id == WAVE_MAPPER);
    audio_output_set_device(second);
    CHECK(g_open_id == 1 && g_streams == 1);
    advance(4096);
    /* Pulled: its writes fail, and the system default takes over. */
    g_pulled = 1;
    for (int i = 0; i < 1000 && g_open_id == 1; i++) { nap(); audio_output_service(); }
    audio_output_status(&st);
    CHECK(g_open_id == WAVE_MAPPER && g_streams == 1 && st.open && st.fallback);
    advance(4096);
    g_pulled = 0;
    for (int i = 0; i < 1000 && g_open_id != 1; i++) { nap(); audio_output_service(); }
    audio_output_status(&st);
    CHECK(g_open_id == 1 && g_streams == 1 && !st.fallback);

    /* Eight hours of sleep, and the device needs 0.3 s more: the same stream. */
    unsigned changes = audio_output_changes();
    g_frozen = 1;
    Sleep(200);
    g_slept += 8 * 3600000u;
    for (int i = 0; i < 60; i++) { nap(); audio_output_service(); }
    CHECK(!be_lost());
    g_frozen = 0;
    f = advance(4096);
    CHECK(g_cap_frames >= f + 4096 && audio_output_changes() == changes);
    /* A device that really stops is still noticed. */
    g_frozen = 1;
    for (int i = 0; i < 2000 && !be_lost(); i++) nap();
    CHECK(be_lost());
    g_frozen = 0;
    for (int i = 0; i < 200 && be_lost(); i++) { nap(); audio_output_service(); }
    CHECK(g_audio_ready && !be_lost());
#else
    /* The dummy driver has one device and plays one stream at a time. */
    int n = audio_output_devices(dev, 4);
    CHECKF(n == 1 && dev[0].name[0], "%d devices", n);
    audio_output_set_device(dev[0].id);
    audio_output_status(&st);
    CHECK(st.open && !st.fallback && !strcmp(st.device, dev[0].name));
    CHECK(!strcmp(st.backend, "sdl2 (dummy)"));
    audio_output_set_device("not a device");
    audio_output_status(&st);
    CHECK(st.open && st.fallback && !st.device[0]);
    CHECK(!be_lost());
#endif
    f = advance(4096);
    CHECK(g_cap_frames >= f + 4096);
    for (int k = 0; k < AUDIO_LATENCY_COUNT; k++) {
        audio_output_set_latency(k);
        audio_output_status(&st);
        CHECK(st.open && st.frames == g_be_size[k].frames);
        f = advance(8192);
        CHECKF(g_cap_frames >= f + 8192, "latency %d plays", k);
#ifdef MIXER_TEST_WINMM
        /* All buffers but the ones being refilled are waiting; small ones, so
         * that a short note is not lost between two. */
        static const int queued[] = { 4, 4, 8, 16 };
        int most = 0;
        for (int i = 0; i < 20; i++) {
            int q = 0;
            for (int j = 0; j < AUDIO_NBUF; j++) q += g_busy[j];
            if (q > most) most = q;
            nap();
        }
        CHECKF(most == queued[k] && st.frames <= 512, "latency %d queues %d", k, most);
#endif
    }

    audio_shutdown();
    CHECK(!g_audio_ready);
    f = g_cap_frames;
    for (int i = 0; i < 10; i++) nap();
    CHECK(g_cap_frames == f);
#ifdef MIXER_TEST_SDL
    /* Nothing to play on at the start: it keeps looking, without waiting. */
    g_main_thread = SDL_ThreadID();
    g_no_device = 1;
    audio_output_set_device("");
    audio_init();
    CHECK(!g_audio_ready);
    unsigned slowest = 0, attempts = 0;
    for (int i = 0; i < 500; i++) {
        unsigned t0 = be_ms();
        int was = g_out.opening;
        audio_output_service();
        attempts += g_out.opening && !was;
        if (be_ms() - t0 > slowest) slowest = be_ms() - t0;
        nap();
    }
    CHECKF(attempts >= 1 && slowest < 100, "%u attempts, %u ms", attempts, slowest);
    g_no_device = 0;
    g_cap_frames = 0;
    for (int i = 0; i < 2400 && !g_audio_ready; i++) { nap(); audio_output_service(); }
    CHECK(g_audio_ready);
    f = advance(4096);
    CHECK(g_cap_frames >= f + 4096);
    audio_shutdown();
    return ht_finish("mixer_sdl_dummy");
#else
    return ht_finish("mixer_winmm_fake");
#endif
}
#endif