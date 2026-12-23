# Autosaves (issue #30)

Lovelock can save the planet by itself while you play.  This is off by default.
Turn on **Autosave** on the Saves tab of the settings (Ctrl+F9).

| Setting | Command line | Environment | Prefs | Default |
|---|---|---|---|---|
| Autosave | `--autosave` / `--no-autosave` | `SIMEARTH_AUTOSAVE` | `autosave` | off |
| every minutes | `--autosave-minutes 0..120` | `SIMEARTH_AUTOSAVE_MINUTES` | `autosave_minutes` | 10; 0 = not by time |
| every years | `--autosave-years off\|10\|100\|1000\|10k\|100k\|1m\|10m\|100m\|1b` | `SIMEARTH_AUTOSAVE_YEARS` | `autosave_years` | off |
| when quitting | `--autosave-quit` / `--no-autosave-quit` | `SIMEARTH_AUTOSAVE_QUIT` | `autosave_quit` | on |
| keep | `--autosave-slots 1..50` | `SIMEARTH_AUTOSAVE_SLOTS` | `autosave_slots` | 5 |

The last four only matter while Autosave is on.  All take effect at once.

## What happens

- Each autosave is a new file in `work/autosaves` in the data folder, such as
  `Mars_20260102-153000-123-001.pla`: the planet's name, then the date and time.
  It is never in the folder of your own saves.
- To go back, load the file with **File > Load**.  Then use **Save As** to give the
  planet a file of its own.
- When a new autosave is safely on disk, the oldest one with the same planet name is
  removed, so that as many as **keep** says are left.  Two planets with the same name
  share these places.  An autosave that you loaded and then saved over is yours: it is
  not counted and never removed.
- "Autosaved" appears for a moment.  If an autosave fails, a message says why, once,
  and the game goes on.  Older autosaves stay.
- Your own saves, the file name that Save Planet uses, and the question about unsaved
  progress stay as they were.  An autosave does not count as saving.

An autosave waits while a menu, a dialog, a message of the game or another save is
open, and happens when it is closed.  If you ask for a quick-save or quick-load
meanwhile, yours goes first.  Nothing is written if the planet has not changed since
the last save of any kind, for example while the game is paused.

**Every years** counts years on the planet.  Time passes at very different speeds
there, so autosaves by years or minutes are always at least a minute apart.

**When quitting** covers the game's own Quit, the close button and Restart, also if
you choose not to save.  The game's own Quit autosaves before it asks, so there is one
even if you then cancel.  There is none if you have just saved, if a dialog of the game
stays open for 1.5 seconds, or when the system ends the program, as when Windows
shuts down.

Autosaves are not available on the Wii U, where a file cannot be replaced safely.

## For developers

| File | Role |
|---|---|
| `src/recomp/host/autosave.c` | Settings, triggers, file names, messages |
| `src/recomp/host/save_archive.c` | Lists autosaves and backups, removes old autosaves |
| `src/recomp/host/save_service.c` | Runs the game's save writer at a safe point ([SAVE_SERVICE.md](SAVE_SERVICE.md)) |

- The game's writer makes every file, with `SAVE_KEEP_UNSAVED | SAVE_NO_BACKUP`.  The
  bytes go through `save_txn`, so an interrupted autosave leaves only a temporary file.
- `save_service_on_quit()` runs at the entry of `fn_0C629`, called from the event loop.
  The game calls its save writer from inside that same function, so the state is right
  for it.  `save_service_save_now()` is only for this place.
- `autosave_leave()` holds back the end of the program until the last autosave is done.

### Listing autosaves and backups

`save_archive.h` is the interface for other features, such as the save manager:

```c
SaveArchiveList list;
if (save_archive_list(SAVE_ARCHIVE_AUTOSAVE | SAVE_ARCHIVE_BACKUP, 1, &list)) {
    for (int i = 0; i < list.n; i++) {      /* newest first */
        const SaveArchiveItem *it = &list.items[i];
        /* it->kind, path, group, time_utc, size, errors, planet, meta */
    }
    save_archive_free(&list);
}
```

- Load one with `save_ui_load(it->path, label)`, which asks about unsaved progress.
- With `read_files` 0 only the folders are read, which is fast enough for a count.  With
  1 every file is opened too, so do not call it for every frame.
- Files that an online-only folder would have to download are listed but not read.
- Files with other names, such as a planet the player put there, are not listed and
  never removed.

Tests: `test_autosave` in `tools/host_tests/save_service_test.c` and the `autosaves`
playtest.
