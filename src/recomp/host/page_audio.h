/*
 * page_audio.h - overlay page that lists the sound devices (issue #66).  It is
 * opened from the Output device row on the Audio tab and saves the choice
 * through that setting.
 */
#ifndef LOVELOCK_PAGE_AUDIO_H
#define LOVELOCK_PAGE_AUDIO_H

#include "../host_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 0, or -1 if the registry is full.  ui must outlive the page. */
int host_audio_page_register(HostUi *ui);
/* The output changed; read it again if the page is open. */
void host_audio_page_refresh(void);

enum { HOST_AUDIO_BUTTON_TONE = 0, HOST_AUDIO_BUTTON_RESCAN,
       HOST_AUDIO_BUTTON_BACK, HOST_AUDIO_BUTTONS };

/* Client px rects of the drawn controls, for tests.  Row 0 is the system
 * default.  Return 0 if not visible. */
int host_audio_page_row(int row, HwRect *out);
int host_audio_page_button(int button, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_AUDIO_H */
