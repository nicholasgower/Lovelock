/*
 * host_text.h - every text Lovelock's own pages show (docs/LOCALIZATION.md).
 *
 * host_text("save.title", "Save the planet") returns the text in the player's
 * language, or the English text where there is no translation.  Use it for all
 * text a player reads, with a stable dotted key; both arguments must be string
 * literals.  Then run tools/host_text_catalog.py --update.
 *
 * Do not translate ids, keys of settings, paths, file names, logs, console output
 * or anything the game compares.  A reason that a page shows and a log line repeats
 * is translated in both.  Main thread only.
 */
#ifndef LOVELOCK_HOST_TEXT_H
#define LOVELOCK_HOST_TEXT_H

#include "host_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UTF-8.  The result stays valid for the life of the process, also after a
 * change of language, when english is a string literal.  Never pass user data as
 * either argument. */
const char *host_text(const char *key, const char *english);

/* "auto" (the system's language), "en" or the code of a catalog; else English.  Works at once:
 * the pages ask for their text each time they are drawn.  Lovelock does not call this
 * as long as the game itself is only in English (docs/LOCALIZATION.md, "Status"). */
void host_text_set_language(const char *setting);
const char *host_text_language(void);           /* code in use */

/* Use a catalog file for this run, whatever the language is.  Returns the number
 * of texts, or -1 if it cannot be read.  SIMEARTH_LANGUAGE_FILE does the same, so
 * translators can try their work without a build. */
int host_text_load(const char *path);

/* Code of the system's language, "en" if unknown.  Headless runs get "en", so
 * tests do not depend on the computer; SIMEARTH_SYSTEM_LANGUAGE replaces it. */
void host_text_system_language(char *out, size_t outsz);

/* Whether a translation has the same printf conversions, in the same order, and
 * the same {names}.  host_text() shows English instead of one that does not. */
int host_text_compatible(const char *english, const char *translation);

/* An English text shown since the last call because the language in use has no
 * translation, or NULL.  For tests. */
const char *host_text_missing(void);

/* Inline message for f->note; "" when there is nothing to report. */
const char *host_text_field_note(const HwTextField *f);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_TEXT_H */
