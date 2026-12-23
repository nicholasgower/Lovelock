/* host_theme.h - which colors and text size the overlays use (issue #59).
 *
 * The settings ui_contrast and ui_text_size choose; "auto" follows the system.
 * Only Windows tells: a contrast theme, or a text size of 150% or more in
 * Settings > Accessibility.  Elsewhere "auto" is the normal look.
 */
#ifndef LOVELOCK_HOST_THEME_H
#define LOVELOCK_HOST_THEME_H

#include "host_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* In the order of the choices of both settings. */
typedef enum HostLook {
    HOST_LOOK_AUTO = 0,
    HOST_LOOK_NORMAL,
    HOST_LOOK_STRONG            /* high contrast, or large text */
} HostLook;

#define HOST_SYSTEM_CONTRAST 1u
#define HOST_SYSTEM_LARGE    2u

/* What the player set in the system.  Headless runs see nothing, so tests do not
 * depend on the computer; SIMEARTH_SYSTEM_LOOK (words "contrast" and "large")
 * replaces the answer. */
unsigned host_theme_system(void);

const HwTheme *host_theme_for(HostLook contrast, HostLook text_size,
                              unsigned system);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_THEME_H */
