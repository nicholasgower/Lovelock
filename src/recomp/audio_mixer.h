/*
 * audio_mixer.h - host mixer controls, meters and test tone (docs/AUDIO.md
 * section 7).  Implemented in audio.c.
 *
 * The setters may be called from the main thread at any time.  The audio
 * thread picks a change up at its next block and fades to it over 10 ms.  The
 * defaults leave every sample unchanged.
 */
#ifndef LOVELOCK_AUDIO_MIXER_H
#define LOVELOCK_AUDIO_MIXER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One per synthesizer, not per music/effects: the game mixes those itself and
 * uses one synthesizer at a time. */
typedef enum AudioSource {
    AUDIO_SRC_SPEAKER = 0,
    AUDIO_SRC_OPL2,
    AUDIO_SRC_AY,
    AUDIO_SRC_TANDY,
    AUDIO_SRC_COUNT
} AudioSource;

#define AUDIO_GAIN_MAX 200      /* percent */

/* Out-of-range values are clamped. */
void audio_set_source_gain(AudioSource src, int percent);   /* 0..200, default 100 */
int  audio_get_source_gain(AudioSource src);
void audio_set_balance(int balance);    /* -100 left .. 0 centre .. 100 right */
int  audio_get_balance(void);
void audio_set_mono(int on);            /* same signal on both sides; ignores balance */
int  audio_get_mono(void);
void audio_set_limiter(int on);         /* hold peaks at -1 dBFS */
int  audio_get_limiter(void);

/* Optional low-pass filter on the PC speaker sound, before its gain (docs/
 * AUDIO.md section 8).  AUTHENTIC leaves every sample unchanged. */
typedef enum AudioSpeakerTone {
    AUDIO_SPEAKER_AUTHENTIC = 0,
    AUDIO_SPEAKER_SOFTENED,         /* one-pole low-pass at 2 kHz */
    AUDIO_SPEAKER_LOWPASS,          /* two-pole low-pass at the cutoff */
    AUDIO_SPEAKER_TONE_COUNT
} AudioSpeakerTone;
#define AUDIO_CUTOFF_MIN     500    /* Hz */
#define AUDIO_CUTOFF_MAX     8000
#define AUDIO_CUTOFF_DEFAULT 2000
void audio_set_speaker_tone(int tone);
int  audio_get_speaker_tone(void);
void audio_set_speaker_cutoff(int hz);  /* where LOWPASS is down 3 dB */
int  audio_get_speaker_cutoff(void);

/* Master volume in percent.  Shortcuts change it with host_ui_step_setting(). */
int  audio_get_master_volume(void);

/* Why the output is silent.  It is silent while any source is set, and each
 * source is set and cleared only by its owner, so they can overlap in any order.
 * audio_set_master_mute() and audio_get_master_mute() (runtime16.h) are the
 * USER source, the only one that is saved and shown as the Mute setting.
 * Main thread only. */
#define AUDIO_MUTE_USER      1u
#define AUDIO_MUTE_FOCUS     2u     /* mute-focus: the window is not active */
#define AUDIO_MUTE_MINIMIZED 4u     /* mute_minimized: the window is minimized */
void audio_set_mute_source(unsigned source, int on);
unsigned audio_mute_sources(void);  /* 0 = not muted */

/* Play a 440 Hz tone for about a second through the master controls.  Returns
 * 0 if no audio device is open. */
int  audio_play_test_tone(void);
/* The same with a square wave that also goes through the speaker tone and
 * speaker gain, in any sound mode. */
int  audio_play_speaker_tone(void);

/* Peak levels are 0..32767 (sources can exceed that before the master stage)
 * and fall back over about 0.3 s. */
typedef struct AudioMeters {
    int source[AUDIO_SRC_COUNT];    /* after source gain */
    int left, right;                /* what the device receives */
    int limiter_percent;            /* gain the limiter applies; 100 = idle */
    unsigned clipped;               /* samples clipped since start */
} AudioMeters;
void audio_get_meters(AudioMeters *out);

/* Offline tests: like audio_offline_render(), after the stereo stage.
 * lr holds frames * 2 samples. */
void audio_offline_render_stereo(int16_t *lr, unsigned frames);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_AUDIO_MIXER_H */