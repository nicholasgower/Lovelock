# Guide (issues #22, #24 and #58)

Help for a first planet: a checklist of things to try, goals for a Random World, and
cards that say what the game's windows are for.  All are listed under F9, **Guide**,
and can show in a small panel while you play.  The guide only reads the game: it
blocks no input and changes no rule, timing, random number or save.

| Setting (Ctrl+F9 > Enhancements) | Command line | Environment | Prefs | Default |
|---|---|---|---|---|
| First planet checklist | `--checklist` / `--no-checklist` | `SIMEARTH_CHECKLIST` | `checklist` | off |
| Explain new windows | `--screen-cards` / `--no-screen-cards` | `SIMEARTH_SCREEN_CARDS` | `screen_cards` | off |
| Guided goals | `--goals` / `--no-goals` | `SIMEARTH_GOALS` | `goals` | off |

## The checklist

Steps may be done in any order.  A finished step stays ticked, also after a restart
and on other planets.

| Step | Ticked when | Read from |
|---|---|---|
| Start a planet | a planet is running | `guest_state_read()`, `planet_loaded` |
| Change the speed of time | the speed differs from the one this planet had, or the player pauses it | `speed_mode`; `guest_speed_pause_held(GUEST_PAUSE_USER)` |
| Open a graph or report | window 14 to 17, 19 or 21 opens | `ui_window_stack` ([GUEST_UI.md](GUEST_UI.md)) |
| Change the land | a tool of the Edit window changes the map | `world_dirty_flag` (`138E`) going from 0 to 1 |
| Save your planet | a save by the player has finished | `save_service_player_saves()` |

- A new or loaded planet brings its own speed, windows and flags.  They count as the
  starting point, not as something the player did.
- Lovelock's own pauses (an open page, lost focus, a minimized window) do not count.
- Quick-saves count as saves.  Automatic copies do not.
- `138E` is set only by the map tools in overlay 26 ([SAVE_SERVICE.md](SAVE_SERVICE.md)).
  It stays set until the planet is saved, so if the checklist is turned on after an
  edit, the next edit counts only after a save.
- There is no step for map layers: the game's layer setting has not been shown to
  change only when the player changes it.

**Hide** (or **Close** at the end) turns the setting off.  **Guide** can show it again
or clear the ticks.  If the setting is fixed by the command line or the environment,
Hide works until Lovelock is closed.

Ticks are kept in the hidden prefs key `guide_seen`, a list of ids such as
`step.speed`.  Ids that this version does not know are kept.

## The goals

Three goals for a Random World, in this order.  Start one with the game's own **File >
New Planet**; Lovelock sets nothing up and gives no reward in the game.

| Goal | Id | Reached when | Read from |
|---|---|---|---|
| Fill the planet with life | `goal.random.life` | BioMass is at least 1,000 | `biomass_counter` (chunk 56) |
| Reach the Evolution time scale | `goal.random.evolution` | the time scale is Evolution or later | `scenario_selector_word` (chunk 23) |
| Grow a civilization | `goal.random.civilization` | Population is at least 10, in the Civilized or Technology time scale | `population_counter` (chunk 54) |

- The values are those the game shows in its Report and saves with a planet.  They are
  read between simulation steps, and nothing is written.
- **Hint** explains the next goal.  **Hide** or **Close** turns the setting off.  **Start
  the goals again** on the Guide page clears the ticks.
- A reached goal stays ticked, also if the value falls again.  A new Random World without
  any life starts the goals again, unless all three have been reached.
- A loaded Random World goes on from its values; one that is far enough reaches several
  goals at once.  Other planets have no goals, and the panel stays away there.
- The goals go before the checklist in the panel.  Its steps are still ticked.

**Can they be reached?**  Yes, by letting time run at Uncapped speed.  The game starts
each session with the same random state; the runs below changed it to get other worlds.

| Goal | Worlds that got there, of 9 | Age in million years |
|---|---|---|
| Life | 9 | 2,137 to 3,292 |
| Evolution | 9 | 3,322 to 4,582 |
| Civilization | 6 | 4,452 to 5,975 |

The other three were still in the Evolution or Civilized time scale when their run
ended.  "LIFE HAS FORMED" comes much earlier than the first goal: BioMass stays 0 for
hundreds of millions of years after it.  First cities often die out with a Population
of 1 or 2, so the last goal asks for 10.

## The window cards

With **Explain new windows** on, a card comes up the first time one of these windows
is in front.  The window ids are those of [GUEST_UI.md](GUEST_UI.md).

| Card | Id | Windows |
|---|---|---|
| Edit | `card.edit` | 0 |
| Models | `card.models` | 13 (all four panels) |
| Graphs | `card.graphs` | 14 to 16 |
| Technology | `card.technology` | 17 |
| History | `card.history` | 19 |
| Report | `card.report` | 21 |
| Globe | `card.globe` | 9 |

- A card counts as seen as soon as it comes up, and is not shown again.  **Got it**,
  or leaving the window, takes it away.  **No more cards** turns the setting off.
- While the game shows a menu or a modal window, no card comes up and none goes.
- On the Guide page, Enter on a card shows it at once, also with the setting off.
  **Explain every window again** makes each come up once more.
- Read from `ui_window_stack` with `guest_windows_front()`, between simulation steps.
- The Gaia, Tutorial, Help and Glossary windows have no card.

## The panel

- Keys go to the game, and so do clicks outside the panel.  A click on it does not
  reach the game below.
- **Move** puts it in the next corner.  The corner is not remembered.
- It is hidden while the game shows a menu or a modal window.  The game's message
  boxes are not windows and cannot be recognized, so the panel may cover part of
  one; move it, or answer the box with the keyboard.
- A card goes before the goals and the checklist, which come back after it.
- In a low picture the explanation is left out first, then the last lines.

## For other features

| To | Use |
|---|---|
| Show something in the panel | `guide_panel_add()` in `src/recomp/host/guide_panel.h`; the last one added that has something to show gets it |
| Add a section to the Guide page | `guide_page_add()` in `page_guide.h` |
| Remember that something was done or read | `guide_seen_set()` in `guide_seen.h`; ids are permanent |
| Know which game windows are open | `guest_windows.h` |

The glue is under "guide" in `src/main.c`.  All text goes through `host_text()`, with
keys under `guide.`, `checklist.`, `goals.` and `cards.`.

## Tests

- `tools/host_tests/guide_test.c`: saved progress, window reading, every step and what
  must not tick it, the panel at 6 sizes in all corners, the page by keyboard and mouse;
  every card and goal from made-up guest memory, and whole at the sizes of all
  display modes.
- Playtest `first_planet`: does each step in the real game, closes the panel, and
  compares the game's picture with a run without the checklist.
- Playtest `screen_cards`: opens each window, then does the same again with the saved
  settings and with cards off.
- Playtest `goals`: plays a Random World until all three goals are reached, and compares
  its save, data segment and picture with a run without goals.
