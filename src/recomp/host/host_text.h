/*
 * host_text.h - lookup point for user-visible host UI strings.
 *
 * Every string an overlay shows goes through host_text() with a stable dotted
 * key.  Today it returns the English text unchanged; localization (issue #75)
 * replaces the lookup without touching the pages.
 */
#ifndef LOVELOCK_HOST_TEXT_H
#define LOVELOCK_HOST_TEXT_H

#include "host_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UTF-8.  The result stays valid for the life of the process when english is
 * a string literal.  Never pass user data as either argument. */
const char *host_text(const char *key, const char *english);

/* Inline message for f->note; "" when there is nothing to report. */
const char *host_text_field_note(const HwTextField *f);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_TEXT_H */
