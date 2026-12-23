/*
 * guide_checklist.h - the checklist for a first planet (issue #22).
 *
 * It only watches.  Every step is a change in documented game state, seen
 * between simulation steps; docs/GUIDE.md says what each one reads.
 */
#ifndef LOVELOCK_GUIDE_CHECKLIST_H
#define LOVELOCK_GUIDE_CHECKLIST_H

#include "guest_state.h"
#include "page_guide.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GuideStep {
    GUIDE_STEP_PLANET = 0,
    GUIDE_STEP_SPEED,
    GUIDE_STEP_GRAPH,
    GUIDE_STEP_LAND,
    GUIDE_STEP_SAVE,
    GUIDE_STEPS
} GuideStep;

/* What the steps are judged by, all read at one moment. */
typedef struct GuideSample {
    GuestState state;
    uint64_t windows;           /* guest_windows_open() */
    int edited;                 /* world_dirty_flag */
    int user_pause;             /* the player's own pause is held */
    unsigned saves;             /* save_service_player_saves() */
} GuideSample;

/* The part that comes from guest memory; the caller adds the last two. */
void guide_sample_read(const uint8_t *mem, size_t mem_size, GuideSample *out);

/* show: the player wants the checklist on (1) or off (0).  Change the setting,
 * which then calls guide_checklist_show().  Needs the panel and the page. */
int guide_checklist_init(void (*show)(int on));
void guide_checklist_show(int on);
int guide_checklist_shown(void);
/* Look at the game.  Returns the steps finished by this look, as bits. */
unsigned guide_checklist_watch(const GuideSample *now);
int guide_checklist_done(GuideStep step);
const char *guide_checklist_id(GuideStep step);     /* "step.speed" */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUIDE_CHECKLIST_H */
