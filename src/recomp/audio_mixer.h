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

/* Master volume in percent, for shortcuts.  Step returns the new volume.
 * Neither saves the setting. */
int  audio_get_master_volume(void);
int  audio_step_master_volume(int delta_percent);

/* Play a 440 Hz tone for about a second through the master controls.  Returns
 * 0 if no audio device is open. */
int  audio_play_test_tone(void);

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