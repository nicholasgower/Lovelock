# Crash reporting and error window

Lovelock hosts the lifted guest inside a crash boundary (`src/recomp/crash_report.c/.h`).
When a host fault or fatal guest outcome happens, the console output and host
metadata are captured into a crash report instead of leaving only a console
message, and in windowed builds a self-contained error window is shown.

## What is detected

- **Host faults**:
  - Windows MSVC builds wrap guest execution in SEH `__try`/`__except`
    (access violation, stack overflow, divide-by-zero, illegal instruction,
    in-page error) and also catch CRT `SIGABRT`/`SIGFPE`/`SIGILL`/`SIGSEGV`.
  - Windows MinGW/Zig builds use CRT signal handlers as the fallback.
  - POSIX builds install `sigaction` handlers with an alternate signal stack
    (`sigaltstack`) for `SIGSEGV`, `SIGABRT`, `SIGBUS`, `SIGFPE` and `SIGILL`.
    A fault on a non-main thread records the signal and recovers through
    `SIGUSR1` on the main thread before any UI or allocation code runs.
- **Fatal guest outcomes**:
  - nonzero DOS termination (`INT 21h AH=00/4C` code != 0),
  - guest CRT `run-time error R6000 - stack overflow` and `R6001 - null pointer
    assignment` (classified from captured console output),
  - fatal runtime validation failures (pre-boot image/resource validation and
    overlay-load aborts; missing/invalid config/resource errors keep their
    existing messages and exit code 1).
- Clean `File -> Quit` (DOS exit code 0) and a normal watchdog exit (code 3)
  do **not** trigger crash reporting.

## Report contents

Reports are written to `work/crash_report.txt` (under the
[data folder](CLOUD_SAVES.md#what-stays-on-this-computer) when `--data-dir`,
`RECOMPLAUNCHER_DATA` or a Save folder is used). They include:

- Lovelock version, platform/compiler, UTC time,
- kind/summary/exit code and signal/exception detail,
- report metadata (report file, console bytes captured, ring size, truncation
  flag, privacy note),
- host settings (scale, fullscreen, sound, enhancements, volume/mute/save
  backups, game dir, prefs/data dir, keymap),
- the most recent console output (bounded 64 KiB tee/ring; control bytes are
  shown as `.`).

The report contains host metadata and captured console output only. It never
reads guest memory, game file bytes or save contents.

## Window actions

The error window is self-contained (Win32 GDI controls on Windows, SDL2
bitmap-font window on non-Windows SDL2 builds) so it does not depend on the
main host UI and can later be routed through shared host UI:

- **Copy report**: copies the full report text to the clipboard (Win32
  `CF_UNICODETEXT` / SDL2 clipboard).
- **Open GitHub Issue**: copies the full report to the clipboard, then opens
  `https://github.com/nicholasgower/Lovelock/issues/new` with a pre-filled
  title and a compact body containing the report header plus the tail of the
  captured console output. The URL is capped at 1900 characters so it works
  with `ShellExecute`/browsers; if the body is truncated, paste the full report
  copied to the clipboard. **Nothing is submitted automatically**; the user
  reviews and submits the GitHub form.
- **Close** (or window close): exits with the original fatal exit status.

When it is closed, a page of its own offers autosaves and backups that are newer than
the last save, if there are any ([RECOVERY.md](RECOVERY.md)).

In headless mode (`SIMEARTH_HEADLESS=1`) no window is opened and execution does
not block: console output and exit codes are preserved, `work/crash_report.txt`
is written, and a concise `[CRASH] ...` / `report written to ...` marker is
printed to stderr.

## Error page (issue #27)

Problems with a known cause get an error page instead of the crash window.  It
gives the cause, the path and a remedy.  The crash window is left for real
crashes; one failure never shows both.  `work/crash_report.txt` is still written
wherever it was before.

| Problem | Buttons besides Copy details and Close |
|---|---|
| Missing or damaged `SIMEARTH.EXE`, `.OVL`, `.DAT`, `.NDX` or `SIMEARTH.CFG`; bad display or sound mode in it | Open folder, Choose game folder |
| Bad line in the host prefs file, unusable keymap | Open folder, Start in safe mode |
| Bad `SIMEARTH_*` variable | Start in safe mode |
| Data folder from `--data-dir` or a variable cannot be used | Open folder |
| Saved save folder (`save_dir`) cannot be used | Open folder, Choose another save folder, Try again, Start in safe mode |
| In safe mode: planets are saved in another folder for now | Open folder |
| No game window | Open folder, Start in safe mode, Reset display |
| Failed save, snapshot, backup or file window; a file chosen in the game folder | Open folder |

- **Choose game folder** checks the folder, saves it as `game_dir` in the prefs
  file and starts again.  It never searches for the game.  A folder from
  `--game-dir` or `SIMEARTH_DIR` is left out of that one restart, and the page
  says that the shortcut or variable needs changing too.  When RecompLauncher
  started the game, it says to run setup again instead.  A saved `exe` is
  removed, because it would be used instead of the chosen folder.
  If your save folder is inside the chosen game folder, it asks for another one
  right away, and changes nothing unless you choose both.  If you have none and
  Lovelock was started in that game folder, it
  [asks for one](QOL.md#started-in-the-game-folder) after the restart.
- **Choose another save folder** saves the folder as `save_dir` and starts again.
  Planets in the old folder stay there.  **Try again** starts again once the old
  folder is back, for example after connecting its drive.  A missing save folder is
  never made again, because planets could then go to the wrong drive unnoticed.
- **Reset display** removes `scale`, `fullscreen`, `display_filter`,
  `display_aspect`, `display_scaling`, `palette`, the `crt_*` settings, `brightness`, `gamma`
  and the saved window place from the prefs file and starts again (`g_display_reset` in `main.c`).  It is not offered if one
  of them comes from the command line or environment, or in safe mode.
- While playing, the page opens over the game, and the game's own message box
  stays below it.  The same failure of a save or backup folder is
  shown once, and again only after writing there has worked in between.
- Exit codes and console text are the same with and without the page.  A restart
  from the page exits with 0.  A wrong command line option is only reported on
  the console.
- If the game window cannot be opened, Lovelock always exits with code 1, whether
  or not a page could be shown, so it never runs on unseen.  Runs that ask for no
  window (`SIMEARTH_HEADLESS`, SDL's `dummy` driver) are not affected.
- If no window can be opened, the system's message box is used.  Without a
  display (Linux and macOS) the text goes to the console instead.  On Wii U, with
  `SIMEARTH_HEADLESS`, a watchdog or scripted input, and with SDL's `dummy` or `offscreen` driver nothing is
  shown.

For code: record a failure with `host_error_print()` (prints the console line as
well) or `host_error_report()` from `host/host_error.h`.  Both take UTF-8; text
from `argv`, the environment or the settings file goes to the `_native` versions.
A refused save is `HOST_ERR_SAVE` and a missing backup `HOST_ERR_BACKUP`; "in your
original game folder" is only said when that is certain.  Titles, remedies and
buttons are in the table in `host_error.c`.  `host/preboot.h` (also used by
[first-run setup](QOL.md#first-run-setup)) shows any
`HostPages` page in a window without the game.

`tools/error_page_test.py` tests all of this without a window.
`SIMEARTH_PREBOOT_SCRIPT` (steps in `host/preboot.h`) replaces the window before
and after the game, `SIMEARTH_UI_SCRIPT` the one during it, and
`SIMEARTH_DISPLAY_FAULT=1` pretends that the game window failed.
`SIMEARTH_SAVE_DIR_FAULT=1` pretends that the save folder is missing until the page
looks again.  `SIMEARTH_PREBOOT_SCRIPT_RESTART` becomes the script of the program that
a button or F9 starts again.

Check by hand on a real desktop: start with an empty `--game-dir` and use each
button, close the page with Esc, a click and the window's close button, and paste
the copied details.

## Test-only fault injection

`SIMEARTH_CRASH_TEST` is a test-only hook (no effect when unset) used by
headless tests:

| Value | Effect |
|-------|--------|
| `segv` | null-pointer access violation in the guarded guest entry |
| `abort` | `abort()` |
| `fpe` | `raise(SIGFPE)` |
| `ill` | `raise(SIGILL)` |
| `recursion` | triggers `segv` and injects a nested crash during handling to verify the recursion guard |
| `r6000` | prints `run-time error R6000 - stack overflow` and terminates with DOS code 255 |
| `r6001` | prints `run-time error R6001 - null pointer assignment` and terminates with DOS code 255 |
| `guest_exit` / `guest_exit:N` | synthetic nonzero DOS termination (default 7) |
| `fatal_validation` | synthetic fatal runtime validation failure after pre-boot validation |

`tools/crash_report_test.py` runs these cases headlessly against the built
executable and checks exit codes, console preservation, report formatting,
recursion-guard output and the no-crash normal watchdog path.

## Manual real-window checklist

These checks require a visible desktop/browser and are **manual** (agents do
not launch visible windows):

1. Build the Win32 GDI executable (`scripts\build.ps1 -Release`) and run
   without `SIMEARTH_HEADLESS`, with `SIMEARTH_CRASH_TEST=segv` and a valid
   `--game-dir`. Confirm the game window is replaced/covered by the crash
   window titled `Lovelock - Crash Report`, showing the full report including
   console output and settings.
2. Click **Copy report**, paste into a text editor, and confirm the full report
   (including `Console output` and `Settings`) is present. Also try selecting
   text in the report box and Ctrl+C.
3. Click **Open GitHub Issue**. Confirm the browser opens the Lovelock new-issue
   page with a pre-filled title and body containing the summary/console output,
   and that the full report is on the clipboard. Confirm nothing is submitted
   until the user presses GitHub's submit button.
4. Click **Close** and confirm the process exits with code 139 (Windows
   `echo %ERRORLEVEL%` / PowerShell `$LASTEXITCODE`).
5. Repeat with `SIMEARTH_CRASH_TEST=abort`, `fpe`, `ill`, `r6000`, `r6001`,
   `guest_exit:9` and `fatal_validation` (also `--exe missing.exe` for a real
   pre-boot validation failure); confirm the report kind/summary/exit status
   and that the window shows the matching console error.
6. Run a normal session through `File -> Quit` (and close the window) and
   confirm no crash window appears and no `work/crash_report.txt` is written.
7. Repeat steps 1-4 with the SDL2 build (`build\sdl\Lovelock.exe` on Windows
   or the Linux SDL2 build under a desktop session). On Linux/WSLg also check
   Copy uses the SDL2 clipboard and Open GitHub Issue calls `SDL_OpenURL` (or
   `xdg-open` fallback). Visible-window behavior on a physical Linux desktop
   and macOS remains manual/unverified in automated agent runs.

## Limitations

- POSIX signal recovery is implemented with an alternate stack and a main-thread
  `siglongjmp`; faults while already handling a crash are terminated with
  `_exit(128+signal)` (no recursive UI).
- Windows MSVC SEH catches faults on the guarded main/guest thread; faults on
  background threads are not recovered into the crash window (POSIX does
  recover non-main-thread faults via `SIGUSR1`).
- The crash UI uses its own platform window; routing it through a future shared
  host UI layer can replace the `show_platform_crash_ui`/SDL2 window functions
  while keeping the report/action/hook API unchanged.
