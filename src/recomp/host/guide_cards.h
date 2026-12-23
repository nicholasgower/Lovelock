/*
 * guide_cards.h - a card that explains a game window the first time it is in
 * front (issue #24).  Shown in the guide panel; docs/GUIDE.md has the details.
 */
#ifndef LOVELOCK_GUIDE_CARDS_H
#define LOVELOCK_GUIDE_CARDS_H

#include "page_guide.h"

#ifdef __cplusplus
extern "C" {
#endif

/* show: the player wants cards on (1) or off (0).  Change the setting, which
 * then calls guide_cards_show().  replay: a card was chosen on the Guide page;
 * close the pages so that it can be read.  Call after guide_checklist_init()
 * so that a card goes before the checklist. */
int guide_cards_init(void (*show)(int on), void (*replay)(void));
void guide_cards_show(int on);
int guide_cards_shown(void);

/* front: guest_windows_front(), or -1 without a planet.  dialog:
 * guest_windows_dialog(); while it is set nothing changes.  Returns the id of a
 * card that has just come up, such as "card.globe", or NULL. */
const char *guide_cards_watch(int front, int dialog);

int guide_cards_count(void);
const char *guide_cards_id(int card);
int guide_cards_of_window(int window);          /* -1 if it has none */
int guide_cards_current(void);                  /* in the panel now, or -1 */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUIDE_CARDS_H */
