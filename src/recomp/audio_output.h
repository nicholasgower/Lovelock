/*
 * audio_output.h - which sound device plays the mix, and how much of it is
 * buffered (docs/AUDIO.md section 9).  Implemented in audio.c.
 *
 * Only the output stream is closed and opened here.  Synthesizers, mixer,
 * volume and mute are left alone, so held notes go on after a switch; that is
 * why nothing here calls audio_init().  All functions are for the main thread.
 */
#ifndef LOVELOCK_AUDIO_OUTPUT_H
#define LOVELOCK_AUDIO_OUTPUT_H

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_DEVICE_NAME_MAX 192
#define AUDIO_DEVICE_ID_MAX   400
#define AUDIO_DEVICES_MAX     64

typedef struct AudioDevice {
    /* What the audio_device setting stores.  Windows: "{endpoint id} name", of
     * which only the id counts, so two equal devices stay apart.  SDL: the
     * name. */
    char id[AUDIO_DEVICE_ID_MAX];
    char name[AUDIO_DEVICE_NAME_MAX];       /* UTF-8, unique in the list */
} AudioDevice;

/* How much of the mix is queued ahead.  Same order as the choices of the
 * audio_latency setting.  Windows queues more blocks of 512 frames; SDL can only
 * ask for a larger block. */
typedef enum AudioLatency {
    AUDIO_LATENCY_LOW = 0,      /* 256 frames, 4 blocks */
    AUDIO_LATENCY_NORMAL,       /* 512 x 4, the default */
    AUDIO_LATENCY_HIGH,         /* 1024, or 512 x 8 */
    AUDIO_LATENCY_VERY_HIGH,    /* 2048, or 512 x 16 */
    AUDIO_LATENCY_COUNT
} AudioLatency;

typedef struct AudioOutputStatus {
    int enabled;                /* 0 = this run uses no sound device */
    int open;
    int fallback;               /* the chosen device is not the one playing */
    char backend[48];           /* "winmm", "sdl2 (pulseaudio)", "silent" */
    char device[AUDIO_DEVICE_NAME_MAX];     /* "" = the system default */
    unsigned rate, frames, buffers;         /* buffers 0 = the driver's choice */
} AudioOutputStatus;

/* Text is a device id, a device name, or "" or "default" for the system
 * default.  Before audio_init() this only sets what it will open; later it
 * switches at once.  A device that is missing is remembered: the default plays
 * until the device is there. */
void audio_output_set_device(const char *text);
void audio_output_set_latency(int latency);

/* Look for devices.  Returns how many were stored, or -1 if this run or driver
 * cannot list them. */
int  audio_output_devices(AudioDevice *out, int max);
/* Which of these devices text (as above) means, or -1.  SDL calls a device that
 * is plugged in again "X (2)", so if no name is equal, the only one that is
 * equal without such a number counts. */
int  audio_output_find(const AudioDevice *list, int n, const char *text);
/* Length of the endpoint id a saved text starts with, or 0. */
static inline size_t audio_output_id_len(const char *text)
{
    const char *end = text[0] == '{' ? strchr(text, ' ') : NULL;
    return end ? (size_t)(end - text) : text[0] == '{' ? strlen(text) : 0;
}

/* Length of a name without the " (2)" that SDL adds to the second device of a
 * name.  It also does so when the same device is plugged in again. */
static inline size_t audio_output_base_len(const char *name)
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

/* The name in a saved text, for showing it. */
static inline const char *audio_output_text_name(const char *text)
{
    size_t n = audio_output_id_len(text);
    return n && text[n] ? text + n + 1 : text;
}

void audio_output_status(AudioOutputStatus *out);
/* Goes up whenever the status changes. */
unsigned audio_output_changes(void);

/* The chosen device if it is the one playing, as a text that stays the same when
 * it is plugged in again; "" = the system default, or nothing open. */
const char *audio_output_current(void);
/* Called with that whenever a stream opens, before it plays. */
void audio_output_on_open(void (*fn)(const char *device));

/* Call often.  Notices a lost device, goes back to the chosen one when it
 * returns, and keeps the synthesizers in step while nothing is open. */
void audio_output_service(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_AUDIO_OUTPUT_H */
