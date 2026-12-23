# Opening planets from outside the game

Issues #37 and #32.  A `.pla` file can be loaded without the File menu: drop it on the window,
start Lovelock with it, double-click it on the desktop, or pick it from Recent planets
in the F9 menu.  All of these end in the same guarded load.

## For players

| Way | Notes |
|---|---|
| Drop a file on the window | The first file counts.  Works on the title screen too |
| `Lovelock --open FILE`, or just `Lovelock FILE.pla` | If a Lovelock is already running, that one loads the file and the new one ends |
| Double-click in the desktop | Off until you turn it on: F9, Recent planets, **Open from desktop** |
| F9, Recent planets | The last 10 planets you saved or loaded, with their name, type and date |

- With unsaved progress Lovelock asks first.  Enter and Esc cancel.
- From the title screen the game asks its usual copy-protection question.
- Files in the original game folder are refused, as in the game's own Load Planet.
- If a file is missing, damaged or not a planet, a message says so and nothing else
  changes.  With `--open`, the game then starts as usual.
- Restart game does not open the file again.

| Setting (Saves tab) | Option | Variable | Prefs | Default |
|---|---|---|---|---|
| Open planet files | `--open-files` / `--no-open-files` | `SIMEARTH_OPEN_FILES` | `open_files` | on |
| Recent planets | `--recent-files` / `--no-recent-files` | `SIMEARTH_RECENT_FILES` | `recent_files` | on |
| Start with | `--start-with title\|last\|recent` | `SIMEARTH_START_WITH` | `start_with` | title |

Open planet files off refuses drops, `--open` and files from another start.  Recent
planets off adds nothing and shows an empty list; the saved list stays until you clear
it.  Both work at once.  Start with counts from the next start.

### Starting with a planet

- **title** starts as usual.
- **last** loads the planet you saved or loaded last.  If it is missing or damaged, a
  message says so, names Recent planets as the place to remove it, and the game starts
  as usual.  It does not go on to the next planet in the list.
- **recent** opens Recent planets over the title.  Enter loads one, Delete removes one,
  Esc leads to the title.  With an empty list the title comes at once.

The splash, Help and the copy-protection question come first in every case.  A file
given with `--open` wins.  Safe mode always starts with the title.

**Packaged releases:** `Lovelock.exe` in the download is the setup program.  It passes
`--open FILE` on when started with `--play`.  Open from desktop registers the built game
itself, so it does not need that.  Turn it on again after moving Lovelock.

## The list

`src/recomp/host/recents.c`.  A text file beside the prefs file (`host.recents.txt` for
`host.ini`), one path per line, newest first.  It is read again before each change, so
two running games do not lose each other's entries, and replaced in one step.

- Only the player's own saves and loads count.  Quick slots, autosaves and backups are
  skipped by folder (`save_dir_path()`).
- Nothing in the list is trusted.  `recents_check()` reads a file each time and returns
  its state, planet name, type and date.  The page checks one file per UI poll, so a
  slow network folder does not hold up the others.
- Safe mode, and scripted runs without a prefs file of their own, keep the list in
  memory only.

**For other pages** (save manager, start screen): `recents_count()`, `recents_path(i)`,
`recents_check(path, &info)`, `recents_remove()`, `recents_clear()` and
`recents_revision()`, which changes with the list.  `recents_check()` takes any path.
Load with `open_request_submit(path, OPEN_FROM_LIST)`.

## From request to load

1. `open_request_submit()` stores the path.  It is safe inside an input handler.  Of
   several requests the last one counts.
2. `open_request_poll()`, from the UI poll, checks setting, file, extension and game
   folder.  A refusal goes to stderr and the screen.
3. `save_ui_open()` closes the Lovelock pages and asks the
   [save service](SAVE_SERVICE.md) for a load.  It waits as long as the game is busy; a
   newer file replaces one that waits.  It is refused while Lovelock asks about leaving.
4. The service checks the content and runs the game's own loader.
   `SAVE_ASK_PROTECTION` leaves the copy-protection question to the player.  If it is
   not passed, the result is `SAVE_FAIL_CANCELLED` and the current planet stays.

`--open` is taken out of `argv` first in `main()`, which is why Restart game and the
settings parser never see it.  On Windows the name comes from the wide command line.

`start_with` uses the same steps.  `open_request_resume()` asks for the first entry of
the list after `recents_check()`, and gives the reason instead if that fails.

## Another running Lovelock

`src/recomp/host/open_handoff.c`.  Only a start that names a file looks for a running
game; any other second start behaves as before.

| | Windows | Linux, macOS |
|---|---|---|
| Channel | named pipe, one per user and session | socket in `XDG_RUNTIME_DIR` or `/tmp/lovelock-<uid>` |
| Others kept out | no remote clients; default rights let only this user write | folder must belong to the user and be closed to others |
| After a crash | gone with the process | a locked file shows that the old socket is dead |

The sender waits 3 seconds for an answer, for example while the other game shows a file
window.  Without one it starts its own game, and the other one drops the request.

Tests set `SIMEARTH_INSTANCE` to a name of their own.  Scripted and headless runs
without it neither listen nor send, so they cannot reach the player's game.

## The desktop association

`src/recomp/host/file_assoc.c`.  Per user, never for the whole computer.

- **Windows**, under `HKEY_CURRENT_USER\Software\Classes`: the type `Lovelock.Planet`
  and an entry in `.pla\OpenWithProgids`.  The default of `.pla` is set only if no
  program has it.
- **Linux**: `applications/lovelock-planet.desktop` and
  `mime/packages/lovelock-planet.xml` in `XDG_DATA_HOME` or `~/.local/share`.
- **macOS, Wii U**: not available; the button is hidden.

Turning it off removes these and nothing else; another program's claim stays.  If a step
fails, all of them are taken back.  The command names the prefs file, and the save and
game folders unless the prefs file has them, because a desktop starts programs in any
folder.  A path with `%` cannot be registered on Windows.

Scripted, headless and safe-mode runs never get the real target.  Tests use a made-up
registry and a folder of their own.

## Tests

- `tools/host_tests/open_files_test.c`: list, requests, arguments, handing over between
  two processes, association, page.
- `tools/host_tests/save_service_test.c`, `test_open`: question, waiting, replacement.
- `tools/playtest.py --only open_files,start_with`: headless runs of the real game.
  `start_with` compares type and date with the layout in `tools/save_format.py`.

## Manual checklist

Needs a desktop, so agents do not run it.

| Step | Windows | Linux |
|---|---|---|
| Drop a `.pla` from the file manager on the window | | |
| Drop one while a Lovelock page is open | | |
| Turn on Open from desktop; double-click a `.pla` with Lovelock closed | | |
| The same with Lovelock running: it loads there and comes to the front | | |
| The same with Lovelock minimized | | |
| A file name with spaces and letters such as ö or 星 | | |
| Another program already opens `.pla`: it stays the default | | |
| Turn it off: `.pla` files are as before, nothing of Lovelock's is left | | |
| Folder shows the file in the file manager | | |
