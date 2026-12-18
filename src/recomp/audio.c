/*
 * audio.c - minimal PC-speaker synthesizer for SimEarth's internal speaker
 * sound mode, plus port-level models for the other sound modes.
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
 * Those ports are accepted here with just enough register/status state for the
 * lifted driver's hardware probes to succeed.  They do not synthesize audio
 * yet (only Sound Mode I has an output backend).
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static volatile int g_speaker_on;
static volatile unsigned g_speaker_freq = 291;
static int g_audio_ready;
static int g_audio_backend_ok;   /* backend opened; kept after shutdown for reporting */

/* ---- sound-card port models (silent stubs) ---------------------------- */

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
static int g_covox_active = -1;
static unsigned long g_covox_writes, g_covox_reads;

/* Tandy SN76489 write port.  The driver uses both out 0xC0,al and 16-bit
 * out 0xC0,ax (which the runtime splits into port 0xC0 = AL then 0xC1 = AH);
 * both bytes belong to the PSG's latch/data stream. */
static uint8_t g_tandy_last;
static unsigned long g_tandy_writes;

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
            g_covox_regs[idx][g_covox_addr[idx] & 0x0F] = val;
        }
        return 1;
    }
    if (port == 0xC0 || port == 0xC1) {
        g_tandy_writes++;
        g_tandy_last = val;
        return 1;
    }
    return 0;
}

#define AUDIO_SR        44100u
#define AUDIO_NSAMP     512u
#define AUDIO_AMPLITUDE 4500

static double g_phase;

void audio_set_speaker(int on, unsigned freq)
{
    if (freq < 20u) freq = 20u;
    if (freq > 16000u) freq = 16000u;
    g_speaker_on = on ? 1 : 0;
    g_speaker_freq = freq;
}

static void audio_fill(int16_t *buf, unsigned nsamp)
{
    int on = g_speaker_on;
    unsigned freq = g_speaker_freq;
    double step = (double)freq / (double)AUDIO_SR;
    for (unsigned i = 0; i < nsamp; i++) {
        int sample = 0;
        if (on) {
            sample = (g_phase < 0.5) ? AUDIO_AMPLITUDE : -AUDIO_AMPLITUDE;
            g_phase += step;
            if (g_phase >= 1.0) g_phase -= 1.0;
        } else {
            g_phase = 0.0;
        }
        buf[i] = (int16_t)sample;
    }
}

#ifdef _WIN32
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
void audio_init(void) { }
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
    }
}
