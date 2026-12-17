/*
 * audio.c - minimal PC-speaker synthesizer for SimEarth's internal speaker
 * sound mode.
 *
 * The lifted game's sound driver programs PIT channel 2 (ports 0x42/0x43) and
 * the speaker gate (port 0x61); runtime16.c turns those register writes into
 * audio_set_speaker(on, frequency).  On Windows we stream a quiet square wave
 * through winmm waveOut (works for both the MSVC and MinGW/SDL2 builds).  On
 * other platforms this is a silent stub until an SDL/POSIX audio backend is
 * wired in.
 */
#include "runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static volatile int g_speaker_on;
static volatile unsigned g_speaker_freq = 291;
static int g_audio_ready;

void audio_set_speaker(int on, unsigned freq)
{
    if (freq < 20u) freq = 20u;
    if (freq > 16000u) freq = 16000u;
    g_speaker_on = on ? 1 : 0;
    g_speaker_freq = freq;
}

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>

#define AUDIO_SR        44100u
#define AUDIO_NSAMP     512u
#define AUDIO_NBUF      4
#define AUDIO_AMPLITUDE 4500

static HWAVEOUT g_wo;
static WAVEHDR g_wh[AUDIO_NBUF];
static int16_t g_abuf[AUDIO_NBUF][AUDIO_NSAMP];
static int g_busy[AUDIO_NBUF];
static volatile int g_quit;
static HANDLE g_thread;
static double g_phase;

static void audio_fill(int16_t *buf)
{
    int on = g_speaker_on;
    unsigned freq = g_speaker_freq;
    double step = (double)freq / (double)AUDIO_SR;
    for (unsigned i = 0; i < AUDIO_NSAMP; i++) {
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
            audio_fill(g_abuf[i]);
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
#else
void audio_init(void) { }
void audio_shutdown(void) { }
#endif

void audio_report(void)
{
    if (!trace_enabled()) return;
    fprintf(stderr, "[AUDIO] backend=%s speaker=%s freq=%u\n",
#ifdef _WIN32
            g_audio_ready ? "winmm" : "silent",
#else
            "silent",
#endif
            g_speaker_on ? "on" : "off", g_speaker_freq);
}
