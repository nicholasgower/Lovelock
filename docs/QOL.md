# Host-only QOL options (CLI, prefs, window, safety)

These features are host presentation/input conveniences layered on top of the
unchanged recompiled SimEarth guest.  With **no CLI options and no host prefs
file**, the host keeps the authentic 2x integer window scale when it fits the
desktop work area (otherwise 1x), windowed, guest framebuffer pixels and BMP
snapshots unchanged, and no guest environment changes; the only default
runtime policy changes are the `--sound auto` upgrade of the original
`Sound Mode: I` to AdLib/OPL2 `A` (see `docs/AUDIO.md`) and live window
dragging (see below).  `SIMEARTH.CFG`,
saves and the original game directory are never modified by this layer.

**F9** opens the Lovelock menu: pause, save, load, settings, guide pages, restart and
quit.  The **settings overlay** (in the menu, or **Ctrl+F9**; see
[docs/OVERLAY.md](OVERLAY.md)) exposes every configurable option below as a
menu row, persists changes to the host prefs file, marks/locks values fixed by
CLI or environment for the session, applies hot-swappable changes live, and
offers a confirmed **Restart game** action for restart-required options (sound
system, substitute resources, enhancements, game dir, exe, keymap).  With no
overlay use (default) nothing is drawn or logged.

## CLI options

```
--game-dir DIR          game directory (default SIMEARTH_DIR, then prefs
                        game_dir; without them see "First-run setup")
--exe FILE              override SIMEARTH.EXE (existing behavior; fallback
                        prefs exe, then auto SIMEARTH.EXE in game_dir)
--scale 1|2|3|fit       host window integer scale (default: auto = 2x if it
                        fits the work area, else 1x; fit = largest integer
                        scale that fits, capped at 16)
--fullscreen            start in borderless/desktop fullscreen
--windowed              start windowed (default)
--remember-window / --no-remember-window
                        reopen the window as it was closed (default on; see
                        "Remembered window")
--display-filter nearest|sharp|crt
                        how the picture is scaled (default nearest); see
                        "Filter, aspect and scaling"
--display-aspect square|4:3|stretch
                        pixel shape (default square)
--display-scaling auto|integer|fit
                        picture size in the window (default auto)
--palette original|protanopia|deuteranopia|tritanopia|high-contrast
                        colours for colour blindness or more contrast
                        (default original); see "Colour sets"
--crt-scanlines, --crt-mask, --crt-softness, --crt-curvature, --crt-vignette 0..100
                        parts of the crt filter (defaults 40, 20, 100, 0, 0);
                        see "Tuning the picture"
--brightness -50..50    percent above or below normal (default 0)
--gamma -50..100        lighten or darken middle tones (default 0)
--reduce-motion auto|on|off
                        still sound meters and fewer messages (default auto: as
                        the system is set); see "Reduced motion"
--volume 0..100         export SIMEARTH_VOLUME=<n> before runtime/audio init
--mute / --no-mute      export SIMEARTH_MUTE=1 / 0
--mute-minimized / --no-mute-minimized
                        silence while the window is minimized (default off; env
                        SIMEARTH_MUTE_MINIMIZED; see docs/AUDIO.md, "Mute sources")
--speech / --no-speech  read Lovelock's menus, help and messages aloud
                        (default off; env SIMEARTH_SPEECH; see docs/SPEECH.md)
--speech-rate -10..10   how fast it reads (default 0; env SIMEARTH_SPEECH_RATE)
--audio-device NAME     sound device by its full name (default: the system
                        default; env SIMEARTH_AUDIO_DEVICE; see docs/AUDIO.md,
                        section 9)
--audio-latency low|normal|high|very-high
                        sound prepared ahead; raise it if the sound crackles
                        (default normal; env SIMEARTH_AUDIO_LATENCY)
--gain-speaker, --gain-adlib, --gain-covox, --gain-tandy 0..200
                        level of each synth in percent; export
                        SIMEARTH_GAIN_SPEAKER/_ADLIB/_COVOX/_TANDY
--balance -100..100     left .. right; export SIMEARTH_BALANCE
--mono / --no-mono      export SIMEARTH_MONO=1 / 0
--limiter / --no-limiter
                        export SIMEARTH_LIMITER=1 / 0 (all: docs/AUDIO.md
                        section 7)
--speaker-tone authentic|softened|low-pass
                        soften the PC speaker (only with --sound pc or config
                        and Sound Mode I); export SIMEARTH_SPEAKER_TONE
--speaker-cutoff 500..8000
                        cutoff in Hz for low-pass; export
                        SIMEARTH_SPEAKER_CUTOFF (both: docs/AUDIO.md section 8)
--save-backups / --no-save-backups
                        export SIMEARTH_SAVE_BACKUPS=1 / 0
--backup-keep, --backup-days, --backup-max-mb
                        when old backups are removed: docs/AUTOSAVE.md
--autosave / --no-autosave
                        save the planet by itself to work/autosaves (default
                        off).  With --autosave-minutes, --autosave-years,
                        --autosave-quit and --autosave-slots: docs/AUTOSAVE.md
--save-recovery / --no-save-recovery
                        after a crash, offer autosaves and backups newer than
                        the last save (default on; docs/RECOVERY.md)
--open FILE             load this .pla file, in a Lovelock that is already
                        running if there is one; just FILE.pla works too
                        (docs/OPEN_FILES.md)
--open-files / --no-open-files
                        load planets dropped on the window, opened from the
                        desktop or named with --open (default on; env
                        SIMEARTH_OPEN_FILES)
--recent-files / --no-recent-files
                        list the planets saved or loaded last (default on;
                        env SIMEARTH_RECENT_FILES)
--start-with title|last|recent
                        load the last planet, or show the recent ones, once the
                        title is closed (default title; env SIMEARTH_START_WITH)
--sound MODE            guest sound system: auto (default: upgrade an
                        original Sound Mode I to AdLib/OPL2 A), config
                        (honor SIMEARTH.CFG verbatim), adlib, sb, pc,
                        covox, tandy, none; env SIMEARTH_SOUND
--substitute-resources / --no-substitute-resources
                        export SIMEARTH_SUBSTITUTE_RESOURCES=1 / 0 (default
                        off; serve documented fallback lcegaIA/monoIA/tdygaIA
                        resources from a private temp dir when the real file
                        is missing/empty; not authentic artwork/fonts; see
                        docs/VIDEO.md)
--mouse-wheel / --no-mouse-wheel
                        wheel scrolling and Edit map zoom in game windows
                        (default on; env SIMEARTH_MOUSE_WHEEL; see "Mouse wheel")
--pointer-speed 25..400 pointer speed in the game, in percent (default 100;
                        env SIMEARTH_POINTER_SPEED; see "Pointer speed and
                        visibility")
--pointer-acceleration / --no-pointer-acceleration
                        faster movements go further (default off; env
                        SIMEARTH_POINTER_ACCELERATION)
--pointer-halo / --no-pointer-halo
                        ring around the game's pointer (default off; env
                        SIMEARTH_POINTER_HALO)
--pointer-size normal|large|huge
                        size of the game's pointer (default normal; env
                        SIMEARTH_POINTER_SIZE)
--gamepad / --no-gamepad
                        use connected gamepads (default on; env SIMEARTH_GAMEPAD;
                        SDL2 builds only; see docs/GAMEPAD.md)
--gamepad-speed 25..300 pointer speed in percent (env SIMEARTH_GAMEPAD_SPEED)
--gamepad-deadzone 0..60
                        stick deadzone in percent (env SIMEARTH_GAMEPAD_DEADZONE)
--sticky-modifiers / --no-sticky-modifiers
                        Shift, Ctrl and Alt stay down for the next key (default off;
                        env SIMEARTH_STICKY_MODIFIERS; this and the next five: see
                        docs/ACCESSIBILITY.md)
--toggle-right-click / --no-toggle-right-click
                        a right click holds the button until the next click
                        (default off; env SIMEARTH_TOGGLE_RIGHT_CLICK)
--drag-lock 0..3000     ms after which the left button stays down (default 0 = off;
                        env SIMEARTH_DRAG_LOCK)
--double-click 0..3000  ms for a double-click (default 0 = the game's own limit;
                        env SIMEARTH_DOUBLE_CLICK)
--key-repeat 0..30      repeats per second of a held key in the game's text fields
                        (default 0 = off; env SIMEARTH_KEY_REPEAT)
--key-repeat-delay 100..3000
                        ms before a held key repeats (default 500; env
                        SIMEARTH_KEY_REPEAT_DELAY)
--keymap FILE           host real-key remap file (overrides SIMEARTH_KEYMAP
                        and prefs keymap; see "Keyboard layout and remapping")
--enhance LIST          opt-in enhancements (see docs/ENHANCEMENTS.md):
                        guest-trace, mute-focus, menu-es, reference-audio,
                        or none; env SIMEARTH_ENHANCE
--no-enhance            disable all enhancements (overrides env/prefs)
--map-inspector off|pointer|pinned
                        show the map cell under the pointer (default off;
                        see docs/MAP_INSPECTOR.md)
--map-undo / --no-map-undo
                        undo and redo land edits, experimental (default off;
                        env SIMEARTH_MAP_UNDO; see docs/MAP_UNDO.md)
--pause-while-open / --no-pause-while-open
                        stop the planet's time while a Lovelock page is open
                        (default off; env SIMEARTH_PAUSE_WHILE_OPEN; see
                        docs/OVERLAY.md, "Menu")
--pause-unfocused / --no-pause-unfocused
                        stop the planet's time while another window is active
                        (default off; env SIMEARTH_PAUSE_UNFOCUSED)
--pause-minimized / --no-pause-minimized
                        stop the planet's time while the window is minimized
                        (default off; env SIMEARTH_PAUSE_MINIMIZED)
--event-log / --no-event-log
                        list the game's notices with their dates (default on;
                        env SIMEARTH_EVENT_LOG; see docs/EVENT_LOG.md)
--event-toast / --no-event-toast
                        show new events for a moment (default off; env
                        SIMEARTH_EVENT_TOAST)
--checklist / --no-checklist
                        show a checklist for a first planet (default off; env
                        SIMEARTH_CHECKLIST; see docs/GUIDE.md)
--screen-cards / --no-screen-cards
                        explain each game window the first time (default off;
                        env SIMEARTH_SCREEN_CARDS; see docs/GUIDE.md)
--goals / --no-goals    follow three goals on a Random World (default off; env
                        SIMEARTH_GOALS; see docs/GUIDE.md)
--screenshot-format png|bmp
                        F12 file format (default png; see "F12 host screenshot")
--ui-contrast auto|normal|high
                        colors of Lovelock's own menus (default auto; env
                        SIMEARTH_UI_CONTRAST; see docs/OVERLAY.md)
--ui-text-size auto|normal|large
                        text of Lovelock's own menus (default auto; env
                        SIMEARTH_UI_TEXT_SIZE)
--language auto|en|de   language of Lovelock's own menus and messages (default en;
                        auto follows the system; env SIMEARTH_LANGUAGE; see
                        docs/LOCALIZATION.md)
--prefs FILE            host prefs file (overrides SIMEARTH_PREFS)
--data-dir DIR          folder for everything Lovelock writes (overrides
                        RECOMPLAUNCHER_DATA, LOVELOCK_DATA and prefs save_dir)
--safe-mode             start with neutral settings (see "Safe mode and recovery")
--help, -h              print usage and exit 0 (no game files needed)
--version, -V           print version and exit 0 (no game files needed)
F9                      open/close the Lovelock menu (host-only)
Ctrl+F9                 open/close the Lovelock settings overlay (host-only;
                        see docs/OVERLAY.md)
```

`--option=value` is also accepted for the value options (`--scale=fit`,
`--volume=70`, `--game-dir=...`, `--exe=...`, `--keymap=...`, `--prefs=...`).
Unknown options, missing values, non-integer/out-of-range volume, invalid
scale, invalid/missing keymap files, and invalid prefs contents print a clear
error and exit code 2 **before** booting or touching the guest.  Existing
`--game-dir`/`--exe` error messages and exit codes are preserved.

### Precedence

1. explicit CLI option
2. existing environment variable (`SIMEARTH_VOLUME`, `SIMEARTH_MUTE`,
   `SIMEARTH_SAVE_BACKUPS`, `SIMEARTH_SOUND`,
   `SIMEARTH_SUBSTITUTE_RESOURCES`, `SIMEARTH_DIR`, `SIMEARTH_PREFS`,
   `SIMEARTH_KEYMAP`, `SIMEARTH_SCREENSHOT_FORMAT`, `SIMEARTH_MOUSE_WHEEL`,
   `SIMEARTH_POINTER_SPEED`, `SIMEARTH_POINTER_ACCELERATION`,
   `SIMEARTH_POINTER_HALO`, `SIMEARTH_POINTER_SIZE`,
   `SIMEARTH_MAP_INSPECTOR`, `SIMEARTH_DISPLAY_FILTER`,
   `SIMEARTH_DISPLAY_ASPECT`, `SIMEARTH_DISPLAY_SCALING`,
   `SIMEARTH_PALETTE`, `SIMEARTH_CRT_SCANLINES`, `SIMEARTH_CRT_MASK`, `SIMEARTH_CRT_SOFTNESS`,
   `SIMEARTH_CRT_CURVATURE`, `SIMEARTH_CRT_VIGNETTE`,
   `SIMEARTH_BRIGHTNESS`, `SIMEARTH_GAMMA`, `SIMEARTH_REDUCE_MOTION`,
   `SIMEARTH_MUTE_MINIMIZED`, `SIMEARTH_AUDIO_DEVICE`,
   `SIMEARTH_AUDIO_LATENCY`,
   `SIMEARTH_PAUSE_WHILE_OPEN`, `SIMEARTH_PAUSE_UNFOCUSED`,
   `SIMEARTH_PAUSE_MINIMIZED`,
   `SIMEARTH_MAP_UNDO`,
   `SIMEARTH_EVENT_LOG`,
   `SIMEARTH_EVENT_TOAST`, `SIMEARTH_CHECKLIST`, `SIMEARTH_OPEN_FILES`,
   `SIMEARTH_RECENT_FILES`, `SIMEARTH_START_WITH`, `SIMEARTH_SCREEN_CARDS`,
   `SIMEARTH_GOALS`, `SIMEARTH_UI_CONTRAST`,
   `SIMEARTH_UI_TEXT_SIZE`)
3. host prefs file
4. built-in default

For `scale`/`fullscreen` there is no environment override today: CLI > prefs >
default.  For audio/save preferences, CLI overwrites any existing environment
value; an existing environment value is left untouched when no CLI option is
given (prefs apply only when the variable is unset).
`--substitute-resources`/`--no-substitute-resources` (or prefs
`substitute_resources`) likewise exports `SIMEARTH_SUBSTITUTE_RESOURCES=1`/`0`
before runtime init with precedence CLI > existing environment > prefs >
default off; an existing environment value is left untouched without a CLI
override.  `--exe` > prefs `exe` > auto `SIMEARTH.EXE` in `game_dir` (no env
override).  `SIMEARTH_VOLUME`,
`SIMEARTH_MUTE` and `SIMEARTH_SAVE_BACKUPS` are exported **before**
`cpu_init`/`sim_load_image`/`platform_ui_init`/`audio_init` so the audio and DOS
file layers consume the final values after merge.  `--keymap` > non-empty
`SIMEARTH_KEYMAP` > prefs `keymap`; an empty `SIMEARTH_KEYMAP` is treated as
unset, while an explicitly given empty `--keymap` value fails.  `--sound` >
non-empty `SIMEARTH_SOUND` > prefs `sound` > `auto`; invalid values fail with
exit 2 before booting.  The settings show the merged source per row
(`[CLI]`/`[ENV]` locked, `[saved]` and defaults editable) and persists edits to the
host prefs file using the same precedence on the next launch or restart.

## Host prefs file

Optional `key = value` text file:

- Windows default: `%APPDATA%\Lovelock\host.ini` (fallback
  `%USERPROFILE%\.config\lovelock\host.ini`)
- Linux/Unix default: `$XDG_CONFIG_HOME/lovelock/host.ini` or
  `$HOME/.config/lovelock/host.ini`
- Override with `SIMEARTH_PREFS=PATH` or `--prefs PATH`; an empty
  `SIMEARTH_PREFS` disables prefs loading.  If the resolved file does not
  exist at startup, a default commented template is generated there (creating
  missing parent folders as needed); an existing file is never overwritten.
  Generation is best-effort and never prevents booting if the location is
  unwritable.  A present file with an unknown key or bad value fails with
  `error: <path>:<line>: ...` and exits 2 before booting.
- Never `SIMEARTH.CFG` and never placed in the game directory.

Supported keys (case-insensitive, last duplicate wins):

```ini
# Lovelock host settings (separate from SIMEARTH.CFG)
scale = fit            # 1 | 2 | 3 | fit   (omit/auto = authentic default)
fullscreen = false     # 1/0, true/false, yes/no, on/off
remember_window = on   # reopen the window where it was closed
display_filter = nearest # nearest | sharp | crt
display_aspect = square # square | 4:3 | stretch
display_scaling = auto # auto | integer | fit
palette = original     # original | protanopia | deuteranopia | tritanopia |
                       # high-contrast
crt_scanlines = 40     # these five: 0..100, crt filter only
crt_mask = 20
crt_softness = 100
crt_curvature = 0
crt_vignette = 0
brightness = 0         # -50..50 percent, any filter
gamma = 0              # -50..100, any filter
reduce_motion = auto   # auto (as the system is set) | on | off
volume = 70            # 0..100 -> SIMEARTH_VOLUME
mute = off             # -> SIMEARTH_MUTE
mute_minimized = off   # silence while the window is minimized
speech = off           # read Lovelock's menus aloud (docs/SPEECH.md)
speech_rate = 0        # -10..10
audio_device = default # saved by the Output device page
audio_latency = normal # low | normal | high | very-high
gain_adlib = 100       # 0..200 percent; also gain_speaker, gain_covox, gain_tandy
balance = 0            # -100 left .. 100 right
mono = off             # same sound on both sides
limiter = off          # keep loud peaks from clipping
speaker_tone = authentic # authentic | softened | low-pass (PC speaker mode only)
speaker_cutoff = 2000  # 500..8000 Hz, for low-pass
save_backups = on      # -> SIMEARTH_SAVE_BACKUPS (save_backups/save-backups)
autosave = off         # also autosave_minutes, _years, _quit, _slots (docs/AUTOSAVE.md)
save_recovery = on     # after a crash, offer newer copies (docs/RECOVERY.md)
open_files = on        # load dropped files and --open FILE (docs/OPEN_FILES.md)
recent_files = on      # list planets saved or loaded last
start_with = title     # title | last | recent planets (restart required)
sound = auto           # auto | config | adlib | sb | pc | covox | tandy | none
substitute_resources = off # -> SIMEARTH_SUBSTITUTE_RESOURCES (restart required)
enhance = guest-trace  # opt-in enhancement list (default off; docs/ENHANCEMENTS.md)
map_inspector = pointer # off | pointer | pinned (docs/MAP_INSPECTOR.md)
pause_while_open = off # stop time while a Lovelock page is open
pause_unfocused = off  # stop time while another window is active
pause_minimized = off  # stop time while the window is minimized
map_undo = off         # undo land edits, experimental (docs/MAP_UNDO.md)
event_log = on         # list the game's notices (docs/EVENT_LOG.md)
event_toast = off      # show new events for a moment
checklist = off        # list of first things to try (docs/GUIDE.md)
screen_cards = off     # explain each game window once (docs/GUIDE.md)
goals = off            # goals for a Random World (docs/GUIDE.md)
screenshot_format = png # png | bmp (F12 files)
ui_contrast = auto     # auto | normal | high (docs/OVERLAY.md, "Accessibility")
ui_text_size = auto    # auto | normal | large
language = en          # auto | en | de (docs/LOCALIZATION.md)
game_dir = C:\path\to\SimEarth   # used only when --game-dir/SIMEARTH_DIR absent
exe = C:\path\to\SIMEARTH.EXE    # fallback when --exe absent (restart required)
save_dir = C:\path\to\saves       # folder for planets only; may be synced
mouse_wheel = on       # wheel scrolls game windows and zooms the Edit map
pointer_speed = 100    # 25..400 percent of the system's speed
pointer_acceleration = off # faster movements go further
pointer_halo = off     # ring around the game's pointer
pointer_size = normal  # normal | large | huge
gamepad = on           # use connected gamepads (docs/GAMEPAD.md)
gamepad_speed = 100    # 25..300 percent, pointer speed
gamepad_deadzone = 20  # 0..60 percent of a stick's travel
sticky_modifiers = off # Shift, Ctrl, Alt stay down for the next key
toggle_right_click = off # right button stays down until the next click
drag_lock = 0          # ms; left button stays down once held this long
double_click = 0       # ms for a double-click; 0 = the game's own limit
key_repeat = 0         # 0..30 per second in the game's text fields
key_repeat_delay = 500 # 100..3000 ms before a held key repeats
keymap = C:\path\to\keys.map     # optional host key remap file
```

`substitute-resources`/`substitute_resources` and `exe` are also accepted
(alongside the existing case-insensitive key aliases).  Blank lines and
`#`/`;` comments are ignored; UTF-8 BOM, CRLF/LF and optional single/double
quotes around values are handled.  The generated default file contains the
supported keys commented out (including a note about the settings overlay), so
a first run still uses the built-in defaults unchanged.  `game_dir` is a safe
fallback; the overlay (`docs/OVERLAY.md`) is the explicit opt-in writer of
changed settings to this file (comments/unrelated keys preserved).  Apart from
that, only the `window_state` line is written automatically (see
[Remembered window](#remembered-window)); the last game folder is not.  Changing the
volume of a chosen output device writes `device_volumes` instead of `volume`
([AUDIO.md](AUDIO.md#10-volume-of-each-output-device)).

`save_dir` moves your planets only, so it can be a
[synced folder](CLOUD_SAVES.md).  Quick-saves, backups, screenshots, logs and the rest
of `work/` go to `data` beside the prefs file.  `--data-dir` moves everything and
turns `save_dir` off.  The folder
must exist, be writable and be outside the game folder.  Otherwise Lovelock stops
with exit code 2 and an [error page](CRASH.md#error-page-issue-27), where you can
choose another folder or try again.  It never saves somewhere else by itself.
Without `save_dir`, everything goes to the current folder, unless that is the
[game folder](#started-in-the-game-folder).

## First-run setup

When nothing says where SimEarth is, Lovelock asks in a window before it starts
(`src/recomp/host/page_setup.c`):

1. **Your SimEarth folder.**  Choose it, drop it (or `SIMEARTH.EXE`) on the
   window, or type or paste its path.  The page lists the ten files the game needs
   and says which are missing or damaged.  Next works once all of them pass the
   same checks as at startup.
2. **Saves.**  Lovelock suggests the current folder, or `data` beside the prefs
   file if saves cannot go there.  **Copy old saves** copies the complete `.pla`
   files of a folder you choose, or drop one save or a folder on the page.  It never
   replaces a file and leaves the originals alone.  Files that cannot be copied are
   named and do not stop setup.

**Start SimEarth** saves `game_dir` and `save_dir` in the prefs file and starts the
game; later starts skip setup.  An `exe` line there is removed, because it could
start a different copy.  Before that button nothing is saved or copied, and Quit,
Escape or closing the window ends Lovelock with exit code 0.  Nothing is ever
written to the SimEarth folder, and Lovelock never searches your PC for it.

To see setup again, clear **Game dir** on the Advanced tab of the settings (Ctrl+F9) and restart.

Setup does not open when:

- `--game-dir`, `SIMEARTH_DIR` or prefs `game_dir` names a folder.  If that folder
  is wrong, the [error page](#error-page) opens instead.
- Lovelock was started by RecompLauncher or the setup program's `--play`, which
  always name the folder.
- On Linux and macOS, the current folder has `SIMEARTH.EXE`.  It is used, but only
  after the question below.
- The run is headless, has a watchdog or uses scripted input.  It then prints an
  error and ends with exit code 1.

### Started in the game folder

Without a save folder, Lovelock writes to the folder it was started in.  If that is
the game folder or a folder in it, only the second page opens at the start and says
why.  It does not matter whether the game folder comes from `--game-dir`,
`SIMEARTH_DIR`, the prefs file, the error page or F9.  **Start SimEarth** saves your
choice as `save_dir`, so it asks once; Quit ends Lovelock with exit code 0.

- Planets and quick-saves that are already in the game folder stay there.  The page
  says where they are, and **Copy old saves** can copy them.  Quick-saves in
  `work/quick` are copied to the same slots in the data folder.
- If the prefs file is in the game folder too, it is not written, and the page
  comes up at every start.
- With `--data-dir`, `RECOMPLAUNCHER_DATA` or `LOVELOCK_DATA` it never opens.
- If SimEarth is not in the named folder, the error page opens instead.  The log and
  crash report then go to `data` beside the prefs file.
- Headless, timed and scripted runs cannot ask.  They still write to the current
  folder, so start them somewhere else or pass `--data-dir`.

Folder windows on Linux need zenity or kdialog; dropping and typing work without
them.

## Safe mode and recovery

If Lovelock no longer starts, or starts with a picture you cannot use, add
`--safe-mode`:

```powershell
Lovelock.exe --safe-mode --game-dir "C:\path\to\SimEarth"
```

1. The game opens in a 1x window (640x350) with every setting at its default.
2. Press **Ctrl+F9** and choose **Reset this tab** (Display is the first tab) or
   **Reset all settings**.
3. Choose **Save reset**, then **Restart game...**.  The game starts normally
   again.

With a RecompLauncher or standalone build, use
`Lovelock --play <data>/build --data=<data> --safe-mode`, where `<data>` is the
Lovelock data folder.  On macOS, quit the game first, then run
`open build/macos/Lovelock.app --args --safe-mode` with the path of your app.  On
Wii U there is no way to pass the option: delete the prefs file from the SD card
instead ([location](WIIU.md#writable-data-layout)).

What safe mode does:

- It ignores the host prefs file and the environment variables of all settings,
  so a damaged, unreadable or out-of-date file cannot stop it.  The first problem
  found in the file is printed.
- `game_dir`, `exe` and `SIMEARTH_DIR` still count, because the game cannot start
  without its files.  If one of them is wrong, pass `--game-dir` or `--exe`.
- `save_dir` counts too, so your planets are where you expect them.  If that folder
  cannot be used, safe mode starts anyway.  A page over the game and the console
  name the folder it uses until you close the game: `data` beside the prefs file, or
  the one Lovelock was started in if that cannot be written.  The setting stays as it
  is.
- Other command line options still apply, so you can try one setting at a time:
  `--safe-mode --scale 2`.  A wrong option still exits with code 2.
- It never changes or creates the prefs file unless you choose **Save reset**.
  Changes made in the settings last until the game closes, and settings that need
  a restart cannot be changed.
- [Host shortcuts](#host-shortcuts) have their default keys.  The shortcuts file is
  neither read nor written, so changes to them also last until the game closes.
- The [remembered window](#remembered-window) is neither used nor changed.  **Save
  reset** for the Display tab or for everything also forgets it.
- It does not touch `SIMEARTH.CFG`, the game folder or your saves.

**Save reset** removes the saved values you asked to reset.  Lines that would
still stop a normal start, such as an unknown key, a bad value or a missing keymap
file, are kept as comments that begin with `# disabled by safe mode:`.  Everything
else in the file stays.

**Restart game** starts in safe mode again until a reset was saved, and normally
afterwards.  If you reset only one tab, a bad value on another tab comes back; use
**Reset all settings** then.

If it still does not start:

- *The reset could not be saved,* for example because the file is read-only: the
  message gives the reason, and the game stays in safe mode.  Fix or delete
  the prefs file by hand ([location](#host-prefs-file)), or use another one with
  `--prefs FILE`.
- *It works in safe mode but not after the reset:* check the `SIMEARTH_*`
  environment variables.  Safe mode ignores them, but a normal start does not.
- *The game reports a bad `Display Mode` or `Sound Mode`:* that is the game's own
  configuration.  Set `Display Mode: E` and `Sound Mode: I` in `SIMEARTH.CFG`.
  Lovelock never edits that file.

`tools/safe_mode_test.py` (27 headless cases) covers all of this except how the
window looks on a real desktop.

## Keyboard layout handling and host key remapping

Real OS keyboard input now composes the guest BIOS AX word as
`set1_scan << 8 | cp437_ascii` from two consistent pieces:

- the **physical** IBM PC set-1 make code for the key position (Windows
  `WM_KEYDOWN` `lParam` scan code with `MapVirtualKey` fallback; SDL2
  `SDL_Scancode` USB-HID usage mapped through `src/recomp/keymap.h`), so
  guest hotkey scan-code tables do not move when the host layout changes;
- the **translated text** from the host keyboard layout, Shift, Caps Lock and
  AltGr state (`WM_CHAR`/`WM_SYSCHAR` on Win32, `SDL_TEXTINPUT` UTF-8 on
  SDL2), converted from Unicode to the DOS CP437 byte the 1990 game renders.

Modifier keys (left/right Shift, Ctrl, Alt, Caps/Num/Scroll Lock) are
forwarded as guest make/break edges so BDA `0040:0417` shift flags stay
accurate.  Alt is deferred until a non-host-shortcut key uses the chord, so
Alt+Enter still never leaks Alt or Enter to the guest while guest Alt+letter
chords still see Alt before the letter.  A key's make waits briefly for the
character event while the release still uses the same physical scan; dead
keys (`WM_DEADCHAR`) do not emit a spurious guest press.  Focus loss cancels a
pending make and releases every held make (including remapped keys and two
host keys mapped to the same guest scan) with a matching break edge.

Win32 and SDL2 use the same pure helper table in `src/recomp/keymap.h`:

- ASCII printable characters map unchanged; CP437 Latin-1 accented letters and
  symbols map to their CP437 bytes (e.g. `é` -> `82`, `ü` -> `81`, `ß` -> `E1`,
  `É` -> `90`, `ñ` -> `A4`, `Ç` -> `80`);
- common typographic quotes/dashes fold to ASCII; Latin-1 letters missing from
  CP437 fold to their base ASCII letter; other printable/combining or unknown
  code points map to `?` / are ignored;
- [host shortcuts](#host-shortcuts) are taken out before translation.

### Optional remap file

Default with no remap configured is unchanged.  A read-only text keymap file
can be selected with `--keymap FILE`, `SIMEARTH_KEYMAP=FILE`, or prefs
`keymap = FILE` (precedence above).  It maps a **physical host key** to a
guest AX word for real window input only; scripted `SIMEARTH_KEYS` /
`SIMEARTH_KEY_SCRIPT` hex AX tokens bypass the keymap and behave exactly as
before.

Format: one `host = guest` entry per line (same `#`/`;` full-line comment,
blank-line, UTF-8 BOM and CRLF/LF handling as prefs); up to 128 unique host
keys, last duplicate wins.

```ini
# Lovelock host key remap (real window input only)
# host physical A -> guest Enter (1C scan, 0D ascii)
A = 1C0D
# explicit hex scan -> scan:ascii
0x2C = 1C:0D
# named host key -> guest AX word
F1 = 3B00
# host digit name 9 -> guest Space
9 = 3920
```

Comments must be on their own line (like the host prefs file); inline comments
after a value are not stripped.

- **Host key**: a key name (`A`..`Z`, `0`..`9`, `SPACE`, `ENTER`/`RETURN`,
  `ESC`/`ESCAPE`, `TAB`, `BACKSPACE`/`BKSP`, `UP`, `DOWN`, `LEFT`, `RIGHT`,
  `HOME`, `END`, `PGUP`, `PGDN`, `INSERT`/`INS`, `DELETE`/`DEL`, `F1`..`F10`,
  `CAPS`/`CAPSLOCK`, `NUMLOCK`, `SCROLLLOCK`, `LSHIFT`/`SHIFT`/`RSHIFT`,
  `LCTRL`/`CTRL`/`RCTRL`, `LALT`/`ALT`/`RALT`) or a physical PC set-1 scan code
  written `0xNN` or as two hex digits (`2C`, `0A`).  Single letters always mean
  the letter key, so use `0x0A` (not `A`) for scan code 0x0A.
- **Guest AX word**: hex `SSAA` (1-4 hex digits, optional `0x`, e.g. `1C0D` or
  `0x1C0D`), `SS:AA` with scan and ASCII bytes, or a bare `SS` scan (1-2 hex
  digits <= `0x7F`, ASCII 0), matching scripted-key token rules.  Scan must be
  `01..7F` (make code; break bit 7 is not allowed) and ASCII `00..FF`.
- **Errors**: a missing/unreadable file or invalid host key/guest word/scan,
  missing `=`, overlong line, or >128 entries prints
  `error: <path>:<line>: ...` and exits 2 **before** booting.  An empty file is
  valid (0 entries).  A relative path is resolved from the process cwd; the
  file is never written or resolved inside the game directory specially.
- Remaps apply to real Win32/SDL2 input for both make and matching release;
  [host shortcuts](#host-shortcuts) are still intercepted by physical key
  before the remap table.  Scripted input and headless tests ignore the map.

Trace lines (with `SIMEARTH_TRACE=1`): `[HOST] keymap=<path|-> entries=N`
(always printed with the host settings line), `[HOST] keymap host=NN ax=SSAA`
when a real key hits a remap entry, and `[HOST] key pending scan=NN ascii=AA
id=...` for translated printable keys.

## Host shortcuts

| Function | Default |
|---|---|
| Open or close the [Lovelock menu](OVERLAY.md#menu) | F9, and always Ctrl+Shift+F9 |
| Open or close settings | Ctrl+F9 |
| Toggle fullscreen | F11, Alt+Enter |
| Save a screenshot | F12 |
| Copy the last screenshot | Ctrl+F12 |
| Show the last screenshot | Shift+F12 |
| Open or close the [reference](OVERLAY.md#reference-page) | Ctrl+F2 |
| Pause or resume | Pause |
| Slower, faster | Ctrl+F6, Ctrl+F7 |
| Turbo while held | F10 |
| Quick-save to slot 1, 2, 3 | Ctrl+1, Ctrl+2, Ctrl+3 |
| Quick-load slot 1, 2, 3 | Ctrl+Shift+1, Ctrl+Shift+2, Ctrl+Shift+3 |
| Undo, redo a land edit ([off by default](MAP_UNDO.md)) | Ctrl+Backspace, Ctrl+Shift+Backspace |
| Left and right mouse button, Cancel, Edit and Map window | on a [gamepad](GAMEPAD.md) only |
| [Read menus aloud](SPEECH.md) on or off | Ctrl+F10 |
| Read this page again | Ctrl+Shift+F10 |
| [Hold or let go of the left or right button](ACCESSIBILITY.md#mouse-buttons) | none |

**Speed shortcuts** use the game's own Speed menu.  Slower and faster step through
Slow, Moderate, Fast, Ultra Fast and Uncapped; while paused they choose the speed to
resume at.  Turbo runs Uncapped until you let go, then returns to the speed or pause
from before.  A speed picked in the menu, or the pause key, ends turbo.  A short
message at the top shows the result; it is never in screenshots or saves.  The
shortcuts need a planet, and do nothing while a game dialog is open.

**Quick slots** save and load without the game's dialogs.  If you edited the planet
or time has passed since you last saved or loaded, Lovelock asks before it loads
another; Enter and Esc both keep the current planet.  Slots are ordinary planet
files, `work/quick/slot_1.pla` to `slot_3.pla` in the data folder, so Load Planet
can open them too.  Saving to a slot replaces it, and the old one is backed up like
any other save.  After a quick-load, Save Planet asks for a name.  While a menu or
dialog of the game is open, a request waits 1.5 seconds and then gives up with "Not
available right now".

**Closing with unsaved progress.**  The close button, Alt+F4 and **Restart game** ask
first if you edited the planet or time has passed since you last saved or loaded.
**Save** writes to the file you last saved the planet to or loaded it from, after
backing it up; without one, the Save dialog opens with the planet's name.  The game
closes only once the save is complete.  **Cancel**, Enter and Esc keep playing.
File > Quit asks in the game's own way.  On macOS, Cmd+Q closes without asking.  Runs without a window or driven by an input
script never ask; `SIMEARTH_ASK_BEFORE_CLOSE=1` or `0` overrides that for tests.

To change them, open the settings, go to the **Input** tab and choose **Keyboard
shortcuts...**.  Each function can have two shortcuts and one
[gamepad](GAMEPAD.md#settings) button.  A shortcut is a key or the middle or a side mouse
button (`Mouse:Middle`, `Mouse:Back`, `Mouse:Forward`); by default no mouse button is used.

| Key on that page | Does |
|---|---|
| Up/Down, Left/Right | choose a function and one of its shortcuts, or its gamepad button |
| Enter | change it: press the new keys, or Esc to keep the old ones |
| Delete | clear it |
| Backspace | reset the function to its default |
| Esc, F9 | back to the settings, or to the game |

The mouse works too: click a shortcut to change it, or use the buttons.

- **Conflicts.**  Lovelock asks before it takes a key from another function or from
  the game.  It reads the game's two key tables: one for the pointer and view
  (arrows, Home, End, PageUp, PageDown, keypad 5, Insert, Delete, Space, F1, Ctrl+P,
  Ctrl+A, Ctrl+Z, keypad + and -) and one for menus (F2 to F8 and Alt with F, W, M, G,
  O, S or D open a menu; 0 to 3 set the speed; Ctrl with N, S, L, E, M, O, G, H, R, T,
  U, D or X runs a command).  It also treats every key that types a character, plus
  Enter, Tab, Backspace and the like, as used by the game.  With a `--keymap`, it
  checks the key the game would receive.
- **Not allowed:** Esc, Alt+Tab, Alt+F4, the left and right mouse button, and modifier or lock keys on their own.
- **Profiles** are named sets of shortcuts, eight at most.  Select the Profile row,
  then Left/Right switches, Enter makes a copy under a new name or, with
  the **Ready-made** button, a [ready-made one](ACCESSIBILITY.md#ready-made-profiles) for one hand, only a keyboard
  or only a mouse, Delete deletes and
  Backspace resets all shortcuts in it.
- **Extra modifiers.**  F9, F11, F12 and Enter also work with more modifiers held
  than the shortcut has, so Shift+F11 is F11, unless that is a shortcut of its own.  Other keys need an exact match.
- **Keyboard layouts.**  A shortcut belongs to the physical key.  The page shows the
  character your layout prints on it; the file uses the US name.

**If you lock yourself out:** Ctrl+Shift+F9 opens the menu in every profile
and cannot be given to anything else.  Deleting the shortcuts file also restores
all defaults.

**File.**  Changes are saved at once next to the prefs file: `host.ini` has
`host.shortcuts.ini`.  The file does not exist until you change something, and it
lists only what differs from the defaults.

```ini
version = 1
profile = default

[default]
fullscreen = F4, Alt+Enter
screenshot = none
```

A key Lovelock cannot use is reported at startup and skipped; if a line has no
usable key, that function keeps its default.  Functions, keys and devices this
version does not know, such as ones from a newer one, stay in the file until
you reset the function.  If the whole file is
damaged or from a newer version, the defaults apply and the file is left alone;
the next change you make moves it to `host.shortcuts.ini.bad`.

Shortcuts and `--keymap` are separate: a shortcut is taken first, and the keymap
only changes keys on their way to the game.  Only the
settings, fullscreen and screenshot defaults work that way.  For any other shortcut,
a default key that your keymap changes stays with the keymap until you assign it.  Scripted game input (`SIMEARTH_KEYS`,
`SIMEARTH_KEY_SCRIPT`) skips both.  With `SIMEARTH_TRACE=1` each use is logged as
`[HOST] action id=<id>`.

To add a function, see
[ADDING_FEATURES.md](ADDING_FEATURES.md#49-host-shortcut).

## Top menu click behavior

The guest's top menu-bar dropdown loop (`fn_0CF97` -> `fn_0D0F3`) opens on a
mouse press, but when the left button is still down as the loop starts it
enters press-drag mode and a normal click closes the dropdown on release
(unlike keyboard Space/Enter, which opens it sticky).  `runtime16.c` now
clears the held-left bit in the guest mouse state when the dropdown loop
starts with the pointer still in the menu bar, and masks the button bit in
mouse callbacks/INT 33h state while the click stays in that bar.  A click of
any duration therefore leaves the dropdown open; moving out of the bar while
still held restores the real held state so press-drag-release item selection
works unchanged.  Escape or clicking outside closes a sticky dropdown.

## Filter, aspect and scaling

Three settings change how the finished picture is shown.  In the settings (Ctrl+F9)
Filter is on the Picture tab and the others are on Display.  They take effect at once.  The defaults look exactly like
before they existed, and none of them changes saves, screenshots or snapshots.

- **Filter** (`display_filter`): `nearest` shows exact, hard pixels.  `sharp`
  keeps hard pixels but evens out their size when the window is not a whole
  multiple of the game.  `crt` adds scanlines and a faint colour mask; it needs a
  scale of at least 2x.  You can [tune it](#tuning-the-picture).
- **Aspect** (`display_aspect`): `square` is the default.  `4:3` makes pixels
  taller, as on a monitor of the time, so a 2x window is 1280x960 instead of
  1280x700, or as large as the screen allows.  `stretch` fills the window or screen whatever its shape.
- **Scaling** (`display_scaling`): `auto` fills a window, and in fullscreen uses
  the largest whole-number size.  `integer` uses whole-number sizes in a window
  too.  `fit` uses the largest size that keeps the aspect.  It has no effect with
  `stretch`.

Unused space is black.  How it works, what it costs and a visual checklist are in
[VIDEO.md](VIDEO.md) section 6.

### Colour sets

**Colours** (`palette`) on the Picture tab replaces the game's 16 colours on screen:

- `protanopia`, `deuteranopia` and `tritanopia` make colours easier to tell apart for
  people with that kind of colour blindness.  Protanopia and deuteranopia are the two
  red-green kinds; if you do not know yours, try both.
- `high-contrast` makes text stand out more from its background.
- `original` brings back the exact colours of the game.

The row shows the game's colours above those of the set, and the game behind it
changes at once.  Saves, screenshots and snapshots keep the game's colours.  The map
viewer and history charts work without colours: every kind of land and every line also
has its own pattern and name.  [VIDEO.md](VIDEO.md#color-sets) says how the
sets were made and checked.

### Tuning the picture

The Picture tab has seven more settings.  They change the picture at once, and the
game is not dimmed behind that tab, so you can see what you do.  **Reset this tab** puts
them back, and so does **Reset display** on the error page.

| Setting | Values (default) | Effect |
|---|---|---|
| Scanlines (`crt_scanlines`) | 0 to 100 (40) | Dark lines between the rows; the rows get a little brighter to make up for it |
| Colour mask (`crt_mask`) | 0 to 100 (20) | Red, green and blue stripes |
| Softness (`crt_softness`) | 0 to 100 (100) | How much pixels blend into their neighbours |
| Curvature (`crt_curvature`) | 0 to 100 (0) | A bent screen; clicks land on what you see under the pointer |
| Dark edges (`crt_vignette`) | 0 to 100 (0) | Darker towards the edges |
| Brightness (`brightness`) | -50 to 50 (0) | Percent above or below normal |
| Gamma (`gamma`) | -50 to 100 (0) | Lightens or darkens middle tones; black and white stay |

The first five need the `crt` filter, and 0 turns each of them off.  With all five at
0, `crt` is the same as `sharp`.  Scanlines and mask also need a scale of at least 2x.
Brightness and gamma work with every filter.  Lovelock's own pages do not change.
Curvature is slow on very large windows ([cost](VIDEO.md#fine-controls)).

### Reduced motion

**Reduce motion** (`reduce_motion`), the last setting on the Picture tab, is for people
who are distracted or made unwell by moving things on screen.  When it is on:

- the sound level meters on the Audio tab are not shown.  The volume meter also turns red
  when the sound is too loud and distorts, so that warning is missing too;
- short messages in the status line stay for at least 4 seconds;
- if new events are shown there ([event log](EVENT_LOG.md)), they come at least 30 seconds
  apart, and only the newest of those that waited is shown.  The log itself still lists
  every event at once.  Errors, questions and other messages never wait for this.

`auto`, the default, follows the system when Lovelock starts and when the setting is
changed:

| System | Followed setting |
|---|---|
| Windows | Settings > Accessibility > Visual effects > Animation effects |
| KDE Plasma | Animation speed at "Instant" |
| Other Linux desktops | `gtk-enable-animations` in `~/.config/gtk-4.0/settings.ini` or `gtk-3.0` |
| GNOME, macOS, Wii U | not detected: choose `on` |

If the system does not ask for less motion, or Lovelock cannot tell, `auto` changes
nothing.

It never changes the game: its own animations, such as the turning globe, its speed,
sound and saves stay the same.  To calm the game, use its own menus, for example a
slower speed or the Globe window closed.  Lovelock's pages have no sliding or fading,
and the CRT filter does not flicker or move, with this setting or without.

## Window scaling, virtual workspace and fullscreen

- **Initial DOS-scale presentation:** the interactive window opens at the
  active video mode's native size times its base integer scale (sizes here are
  for a monitor at 100%; see [Monitor scaling](#monitor-scaling)).  For mode E
  640x350: default `auto` is 2x when it fits the desktop work area else 1x
  (`1` = 640x350, `2` = 1280x700, `3` = 1920x1050), and `fit` uses the largest
  integer scale fitting the work area capped at 16.  Alternate display modes
  V/e/M/m/H still open from their own native size.  Headless runs and default
  startup keep the native 640x350 (or mode-native) guest framebuffer and BMP
  snapshots unchanged.
- **Resized windows expand the guest virtual EGA canvas, not the UI zoom:**
  resizing the window (or starting larger via `--scale 3`, `--scale fit`,
  `--fullscreen`, or on a large desktop) keeps the base UI scale (`2x` DOS
  presentation when the configured base scale is 2 or higher, or explicit
  `1x` when `--scale 1`/auto fallback selected it) and grows the virtual
  canvas computed from the client size.  The cyan header bar is redrawn across
  the full new top width, header buttons/menus/windows keep their DOS pixel
  size and top-left positions, and the extra right/bottom area becomes the
  gray desktop workspace (so more windows fit without magnifying text).
  Examples: 1280x700 -> 640x350 native canvas; 1600x900 -> 800x450 virtual
  canvas at 2x; `--scale 3` 1920x1050 -> 960x525 virtual canvas at 2x;
  fullscreen 1920x1080 -> 960x540 at 2x.  Odd client sizes round the virtual
  width down to a multiple of 8 pixels; windows smaller than native*base fall
  back to the native 640x350 canvas stretched into the client.
- **EGA limits:** the guest virtual canvas is constrained by the 4-plane
  64 KiB EGA framebuffer (`stride * height <= 65536`, stride <= 255, width
  multiple of 8 and <= 2040) and a height limit of 650.
  If a client is so large that the base-scale virtual canvas exceeds those
  limits, the integer physical scale is raised until the canvas fits (e.g.
  3840x2160 -> 960x540 virtual canvas at 4x physical scale).
- **Live resize behaviour:** `src/main.c` recomputes the virtual resolution on
  every Win32 `WM_SIZE`, SDL2 size event, overlay scale/fullscreen change and
  mode change, then updates the guest geometry globals (`DS:7FAA` width,
  `DS:7FAC` height, `DS:7FAE` stride, line table at `7FF4 + 2*y`) through
  `runtime_apply_virtual_resolution()`.  `src/recomp/video.c` migrates the
  current planar framebuffer into the new stride/height in place (so existing
  window pixels and open game windows stay put instead of shearing), fills the
  newly exposed right/bottom area with the desktop gray/cyan header, and moves
  the font/UI cache between plane offsets `0xA000..0xFFFF` and `+0x10000` when
  the canvas crosses the 64 KiB boundary; subsequent guest drawing uses the new
  virtual geometry.  Shrinking crops back to the smaller canvas.  The cursor, window
  dragging and clipping follow the new size immediately, and the guest repaints
  its desktop as soon as its event loop is idle, so cropped windows come back
  in full when the window grows again.  Dialogs open in the middle of the
  enlarged canvas; resizing while one is open scales the picture until the
  dialog closes, then the canvas changes size.
- **Mouse mapping:** window client coordinates map to the active virtual guest
  pixel grid (`g_ui_w`/`g_ui_h`) in `src/main.c`, and `runtime16.c`
  `mouse_map_coords()` normalizes against the active video size into the
  guest's INT 33h device range (guest sets it to virtual width/height - 4), so
  header buttons stay clickable at the same logical positions and far-workspace
  clicks/globe drags map correctly.
- **`--fullscreen` / Alt+Enter / F11:** `--fullscreen` starts fullscreen;
  **Alt+Enter** and **F11** toggle it at runtime and are swallowed by the host
  (never delivered to the guest; on Win32 the Alt make is also deferred/dropped
  for pure Alt+Enter so no part of the shortcut leaks, while guest Alt+letter
  chords still see Alt before the letter).  Win32 fullscreen saves the previous
  style/exstyle/window placement and uses a borderless `WS_POPUP` window
  covering the current monitor (`rcMonitor`), restoring the previous
  style/rect on exit.  SDL2 fullscreen uses
  `SDL_SetWindowFullscreen(SDL_WINDOW_FULLSCREEN_DESKTOP)` and restores the
  scaled windowed size on exit.  While the window is remembered, leaving
  fullscreen brings back the last window size instead.  Both backends present with nearest-neighbor
  pixels and, in fullscreen, center the largest integer multiple of the active
  virtual canvas with black letterbox bars; mouse mapping goes through that
  centered rectangle to virtual guest pixels.  Windowed rendering maps the
  client rectangle to virtual pixels (exact 2x/1x at integer sizes) and uses
  nearest-neighbor presentation.
- **Guest framebuffer/PCX snaps:** `File -> Snapshot` PCX output and headless
  BMP snapshots still reflect the active guest canvas (640x350 default, or the
  larger virtual dimensions while a window is enlarged); host scaling does not
  modify guest framebuffer contents.
- **Test hooks:** `SIMEARTH_VIRTUAL_RES=WxH` forces the virtual canvas on video
  mode set (validation still falls back to native for invalid sizes);
  `SIMEARTH_VIRTUAL_SCRIPT="ms:WxH;..."` applies timed virtual resizes on guest
  poll points for headless coverage (used by the `virtual_resize` and
  `virtual_workspace` playtests).
- **OS mouse pointer:** hidden while it is over the game client area (Win32
  `WM_SETCURSOR` on `HTCLIENT`; SDL2 transparent window cursor), because the
  guest draws its own software cursor in the framebuffer.  Window-frame and
  resize-border cursors keep their normal appearance.
- Frame/cursor presentation is paced to the active host display's refresh rate
  (SDL2 `SDL_GetCurrentDisplayMode`, Win32 `EnumDisplaySettings` for the
  window's monitor with a `VREFRESH`/60 Hz fallback) instead of a fixed
  33 ms/30 Hz poll.  Deadlines advance in whole refresh periods (resyncing after
  a stall) and mode/monitor changes are re-queried once per second, so the
  guest's software cursor updates in step with the display and does not trail
  the host pointer.
- **Validation note:** agent sessions cannot drive visible windows per
  repository rules; pure geometry tests (`ui_geometry.h` including
  `ui_virtual_res_for_client`), `video_selftest.c` canvas migration checks,
  `runtime_selftest.c` virtual-mode/INT 10h/INT 33h checks and the headless
  `virtual_resize`/`virtual_workspace` playtests cover the feature.  Real interactive resize/
  fullscreen behaviour should be rechecked with the manual desktop checklist
  in this repository when run on a desktop.

## Monitor scaling

`scale` counts pixels of a monitor at 100%.  With a higher scaling in the system
settings each game pixel gets more screen pixels, always a whole number:

| Monitor | `scale = 1` | `scale = 2` or `auto` | `scale = 3` |
|---|---|---|---|
| 100% | 1 | 2 (1280x700) | 3 |
| 125% | 1 | 2 (1280x700) | 4 |
| 150% | 1 | 3 (1920x1050) | 4 |
| 175% | 2 | 3 (1920x1050) | 5 |
| 200% | 2 | 4 (2560x1400) | 6 |
| 300% | 3 | 6 (3840x2100) | 9 |

- `auto` takes a smaller number if the window would not fit, such as 2 on 1920x1200
  at 150% on Windows.  At 100% on Linux and macOS it does not look; `fit` depends only on the free space.  Above 100% title bar and borders
  count too, and on Windows a first window opens completely inside the work area.
- **Moving to a monitor with another scaling**, or changing the scaling while
  playing, resizes the window by the same steps.  The game's workspace stays the
  same, and moving back gives the old size.  On Windows, a window you resized
  shrinks if it would not fit.
- F9 pages, the map viewer, filters, the pointer and the wheel all use the screen
  pixels.  Screenshots (F12) show the game's own pixels and do not depend on it.
- On Windows both builds are per-monitor aware (version 2, Windows 10 1703 or
  later; older versions use one scaling for all monitors).  On macOS the picture is
  now drawn in Retina pixels instead of being enlarged by the system.  X11 has no
  scaling per monitor, so nothing changes there.
- **Wayland:** the packaged Linux programs use X11 through XWayland if they can, where
  the desktop may enlarge the picture and blur it.  Start them with
  `SDL_VIDEODRIVER=wayland` for a native window, which has the screen's own pixels and
  follows each monitor's scaling.  Without XWayland they open one by themselves.
  It works in Sway and Weston tests without a screen, at 100, 125, 150 and 200%
  ([TESTING.md](TESTING.md#native-wayland-without-a-desktop)); nobody has tried it on a
  real desktop.  At 150% some compositors blur the rows slightly, because the window's
  height cannot be a whole number of both pixels and desktop units.
- Code: every conversion is in `src/recomp/host/host_dpi.c`, every
  window size in `window_size.c` next to it.  `SIMEARTH_UI_DPI=144`
  acts as if every monitor were at 150%, and
  `SIMEARTH_UI_MONITORS="0,0,2880,1800,144;2880,0,1920,1080,96"` simulates monitors
  (x, y, width, height, dpi), for tests.

### Manual check with scaled monitors

Tests simulate the scaling; nobody has checked this on real monitors yet.  Use two
monitors with different scaling, such as 100% and 150%, on Win32 GDI and SDL2.

1. Start with a new prefs file on each monitor: the size matches the table, the
   picture is sharp, and buttons react exactly where you click, in all four corners.
2. Drag the window to the other monitor and back, slowly and also stopping halfway.
   It changes size once, does not flicker between two sizes, stays under the pointer,
   and returns to the old size.  Repeat with a window you resized.
3. Move it with Win+Shift+Arrow instead, there and back: windowed, maximized and in
   fullscreen (F11).  Fullscreen covers the new monitor.  Then leave fullscreen: the
   window has its normal size for that monitor.
4. This needs only one monitor.  Change the scaling in the system settings while the
   game runs, from 100 to 150% and back: the window gets the size in the table around
   the same center, and the old one again.  Repeat with a window you resized, and in
   fullscreen.  Close and reopen the game: the size is still the same.
5. Close the window on one monitor, change that monitor's scaling, reopen: it looks
   as large as before.
6. On each monitor open F9 and the map viewer, use the wheel, and try the CRT and
   Sharp filters: sharp text, and the pointer matches.
7. On macOS, move the window between a Retina and a normal monitor.
8. On a Wayland desktop (GNOME and KDE differ), start the packaged game with
   `SDL_VIDEODRIVER=wayland`, at 100% and at a fractional scaling.  Look for: a title
   bar with its buttons; a sharp picture; smooth motion; resizing at the edges and by
   snapping to half the screen; F11 there and back; the wheel or touchpad; typing with
   your keyboard layout, also after Alt+Tab; copying a screenshot with Ctrl+F12; a file
   window that opens in front of the game; dragging to a monitor with another scaling;
   the right icon in the task bar; no change after the PC slept.

## Remembered window

On a clean close, Restart game included, Lovelock saves the window's monitor,
position, size, and whether it was maximized or fullscreen.  The next start opens
it the same way.  The first start is unchanged: default size, position chosen by
the system.  Turn it off with **Display > Remember window** in the settings,
`remember_window = off` or `--no-remember-window`.

**What wins**, highest first:

1. `--scale`, `--display-aspect`, `--fullscreen` and `--windowed`.  The first two
   keep the remembered position.
2. A `scale`, `display_aspect` or `fullscreen` setting that changed since the state was saved, so
   editing the prefs file or using a launcher still works.
3. The remembered state.
4. The `scale`, `display_aspect` and `fullscreen` settings.

**One-off options are not remembered.**  In a session started with one of the
options in step 1, only what you change yourself is saved, such as moving or
resizing the window or pressing F11.  Everything else keeps its remembered value,
and if you change nothing the saved line is not touched.

**Changed monitors.**  The window follows its monitor when displays are
rearranged.  If the monitor is gone, it opens on the one it overlaps, else on the
primary one.  The title bar and the whole picture are moved into the area without
taskbars, and a window you resized shrinks if it does not fit.  The default size
never shrinks; then at least the title bar is visible.  A window across two
monitors stays there if all of it is visible.

**Size and the game's workspace.**  A restored size works like dragging the
window to that size: a larger window gives the game a larger canvas (see
[above](#window-scaling-virtual-workspace-and-fullscreen)), not larger pixels.

Details:

- The state is one prefs line, `window_state = at=... size=... name=...`, in
  physical pixels of the client area.  It is separate from `scale` and
  `fullscreen`, which keep their own values and `[saved]` tags.  A damaged line is
  ignored and replaced on the next clean close.
- To start over, use **Reset all** or the reset of the Display tab in the settings.  After
  that, the window is remembered again once you move or resize it, or at the next
  clean close of a later session.  With **Don't save**, the saved state comes back
  on the next start, and nothing from the current session replaces it.
- The saved size is always that of the normal window, also when you close it
  minimized, maximized or fullscreen.
- Nothing is saved after a crash or a watchdog exit, without a prefs file, in
  safe mode, or in headless runs.  The last two do not use the state either.
- Resizes made by Lovelock itself are not taken for yours.  This includes any
  change within one second of opening the window, a video mode change or a
  fullscreen switch.
- The monitor's scaling is saved with the size (`dpi=144`), and the size is
  [converted](#monitor-scaling) if it is different at the next start.  A line from
  an earlier version has no `dpi`; its size is used unchanged.
- On Wayland programs cannot place their windows, so only size and fullscreen can
  come back.
- Code: decisions in `src/recomp/host/window_state.c` (no window-system
  calls), Win32 and SDL2 lookups in
  `src/recomp/host/window_place.c`.  A new feature that resizes the window calls
  `window_place_host_resized()`.

### Manual check on a real desktop

Automated tests never open a window.  Run these on Win32 GDI and SDL2 with two
monitors, ideally one left of the primary.  "Reopen" means close and start again
without options.

1. With a new prefs file the window has the usual size and place.
2. Move and resize it, then reopen: same place and size, and no drift after five
   more reopens.  Repeat for a window snapped to half the screen.
3. Repeat on the left monitor, and with the window across both.
4. Close it maximized, then minimized, then in fullscreen on the second monitor.
   Each time reopen, and leave fullscreen or restore: the normal size is back.
5. Close it on the second monitor, unplug or disable that monitor, reopen: all of
   it is visible on the other one.  Repeat after lowering the resolution, and after
   moving the taskbar to the top.
6. Swap the monitors' arrangement in the system settings and reopen.
7. Start with `--fullscreen`, close, reopen: a window as before.  Start with
   `--fullscreen`, press F11, close, reopen: a window.  Start with `--scale 1`,
   move it, close, reopen: the old size at the new place.
8. Restart game from the F9 menu reopens in the same place.  Repeat with Aspect set to 4:3,
   and after changing Aspect while in fullscreen: the window has the 4:3 size.
9. Turn Remember window off, move the window, reopen: usual size and place.
10. Repeat step 2 with `Display Mode: H` or `V` in a copy of `SIMEARTH.CFG`.
11. On Linux/X11, repeat step 2 and watch for drift by the height of the title bar.
    Also maximize the window, close it, reopen and restore it: the normal size is
    back.
12. Maximize the window, press F11 twice: it is maximized again and fills the
    screen.
13. On macOS, use the green button for full screen, close, reopen.  Known gap: SDL
    does not report this kind of full screen, so its size is probably saved as the
    normal one.  F11 is not affected.
14. Reset all in the settings, then press F11 and close: the next start is in fullscreen.

## Focus-loss input safety

On Win32 `WM_KILLFOCUS`/`WM_ACTIVATE(WA_INACTIVE)` and SDL2
`SDL_WINDOWEVENT_FOCUS_LOST`:

- every host-held guest key gets a synthetic guest break edge (scancode bit 7
  set), and the held-key table is cleared so a later OS key-up is ignored rather
  than sending a duplicate break;
- held real mouse buttons are released by queuing a zero-button state snapshot
  so the guest observes the button-up edge even if Windows/SDL never delivers
  it after focus loss.  (SDL2 may also synthesize its own key-up during focus
  loss; the guest still receives a break exactly once.)
- Host shortcuts are never entered into the held-key table, so they never produce
  guest edges.  A held one is released, and a shortcut being changed keeps its old
  key.
- Mute-on-focus-loss is available as the opt-in `mute-focus` enhancement
  (`--enhance mute-focus` / `SIMEARTH_ENHANCE=mute-focus` / prefs
  `enhance = mute-focus`).  It uses the same focus-lost/focus-gained events and
  leaves the user's mute alone; the default off path is unchanged.  See
  [ENHANCEMENTS.md](ENHANCEMENTS.md).  `mute_minimized` does the same for a
  minimized window ([AUDIO.md](AUDIO.md#mute-sources)).
- **Automatic pause.**  `pause_unfocused` and `pause_minimized`, both off by default,
  stop the planet's time while another window is active or while the window is
  minimized.  They use the game's own Pause, so sound goes on unless you mute it.
  Time goes on at your speed when the last reason to pause ends; a pause of your own
  stays, whether you made it before or meanwhile.  On some Linux desktops a
  program is not told that it was minimized; use `pause_unfocused` there.  How
  reasons are kept apart: [MENU_SPEED.md](MENU_SPEED.md#speed-control-from-the-host).

Trace evidence (with `SIMEARTH_TRACE=1`): `[HOST] focus-lost release
keys=N` (SDL2 may synthesize a key-up before `FOCUS_LOST`, so this host trace
can be absent on Linux while the guest break is still delivered once),
`[HOST] focus-lost release mouse buttons=0xM`, `[HOST] mouse button
...`, `[HOST] fullscreen=...`, `[HOST] prefs=... scale=... fullscreen=...
volume=... mute=... save_backups=...`, `[HOST] sound=...`,
`[HOST] keymap=... entries=...`,
`[HOST] keymap host=... ax=...`, `[HOST] key pending scan=... ascii=...`;
with `mute-focus` enabled, `[ENH] mute-focus focus=lost|gained ...`.

## F12 host screenshot

| Key | Action |
|---|---|
| F12 | save a new screenshot under `work/` |
| Ctrl+F12 | copy the last screenshot to the clipboard |
| Shift+F12 | show the last screenshot in its folder |

These are the default [host shortcuts](#host-shortcuts) and are never sent to
the guest, whose INT 09 hotkey table does not use F12.  F12 works during modal guest loops because the host
message pump runs there.  It does nothing while the F9 overlay is open.

- **Picture:** the guest frame from `video_render_rgb()`, the same source as
  `video_snapshot()`.  It has the guest canvas size (640x350 by default, larger
  when the window or fullscreen enlarges the canvas) and never contains the F9
  overlay or window scaling.
- **Name:** `work/screenshot_YYYYMMDD_HHMMSS.png` in local time.  Another
  screenshot in the same second gets `_02`, `_03` and so on.  Files are created
  exclusively, so an existing file is never overwritten.  With `--data-dir`,
  `work/` is under the data directory.  If `work/` is inside the original game
  folder, nothing is written and a message says so.
- **Format:** PNG by default.  `--screenshot-format bmp`,
  `SIMEARTH_SCREENSHOT_FORMAT=bmp` or prefs `screenshot_format = bmp` selects
  24-bit BMP.  Precedence is CLI > environment > prefs > default.  An empty
  environment value counts as unset; an invalid value exits 2 before booting.
- **Clipboard:** Ctrl+F12 works in every Windows build, SDL2 included
  (`CF_DIB`).  SDL2 has no image clipboard on other platforms, so there it
  prints a message and leaves the clipboard unchanged.
- **Folder:** Shift+F12 selects the file in File Explorer, or opens the folder
  with `xdg-open` on Linux.
- **Messages:** results are printed as `[HOST] screenshot ...`.  Failures, such
  as an unwritable folder, also go to `logs/lovelock.log` when a data directory
  is set.

The game's own File -> Snapshot PCX output and the scripted
`SIMEARTH_SNAP_MS`/`SIMEARTH_SNAP_SCRIPT` BMP files are separate and unchanged.
Headless runs have no hotkeys and never touch the clipboard or desktop; tests use
`SIMEARTH_UI_SCRIPT="ms:shot:save|copy|reveal"`.

The code is `src/recomp/host/screenshot.c` and the reusable encoder
`src/recomp/host/png_write.c`.  `tools/screenshot_test.py` covers both.  The
hotkeys, a paste into another program and the folder window need a manual
check on a real desktop.

## SDL2 and Win32 GDI on Windows

The Windows release and the default Windows builds use SDL2 for the window, keyboard,
mouse and gamepads.  **Gamepad support needs SDL2.**  Developers can still build the
older Win32 GDI window with `scripts\build.ps1 -Gdi` or `-DSIMEARTH_USE_SDL2=OFF`; it
has everything else.  No setting switches between them, and both use the same settings
file and saves.

The same code serves both: sound and sound device names (winmm), Windows' own file
windows, the crash window, the icon, F12 image copies, and the rules for window place,
size and monitor scaling.  What still differs with SDL2:

| | SDL2 | Win32 GDI |
|---|---|---|
| Picture | Direct3D, or SDL2's software renderer without it | GDI |
| Another monitor's scaling | Noticed at the next frame | `WM_DPICHANGED` message |
| Dragging out of the window | SDL2 holds the mouse for every button | Only for Lovelock's own pages |
| Window class, for scripts such as AutoHotkey | `SDL_app` | `LovelockWindow` |

SDL2 normally keeps the screen from turning off and ignores the click that brings a
window to the front.  Lovelock turns both off on Windows, as in the GDI window.  The
variables `SDL_VIDEO_ALLOW_SCREENSAVER=0` and `SDL_MOUSE_FOCUS_CLICKTHROUGH=0` bring
them back.

## Window title and icon

The title bar, taskbar and Alt-Tab show the running planet:

| State | Title |
|---|---|
| No planet yet, or the planet died of old age | `Lovelock` |
| Relative Date | `Lovelock - Mars, 12.4 Years - Fast` |
| Absolute Date | `Lovelock - Earth Modern, 4,500,001,990.3 Years - Paused` |
| Renamed planet | `Lovelock - Gaia (Venus), 12.4 Years - Slow` |

- The planet name, scenario, clock and speed come from guest memory through
  `src/recomp/host/guest_state.c` ([GUEST_ABI.md](GUEST_ABI.md#host-snapshot-guest_state)).
  The clock uses the same rules as the game's own title bar and follows
  Speed -> Relative/Absolute Date.
- The state is sampled at most four times a second, and the window title is set
  only when its text changes.
- Names are converted from CP437 to Unicode.  A name that contains a path keeps
  only its last part.  Titles that are too long end in `...`.
- There is no setting for this.  It never writes to the game's memory.
- With `SIMEARTH_TRACE` set, each change is logged as `[HOST] title="..."`,
  including in headless runs.

The icon is original project art generated by `tools/make_app_icon.py`.  Windows
builds embed `src/recomp/host/lovelock.ico` as icon resource 1, which Explorer
and the windows (`WM_SETICON`, both backends) use.  Elsewhere SDL2 builds pass the
64x64 pixels in `app_icon.h` to `SDL_SetWindowIcon`.  Packaging is described in
[RELEASE.md](RELEASE.md#application-icon).

Tests: `tools/host_title_test.py` (game-free; `--exe` also checks the icon
resource), and the `speed_dates` and `save_load_attempts` playtests.  How the
title and icon look on a real desktop has not been checked.

## Pointer speed and visibility

Four options on the Input tab of the settings (Ctrl+F9).  All work at once, and with
their defaults Lovelock does not touch the pointer.

| Setting | Effect |
|---|---|
| **Pointer speed** (`pointer_speed`) | 25 to 400 percent of your system's speed |
| **Pointer accel.** (`pointer_acceleration`) | fast movements go up to twice as far; comes on top of your system's own acceleration |
| **Pointer ring** (`pointer_halo`) | a white ring with black edges around the hot spot |
| **Pointer size** (`pointer_size`) | `large` is twice and `huge` three times the game's own pointer |

**Reset to defaults** in the settings resets them too.

**Speed.**  The game's pointer always sits where the system pointer is.  Lovelock
measures each movement of the system pointer inside the window, scales it, and puts
the system pointer at the result.  So clicks land where you see the pointer, every
edge can be reached and the pointer leaves the window as usual.  Fractions of a pixel
are kept.  Nothing is scaled while Lovelock's own pages are open, without the focus
or outside the window.  Where the system does not let a program move the pointer
(expected on Wayland), Lovelock prints one line and the speed stays the system's own.

**Ring and size.**  Lovelock reads the game's current pointer from its memory and
draws the ring and the enlarged copy over the finished picture, so they follow every
pointer shape, window size and filter.  They are not in the game's frame, F12
screenshots or saves.  They disappear when the game hides its pointer and while a
Lovelock page is open.  In video modes without 16 colours, and for a pointer that the game
draws by another routine, only the ring is available.

Code: `src/recomp/host/pointer_motion.c` (arithmetic) and `pointer_aid.c` (drawing),
connected in `src/main.c` by `ui_pointer_scale()` and `ui_pointer_aid()`.  Where the
game keeps its pointer is in [GUEST_UI.md](GUEST_UI.md#the-software-pointer).
Trace: `[HOST] pointer x,y -> x,y` per scaled movement.  Tests:
`pointer_motion_test.c`, `pointer_aid_test.c` and the `pointer_*` cases of
`tools/host_ui_test.py`, which use a simulated system pointer.  Speed 200 was also
checked once with real X11 pointer movement under Xvfb: every step was exactly doubled.

### Manual visual checklist

Not done yet; needs a real desktop, once with Win32 GDI and once with SDL2:

1. Turn on **Pointer ring**.  It is easy to see on ocean, ice, desert, black space, a
   white dialog and a menu bar, and does not flicker while the planet runs.
2. With **Pointer size** `large` and `huge`, the tip stays on the spot that a click
   hits, also at the right and bottom edges, in fullscreen and after resizing.
3. At speeds 25, 50, 200 and 400 the pointer moves smoothly, reaches all edges and
   can leave the window.  Dragging a game window and drawing in the Edit window work.
4. Alt+Tab away and back, and to a second monitor with another scaling: no jump.
5. F12 shows neither the ring nor the larger pointer.

## Mouse wheel

The wheel acts on the topmost game window under the pointer:

- **Help, Tutorial and the game's own Load and Save lists** scroll 3 lines per
  notch, but only while no window in front covers part of the text or scrollbar.
  Click one to bring it to the front.
- **Edit window map:** wheel up zooms in and wheel down zooms out.  The game has
  two map scales, and this is the same switch as Options -> Compress Edit Screen,
  including its check mark and what Save Options & Windows stores.

The wheel does nothing over other windows.  The Map and Globe have a single size.
It is also ignored during a click or while a window is being moved, while a menu is
open, and (except in Help) while a dialog in front blocks clicks.  While the F9 overlay is open, the
wheel scrolls the overlay instead.

To turn all of this off, use **Mouse wheel** on the Input tab of the settings (Ctrl+F9),
`--no-mouse-wheel`, `SIMEARTH_MOUSE_WHEEL=0` or prefs `mouse_wheel = off`.  The F9
setting takes effect at once.

It works through the game's own scrollbar routine and menu command, never by
changing a scroll position or scale directly.  The research notes and the full list
of windows are in [GUEST_UI.md](GUEST_UI.md#mouse-wheel-and-map-zoom); the code is
`src/recomp/host/guest_wheel.c`.  Input comes from `WM_MOUSEWHEEL` or
`SDL_MOUSEWHEEL`, or from `SIMEARTH_WHEEL_SCRIPT="ms:x:y:delta;..."` in headless
tests (delta in notches, positive = up).

Trace: `[INPUT] wheel x,y delta=N`, then `[HOST] help wheel`, `[HOST] list wheel` or
`[HOST] edit wheel` when something happens.  Tests: `test_help_mousewheel` and
`test_guest_wheel_*` in `tools/runtime_selftest.c`, and the `help_wheel` and
`wheel_windows` playtests.  `tools/host_options_test.py` and
`tools/host_ui_test.py` cover the setting.  A real wheel in a real window has not been tested.

## Live window dragging

Dragging an in-game window by its title bar moves the complete window image
with the pointer; the original drew only an XOR outline until the button was
released.  This is on by default.  Set `SIMEARTH_WINDOW_DRAG=outline` to
restore the original outline.

The guest's modal drag loop `fn_1D564` still runs, so its position snapping,
screen limits, z-order and the single `fn_1BE62` commit on release are
unchanged.  (A `fn_1BE62` move anchors at left/top; pass the unchanged
right/bottom.)  The host only replaces what is drawn while the button is down:

1. On entry it copies the window's pixels, then has the guest repaint the
   desktop and the windows behind it (the same clip/redraw calls the guest
   uses when closing a window) and copies that as the backdrop.
2. Each outline draw (`fn_1C858`) is replaced by compositing the window image
   over the backdrop at the new position.
3. On release, host presentation is held until the guest has finished
   repainting, so no half-drawn frame is shown.  The hold is capped at 500 ms.

A window that is partly off screen is first drawn fully on screen (not
presented) so its hidden part can be copied.  The window contents are a still
image during the drag; the guest does not run the simulation inside this loop
in the original either.  Resizing a window still shows the outline, because
the guest lays out the resized contents only after release.

Trace: `[HOST] window drag begin id=N rect=...` and
`[HOST] window drag end x,y -> x,y`.  Coverage: `test_window_drag` in
`tools/runtime_selftest.c`, `test_index_access` in `tools/video_selftest.c`
and the `window_drag` playtest scenario, which compares live and outline runs.

## Native file dialogs for Save Planet / Save As / Load Planet

When the guest File menu runs Save Planet, Save As or Load Planet, the DOS
file-picker window (`ovl24_2E937` / `save_load_path_dialog`) is replaced by a
host OS dialog in interactive windowed runs.  Guest serialization is
unchanged: the lifted writer/reader still builds the complete 40,987-byte
`.pla`, checks errors, shows the guest `Saved correctly` / error modals, and
handles dirty-planet prompts.

- **Windows:** native common dialogs via `GetSaveFileNameW` /
  `GetOpenFileNameW` (`OFN_OVERWRITEPROMPT`, `OFN_PATHMUSTEXIST`,
  `OFN_NOCHANGEDIR`, `*.pla` filter, `.pla` default extension).  The dialog is
  owned by the Lovelock window (Win32 GDI `HWND` or SDL2 window HWND).
- **macOS (`Lovelock.app`):** `NSSavePanel` / `NSOpenPanel` from
  `src/recomp/host/mac_app.m`.  The save panel suggests `.pla` and asks before
  replacing a file; the open panel lists every file.  Without a desktop session
  the in-game picker is used.  Tested outside the game only
  ([MACOS.md](MACOS.md)).
- **Linux/Unix:** tries `zenity --file-selection` (with `GTK_USE_PORTAL=1` in
  the child so GTK uses the session's XDG desktop portal when one is
  available), then `kdialog --getopenfilename/--getsavefilename`.  If neither
  tool is installed/runnable (or a tool fails to start), the host falls back
  to the original in-game DOS picker (logged as `[DIALOG] host ... dialog
  unavailable`).  Native XDG-portal DBus integration without a helper binary
  is not built in; zenity/kdialog are the documented Linux providers.
- **Snapshot** (`File -> Snapshot`, PCX) intentionally stays on the guest
  dialog.
- **Hook points (no generated-C edits):**
  - `ovl24_2E747` (save writer) entry: when host dialogs are active, Save
    Planet's remembered-path shortcut is suppressed (the guest path buffer
    `4B2D:5D84` is temporarily cleared) so the writer always reaches the
    picker and the host Save dialog owns overwrite confirmation.  Cancel or
    an unavailable dialog restores the remembered path.
  - `ovl24_2E937` (save/load picker) entry: opens the host Save/Open dialog,
    then either returns `AX=0` on Cancel or writes a synthetic DOS-safe alias
    (`LVLKSnnn.PLA` for save, `LVLKLnnn.PLA` for load) into the caller's
    filename buffer and returns `AX=1`.  The body is skipped via
    `recomp_enter` skip semantics (return address popped like `retf`).
  - `fn_25F0A` (Save writer `%s\nSaved correctly` formatting): the displayed
    alias is replaced with the host path (or basename when the full path would
    not fit the guest's 100-byte message buffer).
- **DOS/file mapping:** `src/recomp/file_dialog.c` maps each synthetic alias
  to the host-chosen path.  For save aliases, guest existing-file probes
  (`INT 21h 3Dh` open, including the read-only fallback) fail so the writer
  takes its `INT 21h 3Ch` create path (`wb+`) directly; the host Save dialog
  already confirmed overwrite, so the guest `OVERWRITE` modal is not shown.
  If Lovelock adds `.pla` to the chosen name and that file exists, the dialog opens
  again with the full name, because it has only checked the name without `.pla`.
  The save is written to a temporary file beside the chosen one and replaces
  it only when complete, after backing up an existing `.pla`
  (`work/backups/` or `SIMEARTH_BACKUP_DIR`, `SIMEARTH_SAVE_BACKUPS=0`
  disables).  A failed save leaves the chosen file unchanged; see
  [SAVE_FORMAT.md](SAVE_FORMAT.md#atomic-host-writes).  Load
  aliases map `INT 21h 3Dh` read opens to the chosen file.  All unrelated
  guest paths keep the existing cwd-only write/delete policy and game-dir
  protection; a host-chosen path inside the original game directory, also
  through a link, is refused
  (`[DIALOG] refusing to use original game directory`) and falls back
  to the guest picker.
- **Cancel/errors:** Cancel returns cleanly with no file touched; a chosen
  missing load file or unwritable save destination follows the guest error
  modal path; a read-only/collision failure does not bypass the existing
  error handling.
- **Input/focus safety:** `platform_file_dialog_begin/leave` in `src/main.c`
  releases held guest keys/mouse, cancels pending key/text state, blocks
  main-window key/mouse messages while the Win32 modal dialog is open, flushes
  queued SDL key/text/mouse events after an external dialog, and restores
  focus to the game window on Win32.  The guest does not execute while the
  blocking dialog is open.

### Environment and headless test override

- `SIMEARTH_FILE_DIALOGS=auto|host|guest` (default `auto`): `auto` uses host
  dialogs in interactive runs and keeps the original guest picker in
  `SIMEARTH_HEADLESS=1` runs; `host` forces the host path (including
  headless); `guest`/`off` forces the guest picker.  `SIMEARTH_FILE_DIALOG_SCRIPT`
  implies the host path with the fake provider.
- `SIMEARTH_FILE_DIALOG_SCRIPT="save:/abs/a.pla;open:/abs/b.pla;cancel;..."`:
  scripted fake provider for headless tests; it never opens a visible dialog.
  Tokens are consumed in order per Save/Open dialog, separated by `;` or
  newlines:
  - `save:PATH` — Save dialog chooses `PATH` (overwrite is treated as already
    confirmed by the host dialog);
  - `open:PATH` — Open dialog chooses `PATH`;
  - `path:PATH` — chooses `PATH` for either kind;
  - `cancel` — user cancelled the dialog;
  - `unavailable` / `guest` — simulate no native backend and fall back to the
    original guest picker;
  - `error` — simulate a host dialog API failure (falls back to guest picker).
  An exhausted script logs a warning and behaves as `cancel`.
- Trace lines with `SIMEARTH_TRACE=1`: `[DIALOG] save writer entry ...`,
  `[DIALOG] save|load chosen 'HOST' -> guest alias 'ALIAS'`,
  `[DIALOG] save|load cancelled`, `[DIALOG] Saved correctly modal path ...`,
  `[DIALOG] host ... dialog unavailable`, plus
  `[DOS] dialog path 'ALIAS' -> 'HOST' mode=...`, `[DOS] backup ...` and
  existing `[DOS] create/open/delete` lines.  The synthetic alias appears in
  guest DOS logs; the host path appears in `[DIALOG]`/`[DOS] dialog`/backup
  logs.

### Manual verification checklist (native dialogs)

These require a real desktop and are not run by agent tests:

1. Windows (Win32 GDI and SDL2 builds): File -> Save Planet on a fresh planet
   opens the Windows Save dialog titled "Save Planet" with a `*.pla` filter
   and suggested planet name; cancel returns to the running simulation with
   no file; save to a path outside the game directory creates a 40,987-byte
   `.pla` there and shows the guest `Saved correctly` modal (Continue returns
   to the simulation); saving over an existing file shows the Windows
   overwrite prompt and then a backup under `work/backups/`; File -> Save As
   behaves the same; File -> Load Planet after copy protection shows the
   Windows Open dialog filtered to `*.pla`, opens the chosen file and resumes
   the simulation; choosing a missing/deleted file shows the guest error
   modal; keyboard input typed in the dialog never leaks into the guest and
   held game keys/mouse are released when focus moves to the dialog.
2. Linux desktop (X11/Wayland with zenity or kdialog installed): same flows
   use the desktop chooser; with `GTK_USE_PORTAL=1` on a portal-enabled
   desktop verify the portal chooser appears; temporarily hiding both
   `zenity` and `kdialog` from `PATH` should log the unavailable fallback and
   show the original in-game DOS picker; verify Cancel, overwrite, missing
   file and Save backups as above.
## Error page

Startup, save, backup and file window errors show a page with the path, a remedy
and buttons such as Choose game folder; see [CRASH.md](CRASH.md#error-page-issue-27).

## Crash reporting and error window

Host faults and fatal guest outcomes are hosted inside a dedicated crash
boundary (`src/recomp/crash_report.c/.h`, see [CRASH.md](CRASH.md)). A bounded
64 KiB console tee captures stdout/stderr; the report includes version,
platform, settings, report metadata and recent console output (never game file
bytes or save contents) and is written to `work/crash_report.txt`. In windowed
builds a self-contained error window shows the report with **Copy report**,
**Open GitHub Issue** (pre-filled title/body with console tail, full report
copied to clipboard, nothing submitted automatically) and **Close** actions.
Headless mode (`SIMEARTH_HEADLESS=1`) keeps console output/exit codes and does
not open or block on a GUI. Detection covers Windows SEH `__try`/`__except`
(MSVC) or CRT/POSIX signal handlers with an alternate signal stack, plus
nonzero DOS termination, R6000/R6001 guest runtime errors and fatal runtime
validation failures; clean `File -> Quit` exit 0 does not trigger it. The
test-only `SIMEARTH_CRASH_TEST` hook and `tools/crash_report_test.py` exercise
synthetic host faults, fatal guest exits, report formatting, exit behavior and
the recursion guard headlessly. Real visible-window/clipboard/browser behavior
is covered by the manual checklist in [CRASH.md](CRASH.md).

## Tests and limitations

`tools/file_dialog_test.py` covers 14 headless cases using the fake provider:
Save Planet to a chosen path outside cwd, Save As to a chosen path, Load
Planet from a chosen path, Save/Load Cancel, overwrite with backup,
`SIMEARTH_SAVE_BACKUPS=0`, `SIMEARTH_BACKUP_DIR` override, invalid save
destination, missing load file, guest-picker fallback (`guest` token),
game-directory refusal, also through a link, and game-directory isolation.
Native dialog
appearance/behavior on real desktops remains manual-only (checklist above);
the headless test does not open any visible dialog.

`tools/host_options_test.py` covers: help/version exit 0 without game files;
invalid CLI/prefs values exit nonzero before boot; default headless behavior
(scale auto, windowed, env unset, smoke boot); prefs parsing and CLI > env >
prefs precedence; env forwarding of all three SIMEARTH_* preferences;
`SIMEARTH_PREFS`/`--prefs` override; prefs `game_dir` fallback; missing prefs
generation on first run (nested parent creation, commented defaults parse
cleanly, existing files not overwritten);
keymap `--keymap`/`SIMEARTH_KEYMAP`/prefs precedence, valid map loading,
invalid/missing map rejection before boot, and scripted hex-AX delivery
remaining unaffected by a host keymap.  Pure host scan/Unicode-CP437/remap
parser helper tests live in `tools/runtime_selftest.c` (keymap.h).  `--window`
additionally drives real Win32 GDI and SDL2 windows on the interactive Windows
desktop (58 real-window cases total): the base cases cover startup
`--scale 1/3/fit`, default 2x, `--fullscreen`, Alt+Enter/F11 toggle +
style/client restore + no guest leakage, F12 BMP screenshot and real
focus-switch key/mouse release; added cases cover real OS keyboard remap via
`--keymap` and prefs keymap (physical Z -> guest A and X -> guest S with
matching breaks, focus-loss break for a held remapped key, late key-up ignored,
and Alt+Enter/F11/F12 still swallowed with a keymap loaded), plus `--enhance`
real-window checks for `mute-focus` and `guest-trace` (see
[ENHANCEMENTS.md](ENHANCEMENTS.md)).

`tools/settings_golden_test.py` compares every option's help, messages, exit
codes and precedence with a recorded baseline (603 cases).

The F9 settings overlay and Restart game are covered headlessly by
`tools/host_ui_test.py` (see [OVERLAY.md](OVERLAY.md)): 69,169 game-free C checks
(settings table and page, widgets, page registry and rendering at 11 client sizes) plus
70 boot cases (113 on SDL2) on both MSVC Win32 GDI and MSYS2 gcc SDL2
builds (help, unchanged default, new prefs keys/errors, F9 open/close, hot
persistence, mouse wheel switched live, CLI lock, restart-required rows, text edit,
reset all, restart cancel,
confirmed self-relaunch with `--data-dir`/logs/work/child prefs, and the
composed window contents at 1x-3x and fullscreen sizes).  Real-window
drawing/mouse/restart behavior is on the manual checklist in `OVERLAY.md`.

Verified in the worktree (MSVC Release Win32 GDI and MSYS2 gcc + Ninja SDL2
builds): `host_options_test.py` 53/53 headless cases + 58/58 with `--window`
on both builds; `run_runtime_selftest.py` (including keymap, SMC,
tail-trampoline, Help mouse-wheel scrolling, optional enhancement
hook/override and crash report formatting/action/recursion checks);
`crash_report_test.py` 12/12 headless
cases on both builds; `enhancements_test.py` 17/17 cases;
`smoke_test.py` passes both builds with 0 misses and 13-colour 640x350
snapshots (default no `[ENH]`, and `SIMEARTH_ENHANCE=guest-trace` +
`SIMEARTH_ENHANCE_TRACE=1` with 19 `[ENH]` lines); `real_mouse_smoke.py` passes
both builds; `real_window_smoke.py` 5/5 scenarios including Globe pass on both
builds (25.9 s GDI / 26.3 s SDL2 at default `--time-scale 4`, 0 misses/errors).

Linux/WSLg follow-up (`tools/linux_window_smoke.py`, branch
`agent/wslg-qol-validation` baseline `53850a7`): SDL2/no-SDL2 Linux builds and
smoke passed, all 8 interactive scenarios passed (`flow` 12, `modal_close` 4,
`audio`, `host` 23, `save` 18, `load` 9, `resize` 14, `qol` 7 checks).
`host` runs the Linux executable headless through `--help`/`--version`,
invalid CLI/prefs/keymap exit-2-before-boot checks, prefs/env/CLI precedence
for `scale`/`volume`/`mute`/`save_backups`, keymap loading precedence,
`--enhance guest-trace`/`mute-focus`, `--no-enhance` and prefs `game_dir`
fallback.  `qol` drives real X11 windows for `--prefs` `scale=1` geometry
(640x350) + F12 `work/screenshot_001.bmp`, `--keymap` remap (physical Z ->
guest A, matching make/break, no guest scan 2C leak, unmapped typed key,
held remapped key + mouse button released on synthetic `FocusOut` with one
guest break), `--enhance mute-focus` (`saved=0` and prior `--mute` `saved=1`,
exactly one lost/gained trace each, summary, no unrelated guest hooks) and
`--enhance guest-trace` (enabled/guest/fire lines, real X11 Enter IRQ09,
summary/event counters on clean close).  `save`/`load`/`resize` cover real
X11 Save-with-typing creating a complete 40,987-byte `test.pla` in cwd (not
game dir), Load resume with event-popup dismissal, and XResizeWindow coordinate
mapping at 480x263/960x525/520x285 including zero-delay click edges.  Focus
loss in WSLg uses synthetic X `FocusIn`/`FocusOut` (rootless Xwayland has no
WM/X input focus) and SDL2 may synthesize a held key's key-up before
`FOCUS_LOST` (guest still receives exactly one break; host `release keys=1`
trace may be absent while the mouse release trace is present).

Mute on focus loss is opt-in via `--enhance mute-focus` (default focus behavior
unchanged).  Remaining Linux limits: F11/Alt+Enter/`--fullscreen` are not
validated on WSLg X11 because SDL desktop fullscreen drops the rootless
Xwayland connection (WSLg/SDL no-WM limitation; use `wsl --shutdown` to reset
the virtual display); fullscreen remains covered on Windows Win32/SDL2.
Physical Linux desktop/GPU/audio hardware, native Wayland input and macOS
remain unvalidated.  Physical non-US layouts were not available on this host
(non-US/shifted paths are covered by helper tests).
