/*
 * device_volumes.h - the volume of each output device, as one prefs value
 * (docs/AUDIO.md section 10).
 *
 *   80 {0.0.0.00000000}.{2c1d...} | 45 USB Headset
 *
 * A device is a saved text as in audio_output.h; of one with an endpoint id only
 * the id is kept.  Pure text, so nothing here can fail halfway.
 */
#ifndef LOVELOCK_DEVICE_VOLUMES_H
#define LOVELOCK_DEVICE_VOLUMES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* With its key it stays below the 900 bytes that host_prefs_update_file()
 * accepts.  The devices changed longest ago go first. */
#define DEVICE_VOLUMES_MAX 880

/* 1 and the volume in percent if one is remembered.  For a name that is not
 * there, the only one that is equal without SDL's " (2)" counts. */
int device_volumes_get(const char *text, const char *device, int *percent);

/* text with this device set, in out.  Damaged entries are dropped.  Returns 0,
 * with out empty, if the device alone does not fit. */
int device_volumes_set(const char *text, const char *device, int percent,
                       char *out, size_t outsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_DEVICE_VOLUMES_H */
