# Graphical builder menu

The shipped `Lovelock` bootstrap is both the command-line setup/play driver
(`--prepare` / `--play`) and, when opened **outside a terminal** with no
arguments, a small graphical builder menu.  It lets a player select their
SimEarth DOS folder, see the required-file checklist, build Lovelock locally
and launch the built game, without typing command-line paths.

## When the menu opens

- **Windows:** the bootstrap is linked as a GUI-subsystem executable
  (`-Wl,--subsystem,windows`), so double-clicking it from Explorer opens no
  console window.  With no arguments and no parent console it opens the
  builder window.  When invoked from `cmd`, PowerShell, RecompLauncher or a
  script with CLI arguments, it attaches to the parent console (or keeps
  inherited pipe/file handles) and runs the normal CLI path.  `--help`,
  `--version`, `--prepare` and `--play` are unchanged.
- **Linux:** the bootstrap is a normal executable built with the bundled
  static SDL2.  With no arguments and no controlling TTY on stdin/stdout/stderr
  (desktop launcher, AppImage, file manager) it opens the builder window.  Run
  from a terminal with no arguments it prints help as before; `--help`,
  `--prepare`, `--play` always stay CLI.
- **`--gui`** forces the graphical menu from a terminal.  Optional
  `--game=<folder>` / `--data=<folder>` prefill the folder fields.  Using
  `--gui` together with `--prepare` or `--play` is rejected with exit status 2.

## Window and controls

The window renders a 640x400 framebuffer using the embedded IBM VGA BIOS 8x8
font and an EGA-inspired palette, scaled with crisp integer letterboxing
(Win32 GDI `StretchDIBits` or SDL2 streaming texture, nearest-neighbour).  It
is resizable, starts at 2x when the desktop work area fits, and clamps to 1x on
smaller screens.

- **Title band:** globe icon, `LOVELOCK BUILDER`, version.
- **1. SimEarth DOS folder:** editable path field, **Find...** (searches common
  folders, see [Finding your SimEarth folder](#finding-your-simearth-folder))
  and **Browse...** buttons.  You can also drop the folder on the window.
  Under the field is a live checklist of the ten required files
  (`SIMEARTH.EXE`, `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL`, `SHARED.DAT`,
  `SHARED.NDX`, `HCEGAIA.DAT`, `HCEGAIA.NDX`, `SIMEARTH.CFG`) with `[+]` green
  for present non-empty files and `[ ]` red for missing files.  Validation is
  the same as `--prepare` (case-insensitive lookup, non-empty files, MZ header
  and size check for `SIMEARTH.EXE`), and the exact error appears in red under
  the checklist.  All-uppercase and all-lowercase DOS dumps are accepted.
- **2. Data folder (builds, saves and logs):** editable path field and
  **Browse...** button.  The default is per-user:
  - Windows: `%LOCALAPPDATA%\Lovelock`
  - Linux: `$XDG_DATA_HOME/Lovelock` or `~/.local/share/Lovelock`

  It can be changed, and the last used game/data folders are remembered in
  `%APPDATA%\Lovelock\builder.ini` (Windows),
  `$XDG_CONFIG_HOME/Lovelock/builder.ini` or
  `~/.config/Lovelock/builder.ini` (Linux).  Environment overrides
  `LOVELOCK_BUILDER_CONFIG`, `LOVELOCK_BUILDER_DATA` and
  `LOVELOCK_BUILDER_GAME` are useful for portable/scripted runs; explicit
  `--game`/`--data` arguments take precedence for that launch.
- **Build progress and log:** an overall progress bar (percentage at right)
  plus a one-line status and a 7-line scrolling log pane.  Progress messages
  from `--prepare` drive the bar/status; lift and compiler output streams into
  the log (errors red, steps cyan, success green); `logs/setup.log` under the
  data folder is still written exactly as in CLI mode.
- **Buttons:** **Build Lovelock** (enabled when the SimEarth folder is valid
  and the data folder is usable), **Play Lovelock** (enabled when
  `<data>/build/Lovelock(.exe)` and `ready.json` exist; the menu shows
  "already built, press Play" on later launches), and **Quit**.

Mouse and keyboard work throughout: click fields/buttons, wheel or
PgUp/PgDn scrolls the log, Tab/Shift+Tab cycles enabled controls, arrows /
Home / End / Backspace / Delete edit the focused path field, Enter activates
a focused control (or commits a field), and Esc or window close quits when no
job is running.  While a build or game launch is in progress the controls are
disabled and the window close request is ignored until the worker finishes.

### Finding your SimEarth folder

**Find...** lists folders on this computer that look like SimEarth, best match
first.  Each entry shows `ready`, `suspect` or `incomplete`, how many of the ten
required files it has, and where it was found; selecting one shows the missing
or truncated files.  Nothing is selected for you: pick an entry (click or
Up/Down) and press **Use this folder**.  The folder then goes through the same
checklist as a browsed one.  If nothing is found, the panel says so and focuses
**Browse...**.

Dropping a folder on the window puts it in the field.  If the game is in a
subfolder, as with many extracted archives, the panel opens with what was found
inside.  Dropping `SIMEARTH.EXE` uses its folder.  Archives are not extracted.

`Lovelock --detect` prints the same list in a terminal, and
`Lovelock --detect=<folder>` searches only that folder:

```text
candidate 1 ready 10/10 C:\Games\SimEarth
  All 10 required files found.
  Found under: system drive game folder
candidate 2 incomplete 9/10 C:\Users\me\Downloads\simearth
  9 of 10 required files found. Missing: GR.OVL.
  Found under: user folder
summary candidates=2 ready=1 locations=9 folders=412 entries=6120 ms=35 stopped=none
Nothing was selected. Use one with: Lovelock --prepare --game=<folder> --data=<data folder>
```

It exits 0 when at least one folder is `ready`, 1 when none is, and 2 for bad
arguments.

**What is searched** (environment hints and adjacent folders first; locations
that do not exist are skipped):

| Location | Windows | Linux |
|---|---|---|
| Environment hints | `SIMEARTH_DIR`, `LOVELOCK_BUILDER_GAME` | same |
| Adjacent | Lovelock's folder, the folder above it, the current folder | same (for an AppImage, the folder holding the `.AppImage`) |
| Steam | libraries from `HKCU\Software\Valve\Steam` (`SteamPath`), `HKLM\SOFTWARE\Valve\Steam` (`InstallPath`, 32-bit view) and `Program Files`, plus those in `libraryfolders.vdf` | `~/.steam/steam`, `~/.local/share/Steam`, Flatpak Steam, plus `libraryfolders.vdf` |
| GOG | `HKLM\SOFTWARE\GOG.com\Games` entries named SimEarth (32-bit view), `GOG Galaxy\Games` in `Program Files`, `GOG Games` on the system drive | `~/GOG Games` |
| Game folders | `SIMEARTH`, `MAXIS`, `GAMES`, `DOS`, `DOSGAMES`, `OLDGAMES`, `DOSBOX`, `eXoDOS` on the system drive; `Maxis` in `Program Files` | `/usr/local/games` |
| User folders | `Games`, `DOS`, `DOSBox`, `Emulation`, `ROMs`, `Downloads`, `Desktop`, `Documents`, and OneDrive `Desktop`/`Documents` | `Games`, `dos`, `dosbox`, `.dosbox`, `Emulation`, `ROMs`, `RetroPie/roms`, `Downloads`, `Desktop`, `Documents` under `~` |

**Limits.** The search stops after 3 seconds, 5,000 folders or 200,000
directory entries, and keeps the 16 best matches.  It goes 2 levels below a
location (1 for environment hints and adjacent folders).  Folders with
game-like names (`dos`, `game`, `roms`, `emulat`, `retro`, `exo`, `maxis`,
`simearth`) do not count towards that, up to 6 levels in total.  Drive roots are
never searched, only looked at directly.  `stopped=` (and the panel) says when a
limit was reached.  The time limit is checked between directory entries, so one
slow disk operation can overrun it; in the builder the search runs in the
background and **Cancel** or closing the window stops it.

**What counts as a match.** A folder needs `SIMEARTH.EXE` or at least four of
the ten files, in any letter case.  `suspect` means all ten are there but one is
under about half its 1990 release size, or the normal setup check rejects the
folder.  The size check is only a hint: you can still choose the folder, and the
game does its own exact resource checks when it starts.

**Privacy.** The search is offline and read-only.  It reads directory listings,
Steam's library list, the registry values above and, for a complete folder, the
first bytes of `SIMEARTH.EXE`.  It writes nothing, does not follow links, and
skips network drives and online-only cloud files.

The code is `src/setup/install_detect.c`.  It has no GUI or builder dependency,
so other host front-ends can reuse it.

### Folder pickers

- Windows uses the native shell folder browser (`SHBrowseForFolderW`,
  starting at the current field path when it exists).
- Linux uses `zenity --file-selection --directory` or
  `kdialog --getexistingdirectory` when available on `PATH` (with
  `GTK_USE_PORTAL=1` for Flatpak/portal desktops).  On minimal systems with
  neither tool, Browse reports that the picker is unavailable and the path
  field remains editable by typing.

### Build and Play flow

**Build Lovelock** runs the existing `prepare()` implementation in a worker
thread (`builder_prepare_game()`), with the same environment scrubbing, game
file copy to `{data}/build/game` (uppercase), lifting, Zig compilation,
post-build scratch cleanup and `ready.json` marker as
`Lovelock --prepare --game=... --data=...`.  The worker restores the
environment variables `--prepare` changes (`PYTHONHOME`, `TMP`, Zig cache
vars, etc.) before finishing so they do not leak into the launched game.

**Play Lovelock** first waits for any worker to finish, then hides the
builder window, runs the existing `play` path in a worker thread
(`builder_play_game()` launches `{data}/build/Lovelock(.exe)` with
`--game-dir`, `--prefs=<data>/host.ini` and `--data-dir=<data>`), and restores
the builder window when the game process exits.  The menu status and log show
the game's exit status; a launch failure restores the window with an error in
the log/status.  The menu stays hidden for the entire game session and comes
back focused-ready for the next Play.

## Platform implementation

| File | Role |
|---|---|
| `src/setup/lovelock_setup.c` | CLI, validation/checklist source of truth, `prepare`/`play` logic, output hook, GUI/console detection, `main` |
| `src/setup/builder.h` | Shared bootstrap/GUI interface |
| `src/setup/install_detect.c/.h` | Folder search: locations, limits, ranking and explanations |
| `src/setup/builder_gui.h` | 640x400 platform event/window/thread interface and viewport helper |
| `src/setup/builder_gui.c` | Pixel widgets, framebuffer renderer, config persistence, worker/log state, test script backend |
| `src/setup/builder_gui_win32.c` | Win32 GDI window/present/input, `SHBrowseForFolderW`, threads, mutex, clock |
| `src/setup/builder_gui_sdl.c` | SDL2 window/renderer/input, zenity/kdialog folder pickers, pthreads, mutex, clock |

The Windows bootstrap link adds `-Wl,--subsystem,windows` plus
`-luser32 -lgdi32 -lshell32 -lole32 -ladvapi32` and the prebuilt icon object
([RELEASE.md](RELEASE.md#application-icon)); the Linux bootstrap links the already
bundled `payload/sdl` static SDL2 (`-DLOVELOCK_GUI_SDL`).  Release staging
also copies nested `src/recomp/platform/` headers into the setup payload;
`payload/app/src/recomp/platform/font8x8.h` is needed by the Linux player's
`crash_report.c` at player-build time.

## Headless tests (test-only script backend)

`LOVELOCK_BUILDER_UI_SCRIPT` drives the real GUI state machine without
opening a visible window (the platform window is created hidden; SDL tests
use `SDL_VIDEODRIVER=dummy`).  Commands are semicolon-separated:

| Command | Meaning |
|---|---|
| `click:<x>:<y>` | synthesize left mouse press+release at logical coordinates |
| `move:<x>:<y>` | move pointer (hover state) |
| `text:<chars>` | feed typed characters to the focused path field |
| `key:<name>` | `tab`, `enter`, `escape`, `backspace`, `delete`, `left`, `right`, `home`, `end`, `pgup`, `pgdn` |
| `pick:<path>` / `pick:` | queue the result of the next Browse click (`pick:` = cancel) |
| `drop:<path>` | drop a folder or file on the window |
| `wait:<ms>` | wait before continuing |
| `wait-idle` | wait until no build, play or search worker is running |
| `wait-job` | wait up to 200 ms for a job started by the preceding command, then continue |
| `dump-state:<file>` | write UI state fields plus the visible log ring |
| `snap:<file>` | render and save the 640x400 framebuffer as 24-bit BMP |
| `quit` | exit (script auto-exits when it finishes with no worker) |

Two variables make searches repeatable: `LOVELOCK_DETECT_ROOTS` (separated by
`;` on Windows, `:` on Linux) replaces every location above, and
`LOVELOCK_DETECT_LIMITS` (`ms=`, `folders=`, `entries=`, `depth=`) lowers the
limits; it cannot raise them.

The script runs against the real widgets, validation, worker threads, config
and log capture; it is inert unless the environment variable is set.
`tools/builder_gui_test.py --exe <bootstrap>` runs 70 game-free checks on
Windows and 72 on Linux (default
paths, picker queue including cancel, checklist all-present/missing, text
editing, Tab focus order, folder search and drop, Quit button, config persistence, BMP snapshots,
`--help`, and Linux no-args/no-TTY GUI detection).  With `--game-dir <real
SimEarth folder>` on a staged release it also runs the full graphical build
(`Built Lovelock` log/100% progress/`ready.json`) and Play flow (window hidden
while the headless game runs with watchdog exit 3, window restored, already
built Play on a second launch): 92 checks on Windows and 94 on Linux (the two
extra checks are the Linux no-args launch).  Hosted CI compiles the Linux
bootstrap with `libsdl2-dev` and runs the 72 game-free checks.

Real drag-and-drop from a file manager is not tested headlessly; `drop:` enters
at the point where the window has received the path.

The native OS folder picker dialogs (`SHBrowseForFolderW`, zenity/kdialog)
are interactive-desktop dialogs and are not opened by the headless tests;
the tests exercise the Browse-button wiring with the queued `pick:` result
(including cancel), and the path fields remain editable without a picker.
Windows no-console/no-argument detection was additionally verified headlessly
by launching the staged GUI-subsystem exe from a no-console parent with NULL
standard handles and `LOVELOCK_BUILDER_UI_SCRIPT`, confirming the hidden GUI
ran (state dump written) instead of the CLI help path.
