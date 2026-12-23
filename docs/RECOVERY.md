# Recovery after a crash (issue #33)

If Lovelock crashes, is killed or loses power, it offers the autosaves and backups that
are newer than your last save.  **Offer recovery** on the Saves tab of the settings
turns this off.

| Setting | Command line | Environment | Prefs | Default |
|---|---|---|---|---|
| Offer recovery | `--save-recovery` / `--no-save-recovery` | `SIMEARTH_SAVE_RECOVERY` | `save_recovery` | on |

Most of the time the copy is an [autosave](AUTOSAVE.md), so turn Autosave on to have
something to recover.  Autosave is off by default.

## What you see

A page lists the copies, newest first: the planet, its date, whether it is an autosave
or a backup, and when it was made.  It comes

- after the [crash window](CRASH.md), when you have closed that, or
- before the game starts the next time, if Lovelock could not ask then.

The page has the contrast and text size of the settings and is read aloud if that is on.
The arrow keys mark a copy, Enter recovers it, and Tab goes on to the buttons.

| Choice | What happens |
|---|---|
| **Recover** | The game starts and loads the marked copy.  After a crash, Lovelock first starts again |
| **Not now**, Esc | Nothing.  You are not asked again about that crash, but the copies stay under [Saved planets](SAVE_MANAGER.md) |
| closing the window | Lovelock ends and asks again the next time |

If Lovelock starts with a planet, because you opened one or because of **Start with**
in the settings, it asks first.  **Recover** then loads the
copy instead of that planet.

Recovering writes no planet.  The copy, your own file and all backups stay as they are.
Use **Save Planet As** to give the planet a file.

The crash report in `work/crash_report.txt` and the crash window are the same with and
without recovery.  Nothing here needs a network.

## Which copies are offered

- An autosave or backup that was made after the last time you saved in that run, with
  the game's menu, a quick save or the question when leaving.
- So a backup is normally not offered: it is older than the save it was made for.  It is
  if that save was cut short.
- If the file you saved last is gone or damaged, all copies made in that run.
- Only copies the game can load.  The console says why others were left out
  (`[RECOVER] not offered ...`).  Copies that a sync program keeps only online are not
  offered, because reading them would download them.
- No backup that Restore made: you had replaced that file on purpose.

There is no page if nothing is left to offer.

## How Lovelock knows

While the game runs, `work/sessions` in the data folder has a small log that is open and
locked.  `save_session.h` describes it.  It gets a line for every copy and for every
save of yours, so the order counts and not the clock.

| End of a run | Log |
|---|---|
| Quit, closing the window, Restart, the end of a test run | removed |
| the system closes the window, as when you log off | removed |
| crash, kill, power cut | stays, and nobody holds the lock |

- **A second Lovelock** that is running holds the lock of its own log, so it is never
  taken for a crash.  Process numbers are not used, because they come back.
- Two that start at the same time do not both ask: the first one locks the old log.
- If the folder is on a drive that cannot lock files, there is no log and no offer.  The
  console says so.  The same goes for the Wii U.
- The log has the file names of the copies and the path of each file you saved, nothing
  else.  The empty `work/sessions` folder stays after a normal end.
- With **Offer recovery** off nothing is written or read.  Safe mode ignores the
  settings file, so there only the command line or the environment turns it off.
- Runs that cannot show a page, as with `SIMEARTH_HEADLESS` or a watchdog, leave old
  logs for the next start.

## For developers

| File in `src/recomp/host/` | Job |
|---|---|
| `save_session.c` | the log: writing it, and finding those of crashed runs |
| `save_recover.c` | which copies count, from `save_archive_list()` |
| `page_recover.c` | the page, shown by `preboot_run()` |

`main.c`, "recovery after a crash", connects them.  The copy is loaded with
`save_ui_load()` once the main screen is ready.  After a crash, a new process does it:
`SIMEARTH_RECOVER` gives it the kind and file name of the copy, which it looks up in the
list again.

Tests: `tools/host_tests/save_recover_test.c` and the `crash_recovery` playtest.
`SIMEARTH_UI_SCRIPT` has the step `crash:HOW`: `kill` ends the process at once, and
other words are those of `SIMEARTH_CRASH_TEST` ([CRASH.md](CRASH.md)).
