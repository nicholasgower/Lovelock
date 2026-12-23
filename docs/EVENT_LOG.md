# Event log (issue #55)

Lovelock keeps a list of what the game tells the player, with the date on the
planet's own clock.  Open it with F9, **Event log**.  It only reads
the game: the log changes no rule, timing, random number or save.

| Setting (Ctrl+F9 > Enhancements) | Command line | Environment | Prefs | Default |
|---|---|---|---|---|
| Event log | `--event-log` / `--no-event-log` | `SIMEARTH_EVENT_LOG` | `event_log` | on |
| Show new events | `--event-toast` / `--no-event-toast` | `SIMEARTH_EVENT_TOAST` | `event_toast` | off |

**Show new events** also shows each new story, alert or war for 4 seconds in the
status line at the edge of the picture.  Map events are left out, because there are
too many.  Nothing is shown while a Lovelock page is open.
An event waits until another message, such as a save error, has had its time; if
several wait, only the newest is shown.  With
[reduced motion](QOL.md#reduced-motion) new ones are at least 30 seconds apart.

The log works when **Options > Messages** is off.

## The page

| Input | Action |
|---|---|
| Up/Down, Home/End, PageUp/PageDown, wheel, or a click | choose an entry |
| Left/Right, or a click on a tab | show all, stories, alerts, wars or map events |
| Delete, or **Dismiss** | take the entry off the list |
| **Dismiss all** | empty the list |
| **Newest first** / **Oldest first** | change the order |
| Tab, Enter | move to a button or a long text, use it |
| Esc | back to the menu; F9 returns to the game |

Dismissing only changes this list, never the planet.  The page keeps up with the
game while it is open.

## What is listed

Each notice was raised in real headless games and compared with the game's clock.
The words are the game's own, read from its memory.

| Tab | Notices | Read at |
|---|---|---|
| Story | The Dawn of Gaia; Life has formed; the Evolution, Civilization and Technology time scales; The Exodus; Mars and Venus is terraformed; The End | `story_page_show` |
| Story | a class of life has evolved, or is now sentient | `notice_picture_box` |
| Story | Technology Advances | `technology_advance_box` |
| Story | oceans form or boil off; multicellular life is extinct; civilization has collapsed or fallen back to the Dark Ages; the exodus is complete | `notice_text_box` |
| Alerts | numbers 2 to 4 and 11 to 22: meteor storm, overheating, extinctions, nuclear winter, fuels, sea level, detonations, plague, warfare, slow science, life quality, births, pollution | `advisor_notice_show` |
| Wars | World War and Nuclear War begin and end | the flags `3B2D:EC6C` and `3B2D:EC6B`, at each `sim_step` |
| Map | Hurricane, Meteor, Volcano, Atomic Bomb, Forest Fire and Earthquake | `map_event_start`, if the cell is free |

Not listed, because they could not be confirmed or would mislead:

- alert 1, numerous hurricanes, which never came up in a test game;
- a class of life the player has eliminated;
- tidal waves, because some start without `map_event_start`;
- battles, plagues, oil spills, pollution and the other map event types, which go
  on in many cells at once (alerts cover most of them);
- "not enough energy" and other answers to what the player does;
- the message line, which also shows tool help and "Game Paused".

## Rules

- **Repeats.**  The game raises an alert again every 8 or 16 steps for as long as
  its cause lasts.  Alerts, map events and the boiling ocean are one entry with a
  count and the first and last date.  After 32 steps without it, the next one is a
  new entry.  Every other notice is an entry of its own.
- **Dates** are absolute, also with **Speed > Relative Date**.  The page that opens a
  planet appears before the planet has a date; its entry gets the date of the first
  step.
- **Planets.**  Loading or starting a planet begins a new section.  A war that was
  already on when the planet was loaded is not news.
- **The End.**  The game shows this page again whenever it draws the clock of the
  planet that has ended.  Only the first is listed.
- **Map events** are listed only while a planet is running, not after The End.
- **Wars.**  The game shows a box only when enough people are affected, so the log
  watches the flags instead.
- **Size.**  256 entries, in memory only.  When it is full, the oldest entry of the
  most common kind goes, so that forest fires do not push out the history of life.
  Nothing is written to disk, and closing Lovelock clears the list.

## For other features

`src/recomp/host/event_log.h` is the interface.  To follow the log, keep the last
serial number you have seen and, from the UI poll, read what `event_log_next()`
returns after it.  `event_log_text()` gives the words to show or speak.  There are no
callbacks, because entries are added in the middle of guest code.  Open the page with
`host_pages_open(pages, HOST_PAGE_EVENTS)`.

| File | Role |
|---|---|
| `src/recomp/host/guest_notice.c` | decodes a notice from the guest's arguments and memory |
| `src/recomp/host/event_log.c` | the list |
| `src/recomp/host/page_events.c` | the page |
| `src/recomp/runtime16.c`, `notice_enter` | the hooks |

The hooked functions are in `g_observed_fns`, not `g_hooked_fns`.  A function in
`g_hooked_fns` also polls for interrupts on every entry, which would move the game's
timing; an observed one runs exactly as without a hook.

## Tests

- `tools/host_tests/events_test.c`: decoding from made-up memory, every known and
  unknown number, repeats, the 32 steps, planets, a full list, and the page by
  keyboard and mouse at four sizes.
- `test_event_hooks` in `tools/runtime_selftest.c`: the hooks through
  `recomp_enter_site()`, with registers and memory unchanged.
- `tools/playtest.py --only event_log`: a random planet at Uncapped from its first
  day, and an edited Earth at Turbo.  Every story entry is matched with the notice
  window the game showed.  Then an edited Earth with a nuclear war at Ultra Fast,
  once with and once without the log: the saved planet, the game's data and the
  picture must be the same.  Last, the page and a second planet.
