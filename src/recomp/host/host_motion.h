/*
 * host_motion.h - does the player want less motion on screen? (issue #64)
 *
 * The setting reduce_motion is auto, on or off.  Auto asks the system.  Only
 * Lovelock's own pages and messages follow it, never the game.
 */
#ifndef LOVELOCK_HOST_MOTION_H
#define LOVELOCK_HOST_MOTION_H

#ifdef __cplusplus
extern "C" {
#endif

/* In the order of the names in host_settings.c. */
typedef enum HostMotion {
    HOST_MOTION_AUTO = 0,
    HOST_MOTION_REDUCE,
    HOST_MOTION_FULL
} HostMotion;

/* 1 if the system is set to show fewer animations: Windows' "Animation effects",
 * or the animation switch that KDE and GTK keep in files.  0 if it is not, or if it
 * cannot be found out: GNOME, macOS, Wii U.  A headless run gives 0, so tests do
 * not depend on the computer; SIMEARTH_UI_OS_MOTION=0 there stands for a system
 * without animations. */
int host_motion_system_reduced(void);

/* 1 to reduce motion with this setting. */
int host_motion_reduced(int setting);

/* 1 if a settings file of GTK or KDE turns animations off. */
int host_motion_file_reduced(const char *text);

#ifdef __cplusplus
}
#endif

#endif
