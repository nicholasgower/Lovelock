/*
 * guide_goals.h - guided goals for a Random World (issue #58).
 *
 * It only watches.  Every goal is a documented value of the game itself, seen
 * between simulation steps; docs/GUIDE.md says which.  Shown in the guide panel.
 */
#ifndef LOVELOCK_GUIDE_GOALS_H
#define LOVELOCK_GUIDE_GOALS_H

#include "guest_state.h"
#include "page_guide.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GuideGoal {
    GUIDE_GOAL_LIFE = 0,
    GUIDE_GOAL_EVOLUTION,
    GUIDE_GOAL_CIVILIZATION,
    GUIDE_GOALS
} GuideGoal;

#define GUIDE_GOAL_SCENARIO 4       /* scenario_id of Random World */
#define GUIDE_GOAL_BIOMASS 1000     /* it stays 0 for long after life has formed */
#define GUIDE_GOAL_POPULATION 10    /* the first cities often die out below this */

typedef struct GoalSample {
    GuestState state;
    int32_t biomass;                /* biomass_counter */
    int32_t population;             /* population_counter */
} GoalSample;

void guide_goals_read(const uint8_t *mem, size_t mem_size, GoalSample *out);

/* show: the player wants the goals on (1) or off (0).  Change the setting, which
 * then calls guide_goals_show().  Needs the panel and the page. */
int guide_goals_init(void (*show)(int on));
void guide_goals_show(int on);
int guide_goals_shown(void);
/* Look at the game.  Returns the goals reached by this look, as bits. */
unsigned guide_goals_watch(const GoalSample *now);
int guide_goals_done(GuideGoal goal);
const char *guide_goals_id(GuideGoal goal);     /* "goal.random.life" */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUIDE_GOALS_H */
