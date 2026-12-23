# In-game menu, settings overlay and hard restart (issues #4, #25)

F9 opens the [Lovelock menu](#menu), which leads to every page.  Most of this
document is about the settings, which Ctrl+F9 opens directly.

Lovelock has a host-owned settings overlay drawn over the guest framebuffer.
It shows every host option in seven tabs with a description of each,
persists changes to the host prefs file, preserves the
CLI > environment > prefs > default precedence, and includes a confirmed
**Restart game** action for options that take effect only after a fresh guest
boot.  No lifted/generated C is edited and no third-party UI library is
linked.  The settings are rows of one table in
`src/recomp/host/host_settings.c`, and the page that shows them is
`src/recomp/host_ui.h/.c`.  The reusable
widgets, page registry and text lookup it is built from live in
`src/recomp/host/` (see [Building an overlay page](#building-an-overlay-page)).
Text uses the public IBM VGA 8x8, 8x14 and 8x16 fonts already embedded in
`src/recomp/bios_font.h`.

With no overlay interaction (the default), the overlay is closed, draws
nothing, logs nothing, and leaves all input, guest execution, snapshots and
saves unchanged.  `F9` opens and closes the menu and `Ctrl+F9` the settings; like
every [host shortcut](QOL.md#host-shortcuts) they are swallowed before guest
keyboard translation.  Where this page says F9 or Ctrl+F9, it means the key you
assigned.

## Menu

`src/recomp/host/page_hub.c` is one list, chosen over tabs because each page has
its own layout and some have tabs of their own.

| Entry | What it does |
|---|---|
| Back to the game | closes the menu |
| Pause / Unpause the planet | the same as the Pause key; the menu stays open |
| Save planet..., Save planet as... | the game's own Save Planet and Save As |
| Load planet... | asks for a file, then loads it like a [quick-load](SAVE_SERVICE.md), with a question if progress is unsaved.  If the system has no file window, the game's own Load Planet opens after the same question.  After map edits only the game asks |
| Recent planets | opens a list of the planets saved or loaded last ([OPEN_FILES.md](OPEN_FILES.md)) |
| [Saved planets](SAVE_MANAGER.md), Settings, Reference, Map viewer, Planet dashboard, [Event log](EVENT_LOG.md), [Guide](GUIDE.md) | open that page above the menu |
| [Import and export](SAVE_BUNDLES.md) | open that page above the menu |
| Settings, Reference, Map viewer, Planet dashboard, [Event log](EVENT_LOG.md), [Guide](GUIDE.md) | open that page above the menu |
| [Saved planets](SAVE_MANAGER.md), Settings, Reference, Map viewer, Planet dashboard, [Event log](EVENT_LOG.md), [Guide](GUIDE.md), [Extension packs](EXTENSION_PACKS.md) | open that page above the menu |
| [Assists](ASSISTS.md) | opens the page of that name; needs a planet.  Names the assists that are on |
| Restart game... | asks, then restarts Lovelock |
| Quit... | leaves; asks first if there is unsaved progress ([SAVE_SERVICE.md](SAVE_SERVICE.md#leaving)) |

- Up/Down, Tab/Shift+Tab, Home/End, Enter/Space, the pointer and the wheel work
  as in the settings.  The shortcuts shown beside entries also work in the menu.
- **Esc goes back one step**: from a page to the menu, and from the menu to the game.
  **F9 closes everything.**  In a text field or a question, both cancel that first.
- Save, Load and Quit run when the game's main loop is ready
  ([GUEST_UI.md](GUEST_UI.md)).  If a message, menu or window of the game is in the
  way for 1.5 seconds, the menu stays open and says so.  Leaving the menu cancels a
  request that has not started.
- The menu does not say that a planet was saved.  The game's own message does, and
  only when it is true.

**Pause while open.**  Normally time keeps running behind Lovelock's pages.  With
`pause_while_open` on, the first page to open pauses the planet and the last one to
close resumes it at the speed it had.  Every page counts, the load question and
error page too.  A pause of the player's own stays, because each reason to pause is
held separately (`GUEST_PAUSE_OVERLAY` in `guest_speed.h`).  After Save or Quit in the
menu, time stands still until the game's dialogs are done.  Only the simulation
stops: music, the window and the game's own redraws go on, as with Speed > Pause.

**To link a page**, add one `HUB_PAGE` line to `g_entries` in `page_hub.c` with the
page's id.  It appears once a page with that id is registered.  Give the page a
shortcut only if players need it often; its action id goes on the same line.

## Hotkey and controls

- **Ctrl+F9** opens the settings in the real Win32 GDI and SDL2 windows, also while the
  menu is open.
  While any page is open Lovelock captures keyboard and mouse input, releases any guest-held
  keys/buttons on open (`ui_release_all_input`), freezes guest keyboard/mouse
  delivery (paused input) and shows the OS arrow pointer so mouse navigation
  has a visible cursor.  Closing resumes normal guest input.
- **Closing:** Ctrl+F9 or F9 closes everything.  Esc returns to the menu if you came
  from there, else to the game.
- F9 was verified against the guest hotkey lookup table (`DS:9643` / linear
  `0x5ACD3` in the MZ image): it contains arrows/Home/End/PgUp/PgDn/Insert/
  Delete/Space/F1 (`0x3B`) and letter keys but **no F9 (`0x43`)** (and no F11/
  F12).  F9 is therefore a non-conflicting host shortcut.
- **Ctrl+Shift+F9** always opens the menu, whatever is assigned.
- **Keyboard shortcuts...** on the Input tab opens a page of its own
  (`src/recomp/host/page_shortcuts.c`), described in
  [QOL.md](QOL.md#host-shortcuts).  Esc returns to the settings and F9 to the game.  The reset actions
  here do not touch shortcuts.
- **Output device** on the Audio tab opens a page of its own
  (`src/recomp/host/page_audio.c`).  Up/Down select, Enter or a click uses the
  device, T plays the test tone, R looks for devices again, Esc returns.
- **Tabs:** Display, Audio, Input, Saves, Enhancements and Advanced.  Tab and
  Shift+Tab switch between them from any row.  With arrow keys only, press Up
  from the first row to reach the tab strip, use Left/Right there, and press Down
  to go back to the rows.  Or click a tab.  The page always opens on Display.
- **Keyboard (rows):** Up/Down select, Home/End jump to the first/last row,
  Left/Right change a value (choice previous/next, on/off, number -/+5 or 10), and
  Enter/Space activate (next choice, on/off, number up, text edit, or the action).
  Rows fixed by the command line or environment show a message
  and cannot be changed.
- **Description box:** below the rows, for the row under the pointer or else the
  selected one.  It says what the setting does, where its value comes from, its
  default, and whether a change applies at once or needs Restart game.  It is
  left out when the window is too small for it, such as 200x110.
- **Actions on every tab:** Reset this tab, Reset all settings, Restart game…
  and Close overlay.
- **Audio tab:** bars show live levels: left and right output on Volume (red
  after clipping), each synth on its own row, and how far the limiter is turning
  the sound down.  **Play test tone** plays one second of 440 Hz each time you
  choose it, or says why nothing would be heard.  **Play speaker tone** does the same
  with a square wave that has the speaker tone and level applied.  Neither plays when
  `SIMEARTH_UI_SCRIPT` is set.
- **Keyboard (text edit):** printable ASCII is inserted at the caret; arrows,
  Home/End, Backspace and Delete edit; Enter validates/saves; Esc/F9 cancels
  the edit (keeps the previous value).  Selection and clipboard keys are in
  [Text fields and the clipboard](#text-fields-and-the-clipboard).  Mouse
  **OK**/**Cancel** buttons also work.
- **Keyboard (restart and reset confirm):** default focus is **Cancel**; Left/Right/Tab/Shift+Tab
  switch buttons; Enter/Space confirms the focused button; Esc/F9 cancels.
- A held key repeats for moving and changing values, but Enter, Space, Esc and
  the settings key act once per press.
- PageUp/PageDown move by a page.  The mouse wheel and scrollbar scroll the
  list when the window is too small to show every row; at 640x350 every tab
  except Audio fits.  At 320x200 a tab with more than 6 rows scrolls.
- **Mouse (list):** left-click a row to select it; clicking the left third of
  an editable numeric/enum/bool row decreases/toggles, the middle activates/
  toggles/cycles, the right third increases/toggles; clicking a text row opens
  edit; clicking a reset action or **Restart game…** opens its confirm dialog;
  clicking **Close overlay** closes.  All dialogs have clickable buttons.
- Focus loss while open still releases guest input and runs the existing
  focus handlers; the overlay stays open.

## Text fields and the clipboard

Every host text field (`HwTextField`) has the same keys:

| Key | Action |
|-----|--------|
| Ctrl+A | select all |
| Ctrl+C, Ctrl+Insert | copy the selection |
| Ctrl+X, Shift+Delete | cut the selection |
| Ctrl+V, Shift+Insert | paste over the selection |
| Shift+Left/Right/Home/End | extend the selection |
| mouse click / drag | place the caret / select |

Copy and cut do nothing without a selection.  If the clipboard refuses a cut,
the text stays.  Ctrl+Alt is not a shortcut, because AltGr reports both and
types letters on many keyboard layouts.

**One rule for typed and pasted text.**  Both go through `hw_field_insert()`:

- Control characters, NUL, tabs and line breaks (including U+2028/2029) are
  left out.  A path copied with a trailing newline pastes cleanly; several lines
  are joined.
- Malformed UTF-8, unpaired surrogates and U+FFFD are left out.
- A field marked ASCII-only leaves out everything else outside `0x20..0x7E`.
  All fields of the settings page are.
- Text stops at the field's size and never splits a character.
- Enter then validates the result the same way however it was entered.

If anything was left out or cut off, or the clipboard was empty or unavailable,
the dialog says so in place of its hint until the next edit.

**Unicode and CP437.**  Fields hold UTF-8 and the clipboard is exchanged as
Unicode (`CF_UNICODETEXT` on Win32, UTF-8 through SDL2).  CP437 only limits how a
character is drawn: one it lacks shows a base letter or a hollow box but is kept
and copied intact.  Nothing is pasted into the game.  A future route to a guest
field would have to convert with `keymap_unicode_to_dos()`.

**The game never sees these keys.**  While a page is open every key press and
release stops at the overlay.  With no page open, Ctrl+C and the rest reach the
game as before.  Opening the overlay releases keys the game holds, and a
modifier released or pressed inside it is not reported later.  If Ctrl is still
down when the overlay closes, the game treats it as up until it is pressed again.

**Providers** (`src/recomp/host/host_clipboard.h`).  `main.c` selects the
desktop clipboard only when a real window is open.  Headless runs have none, and
any run with `SIMEARTH_UI_SCRIPT` uses an in-memory one, so tests cannot read or
change the user's clipboard.  The crash window and Ctrl+F12 keep their own
clipboard code.

## Settings

`g_settings[]` in `src/recomp/host/host_settings.c` has one row per setting: key,
type, default, option, environment variable, tab, texts and callbacks.  The prefs
parser, command line, `--help`, generated prefs file, precedence, restart restore
list and this page all read it.  To add one, see
[ADDING_FEATURES.md](ADDING_FEATURES.md#41-host-option).

Every setting is a `key = value` entry in the host prefs file (never
`SIMEARTH.CFG`, never the game directory).  Each row is tagged with where its
value came from:

| Tag | Meaning |
|---|---|
| `[CLI]` / `[ENV]` | Given on the command line or in the environment.  Locked for this session; changes are refused so precedence is preserved. |
| `[saved]` | From the prefs file. |
| `[restart]` | Saved, but waiting for Restart game. |
| `[session]` | In use until the game closes, but not what a normal start would use. |
| none | The default. |

| Tab | Prefs key | CLI option(s) | Precedence (source) | Classification | Justification / live path |
|-----|-----------|---------------|---------------------|----------------|---------------------------|
| Display | `scale` | `--scale auto\|1\|2\|3\|fit` | CLI > prefs > default (`auto`) | **Hot-swappable** | Updates `g_host_scale_mode`; resizes the window client immediately through `SDL_SetWindowSize` / `win32_apply_client_size` (fullscreen keeps its presentation until exited, then uses the new scale). |
| Display | `fullscreen` | `--fullscreen` / `--windowed` | CLI > prefs > default (`false`) | **Hot-swappable** | Calls the same backend toggle as F11/Alt+Enter (`sdl_set_fullscreen` / `ui_win32_set_fullscreen`).  While the window is remembered, the last fullscreen state wins until this setting is changed. |
| Display | `remember_window` | `--remember-window` / `--no-remember-window` | CLI > prefs > default (`true`) | **Hot-swappable** | Decides at the clean close whether the window state is saved, and at the next start whether it is used. |
| Display | `display_aspect` | `--display-aspect square\|4:3\|stretch` | CLI > env `SIMEARTH_DISPLAY_ASPECT` > prefs > default (`square`) | **Hot-swappable** | Resizes the window as `scale` does when switching to or from 4:3; a fullscreen or maximized window keeps its size and the game's canvas changes instead. |
| Display | `display_scaling` | `--display-scaling auto\|integer\|fit` | CLI > env `SIMEARTH_DISPLAY_SCALING` > prefs > default (`auto`) | **Hot-swappable** | The next frame is placed with the new rule. |
| Audio | `volume` | `--volume 0..100` | CLI > env `SIMEARTH_VOLUME` > prefs > default (`100`) | **Hot-swappable** | `audio_set_master_volume(v/100)` at the final mixed-PCM boundary (no guest/PIT change) and updates `SIMEARTH_VOLUME`.  While a chosen output device plays, its own volume is shown and saved ([AUDIO.md](AUDIO.md#10-volume-of-each-output-device)); step ±5. |
| Audio | `mute` | `--mute` / `--no-mute` | CLI > env `SIMEARTH_MUTE` > prefs > default (`off`) | **Hot-swappable** | `audio_set_master_mute()` and updates `SIMEARTH_MUTE`. |
| Audio | `mute_minimized` | `--mute-minimized` / `--no-mute-minimized` | CLI > env `SIMEARTH_MUTE_MINIMIZED` > prefs > default (`off`) | **Hot-swappable** | Sets or clears its own [mute source](AUDIO.md#mute-sources) at once, also when the window is already minimized. |
| Audio | `speech` | `--speech` / `--no-speech` | CLI > env `SIMEARTH_SPEECH` > prefs > default (`off`) | **Hot-swappable** | `speech_out_set()` starts or silences the voice that reads the pages ([SPEECH.md](SPEECH.md)). |
| Audio | `speech_rate` | `--speech-rate -10..10` | CLI > env `SIMEARTH_SPEECH_RATE` > prefs > default (`0`) | **Hot-swappable** | Used from the next text on. |
| Audio | `audio_device` | `--audio-device NAME` | CLI > env `SIMEARTH_AUDIO_DEVICE` > prefs > default (system default) | **Hot-swappable** | Opens the Output device page instead of a text field.  `audio_output_set_device()` reopens only the output stream ([AUDIO.md](AUDIO.md#9-output-device-and-latency)). |
| Audio | `audio_latency` | `--audio-latency low\|normal\|high\|very-high` | CLI > env `SIMEARTH_AUDIO_LATENCY` > prefs > default (`normal`) | **Hot-swappable** | `audio_output_set_latency()` reopens the output stream with another block size. |
| Saves | `save_backups` | `--save-backups` / `--no-save-backups` | CLI > env `SIMEARTH_SAVE_BACKUPS` > prefs > default (`on`) | **Hot-swappable** | Runtime backup check reads `SIMEARTH_SAVE_BACKUPS` before each write-intent save open; the overlay updates the env var and prefs. |
| Saves | `backup_keep` | `--backup-keep 0..1000` | CLI > env `SIMEARTH_BACKUP_KEEP` > prefs > default (`0`) | **Hot-swappable** | Used at the next clean-up ([AUTOSAVE.md](AUTOSAVE.md#cleaning-up)).  Step 10. |
| Saves | `backup_days` | `--backup-days 0..365` | CLI > env `SIMEARTH_BACKUP_DAYS` > prefs > default (`7`) | **Hot-swappable** | As above. |
| Saves | `backup_max_mb` | `--backup-max-mb 0..10000` | CLI > env `SIMEARTH_BACKUP_MAX_MB` > prefs > default (`0`) | **Hot-swappable** | As above, for backups and autosaves together.  Step 10. |
| Saves | `autosave` | `--autosave` / `--no-autosave` | CLI > env `SIMEARTH_AUTOSAVE` > prefs > default (`off`) | **Hot-swappable** | Starts or stops autosaves; the interval starts again ([AUTOSAVE.md](AUTOSAVE.md)). |
| Saves | `autosave_minutes` | `--autosave-minutes 0..120` | CLI > env `SIMEARTH_AUTOSAVE_MINUTES` > prefs > default (`10`) | **Hot-swappable** | The running interval is compared with the new length.  Step 5. |
| Saves | `autosave_years` | `--autosave-years off\|10\|...\|1b` | CLI > env `SIMEARTH_AUTOSAVE_YEARS` > prefs > default (`off`) | **Hot-swappable** | As above, in years on the planet. |
| Saves | `autosave_quit` | `--autosave-quit` / `--no-autosave-quit` | CLI > env `SIMEARTH_AUTOSAVE_QUIT` > prefs > default (`on`) | **Hot-swappable** | Read when the game ends. |
| Saves | `autosave_slots` | `--autosave-slots 1..50` | CLI > env `SIMEARTH_AUTOSAVE_SLOTS` > prefs > default (`5`) | **Hot-swappable** | The next autosave removes what is too many. |
| Saves | `save_recovery` | `--save-recovery` / `--no-save-recovery` | CLI > env `SIMEARTH_SAVE_RECOVERY` > prefs > default (`on`) | **Hot-swappable** | Starts or removes the session log ([RECOVERY.md](RECOVERY.md)); the question itself comes at the next start. |
| Saves | `save_dir` | `--data-dir DIR` | CLI > env `RECOMPLAUNCHER_DATA`, `LOVELOCK_DATA` > prefs > default (current folder) | **Restart required** | For planets only (`save_dir_set_player()`); `--data-dir` and the variables move everything instead.  It must be writable and outside the game folder; existing files are not moved ([CLOUD_SAVES.md](CLOUD_SAVES.md)). |
| Saves | `open_files` | `--open-files` / `--no-open-files` | CLI > env `SIMEARTH_OPEN_FILES` > prefs > default (`on`) | **Hot-swappable** | The next dropped file or file from another start is loaded or refused ([OPEN_FILES.md](OPEN_FILES.md)). |
| Saves | `recent_files` | `--recent-files` / `--no-recent-files` | CLI > env `SIMEARTH_RECENT_FILES` > prefs > default (`on`) | **Hot-swappable** | Starts or stops adding planets; while off, the list reads as empty ([OPEN_FILES.md](OPEN_FILES.md)). |
| Saves | `start_with` | `--start-with title\|last\|recent` | CLI > env `SIMEARTH_START_WITH` > prefs > default (`title`) | **Restart required** | Read once at the start ([OPEN_FILES.md](OPEN_FILES.md#starting-with-a-planet)). |
| Audio | `sound` | `--sound auto\|config\|adlib\|sb\|pc\|covox\|tandy\|none` | CLI > env `SIMEARTH_SOUND` > prefs > default (`auto`) | **Restart required** | The guest config sound policy and sound hardware/driver/timer ISR setup are chosen at boot (`sim_set_config_sound_policy`, audio init); changing live would leave partially initialized guest driver state. |
| Audio | `gain_speaker` | `--gain-speaker 0..200` | CLI > env `SIMEARTH_GAIN_SPEAKER` > prefs > default (`100`) | **Hot-swappable** | Level of one synth in percent; step ±10.  `audio_set_source_gain()` fades to it over 10 ms ([AUDIO.md](AUDIO.md#7-mixer)). |
| Audio | `gain_adlib` | `--gain-adlib 0..200` | CLI > env `SIMEARTH_GAIN_ADLIB` > prefs > default (`100`) | **Hot-swappable** | As above. |
| Audio | `gain_covox` | `--gain-covox 0..200` | CLI > env `SIMEARTH_GAIN_COVOX` > prefs > default (`100`) | **Hot-swappable** | As above. |
| Audio | `gain_tandy` | `--gain-tandy 0..200` | CLI > env `SIMEARTH_GAIN_TANDY` > prefs > default (`100`) | **Hot-swappable** | As above. |
| Audio | `balance` | `--balance -100..100` | CLI > env `SIMEARTH_BALANCE` > prefs > default (`0`) | **Hot-swappable** | `audio_set_balance()`; step ±10. |
| Audio | `mono` | `--mono` / `--no-mono` | CLI > env `SIMEARTH_MONO` > prefs > default (`off`) | **Hot-swappable** | `audio_set_mono()`. |
| Audio | `limiter` | `--limiter` / `--no-limiter` | CLI > env `SIMEARTH_LIMITER` > prefs > default (`off`) | **Hot-swappable** | `audio_set_limiter()`. |
| Audio | `speaker_tone` | `--speaker-tone authentic\|softened\|low-pass` | CLI > env `SIMEARTH_SPEAKER_TONE` > prefs > default (`authentic`) | **Hot-swappable** | `audio_set_speaker_tone()` fades to it over 10 ms; heard in PC speaker mode only ([AUDIO.md](AUDIO.md#8-pc-speaker-tone)). |
| Audio | `speaker_cutoff` | `--speaker-cutoff 500..8000` | CLI > env `SIMEARTH_SPEAKER_CUTOFF` > prefs > default (`2000`) | **Hot-swappable** | `audio_set_speaker_cutoff()`, in Hz, for `low-pass`; step ±500. |
| Advanced | `substitute_resources` | `--substitute-resources` / `--no-substitute-resources` | CLI > env `SIMEARTH_SUBSTITUTE_RESOURCES` > prefs > default (`off`) | **Restart required** | Alternate-mode fallback resources are validated/prepared in a private temp dir during initial resource/mode loading; a restart gives a clean fallback state (also ensures `SIMEARTH_SUBSTITUTE_RESOURCES` is exported before boot). |
| Enhancements | `enhance` | `--enhance LIST` / `--no-enhance` | CLI > env `SIMEARTH_ENHANCE` > prefs > default (off/`none`) | **Restart required** | Enhancement hooks/features (`guest-trace`, `mute-focus`, `menu-es`, `reference-audio`) are registered/configured at boot; restart re-runs `enhancements_configure` with the saved prefs value. Text edit validates via `enhancements_check_spec`; empty input saves `none`. |
| Enhancements | `map_inspector` | `--map-inspector off\|pointer\|pinned` | CLI > env `SIMEARTH_MAP_INSPECTOR` > prefs > default (`off`) | **Hot-swappable** | Opens or closes the inspector's HUD page ([MAP_INSPECTOR.md](MAP_INSPECTOR.md)). |
| Enhancements | `pause_while_open` | `--pause-while-open` / `--no-pause-while-open` | CLI > env `SIMEARTH_PAUSE_WHILE_OPEN` > prefs > default (`off`) | **Hot-swappable** | Pauses the planet while a page is open ([Menu](#menu)) |
| Enhancements | `pause_unfocused` | `--pause-unfocused` / `--no-pause-unfocused` | CLI > env `SIMEARTH_PAUSE_UNFOCUSED` > prefs > default (`off`) | **Hot-swappable** | Pauses the planet while another window is active ([QOL.md](QOL.md#focus-loss-input-safety)) |
| Enhancements | `pause_minimized` | `--pause-minimized` / `--no-pause-minimized` | CLI > env `SIMEARTH_PAUSE_MINIMIZED` > prefs > default (`off`) | **Hot-swappable** | As above, while the window is minimized; also at once if it already is |
| Enhancements | `map_undo` | `--map-undo` / `--no-map-undo` | CLI > env `SIMEARTH_MAP_UNDO` > prefs > default (`off`) | **Hot-swappable** | Starts recording land edits; switching it off forgets them ([MAP_UNDO.md](MAP_UNDO.md)). |
| Enhancements | `event_log` | `--event-log` / `--no-event-log` | CLI > env `SIMEARTH_EVENT_LOG` > prefs > default (`on`) | **Hot-swappable** | Starts or stops recording; what is listed stays ([EVENT_LOG.md](EVENT_LOG.md)). |
| Enhancements | `event_toast` | `--event-toast` / `--no-event-toast` | CLI > env `SIMEARTH_EVENT_TOAST` > prefs > default (`off`) | **Hot-swappable** | The next new entry is shown for a moment. |
| Enhancements | `checklist` | `--checklist` / `--no-checklist` | CLI > env `SIMEARTH_CHECKLIST` > prefs > default (`off`) | **Hot-swappable** | Shows or hides the [guide panel](GUIDE.md). |
| Enhancements | `screen_cards` | `--screen-cards` / `--no-screen-cards` | CLI > env `SIMEARTH_SCREEN_CARDS` > prefs > default (`off`) | **Hot-swappable** | The next window opened for the first time gets a [card](GUIDE.md#the-window-cards). |
| Enhancements | `goals` | `--goals` / `--no-goals` | CLI > env `SIMEARTH_GOALS` > prefs > default (`off`) | **Hot-swappable** | Shows or hides the [goals](GUIDE.md#the-goals). |
| Display | `screenshot_format` | `--screenshot-format png\|bmp` | CLI > env `SIMEARTH_SCREENSHOT_FORMAT` > prefs > default (`png`) | **Hot-swappable** | The next F12 uses the new file type. |
| Display | `ui_contrast` | `--ui-contrast auto\|normal\|high` | CLI > env `SIMEARTH_UI_CONTRAST` > prefs > default (`auto`) | **Hot-swappable** | Every page is drawn in the other colors at once ([Accessibility](#accessibility)). |
| Display | `ui_text_size` | `--ui-text-size auto\|normal\|large` | CLI > env `SIMEARTH_UI_TEXT_SIZE` > prefs > default (`auto`) | **Hot-swappable** | Every page is laid out again at once ([Accessibility](#accessibility)). |
| Display | `language` | `--language auto\|en\|de` | CLI > env `SIMEARTH_LANGUAGE` > prefs > default (`auto`) | **Hot-swappable** | Every page is drawn and read aloud in the other language at once ([LOCALIZATION.md](LOCALIZATION.md)). |
| Advanced | `game_dir` | `--game-dir DIR` | CLI > env `SIMEARTH_DIR` > prefs > [first-run setup](QOL.md#first-run-setup) | **Restart required** | The MZ image, overlays, config/resources and game-dir cwd fallback are loaded/validated at boot from the resolved directory; validation requires `SIMEARTH.EXE` in the chosen directory (relative paths resolve from the original startup cwd). |
| Advanced | `exe` | `--exe FILE` | CLI > prefs > default (auto `SIMEARTH.EXE` in game dir) | **Restart required** | The guest image is loaded once at boot (`sim_load_image`); validation requires a readable file. `exe` is a new host prefs key (CLI `--exe` still wins). |
| Picture | `display_filter` | `--display-filter nearest\|sharp\|crt` | CLI > env `SIMEARTH_DISPLAY_FILTER` > prefs > default (`nearest`) | **Hot-swappable** | The next frame is drawn with the new filter ([VIDEO.md](VIDEO.md) section 6). |
| Picture | `palette` | `--palette original\|protanopia\|deuteranopia\|tritanopia\|high-contrast` | CLI > env `SIMEARTH_PALETTE` > prefs > default (`original`) | **Hot-swappable** | The next frame uses the new colors ([VIDEO.md](VIDEO.md#color-sets)).  The row shows the 16 colors before and after. |
| Picture | `crt_scanlines` | `--crt-scanlines 0..100` | CLI > env `SIMEARTH_CRT_SCANLINES` > prefs > default (`40`) | **Hot-swappable** | Tables are rebuilt and the next frame shows it.  Used by the CRT filter only, as are the next four. |
| Picture | `crt_mask` | `--crt-mask 0..100` | CLI > env `SIMEARTH_CRT_MASK` > prefs > default (`20`) | **Hot-swappable** | As above. |
| Picture | `crt_softness` | `--crt-softness 0..100` | CLI > env `SIMEARTH_CRT_SOFTNESS` > prefs > default (`100`) | **Hot-swappable** | As above. |
| Picture | `crt_curvature` | `--crt-curvature 0..100` | CLI > env `SIMEARTH_CRT_CURVATURE` > prefs > default (`0`) | **Hot-swappable** | As above; the mouse follows the bent picture. |
| Picture | `crt_vignette` | `--crt-vignette 0..100` | CLI > env `SIMEARTH_CRT_VIGNETTE` > prefs > default (`0`) | **Hot-swappable** | As above. |
| Picture | `brightness` | `--brightness -50..50` | CLI > env `SIMEARTH_BRIGHTNESS` > prefs > default (`0`) | **Hot-swappable** | The next frame uses a new colour table, with any filter. |
| Picture | `gamma` | `--gamma -50..100` | CLI > env `SIMEARTH_GAMMA` > prefs > default (`0`) | **Hot-swappable** | As above. |
| Picture | `reduce_motion` | `--reduce-motion auto\|on\|off` | CLI > env `SIMEARTH_REDUCE_MOTION` > prefs > default (`auto`) | **Hot-swappable** | Meters and messages change at once ([QOL.md](QOL.md#reduced-motion)).  Auto asks the system again.  A headless run takes it as not reduced unless `SIMEARTH_UI_OS_MOTION=0`. |
| Input | `mouse_wheel` | `--mouse-wheel` / `--no-mouse-wheel` | CLI > env `SIMEARTH_MOUSE_WHEEL` > prefs > default (`on`) | **Hot-swappable** | `guest_wheel_set_enabled()`; the next wheel notch follows it.  Does not affect scrolling in the overlay. |
| Input | `pointer_speed` | `--pointer-speed 25..400` | CLI > env `SIMEARTH_POINTER_SPEED` > prefs > default (`100`) | **Hot-swappable** | The next movement in the game is scaled ([QOL.md](QOL.md#pointer-speed-and-visibility)).  Does not affect the overlay. |
| Input | `pointer_acceleration` | `--pointer-acceleration` / `--no-pointer-acceleration` | CLI > env `SIMEARTH_POINTER_ACCELERATION` > prefs > default (`off`) | **Hot-swappable** | As above. |
| Input | `pointer_halo` | `--pointer-halo` / `--no-pointer-halo` | CLI > env `SIMEARTH_POINTER_HALO` > prefs > default (`off`) | **Hot-swappable** | Drawn from the next frame after the overlay closes. |
| Input | `pointer_size` | `--pointer-size normal\|large\|huge` | CLI > env `SIMEARTH_POINTER_SIZE` > prefs > default (`normal`) | **Hot-swappable** | As above. |
| Input | `gamepad` | `--gamepad` / `--no-gamepad` | CLI > env `SIMEARTH_GAMEPAD` > prefs > default (`on`) | **Hot-swappable** | Opens or closes the gamepads ([GAMEPAD.md](GAMEPAD.md)). |
| Input | `gamepad_speed` | `--gamepad-speed N` | CLI > env `SIMEARTH_GAMEPAD_SPEED` > prefs > default (`100`) | **Hot-swappable** | 25 to 300 percent. |
| Input | `gamepad_deadzone` | `--gamepad-deadzone N` | CLI > env `SIMEARTH_GAMEPAD_DEADZONE` > prefs > default (`20`) | **Hot-swappable** | 0 to 60 percent. |
| Input | `sticky_modifiers` | `--sticky-modifiers` / `--no-sticky-modifiers` | CLI > env `SIMEARTH_STICKY_MODIFIERS` > prefs > default (`off`) | **Hot-swappable** | Shift, Ctrl and Alt stay down for the next key ([ACCESSIBILITY.md](ACCESSIBILITY.md)).  Off releases them. |
| Input | `toggle_right_click` | `--toggle-right-click` / `--no-toggle-right-click` | CLI > env `SIMEARTH_TOGGLE_RIGHT_CLICK` > prefs > default (`off`) | **Hot-swappable** | A change releases a held button. |
| Input | `drag_lock` | `--drag-lock N` | CLI > env `SIMEARTH_DRAG_LOCK` > prefs > default (`0`) | **Hot-swappable** | 0 to 3000 ms.  A change releases a held button. |
| Input | `double_click` | `--double-click N` | CLI > env `SIMEARTH_DOUBLE_CLICK` > prefs > default (`0`) | **Hot-swappable** | 0 to 3000 ms. |
| Input | `key_repeat` | `--key-repeat N` | CLI > env `SIMEARTH_KEY_REPEAT` > prefs > default (`0`) | **Hot-swappable** | 0 to 30 per second. |
| Input | `key_repeat_delay` | `--key-repeat-delay N` | CLI > env `SIMEARTH_KEY_REPEAT_DELAY` > prefs > default (`500`) | **Hot-swappable** | 100 to 3000 ms. |
| Input | `keymap` | `--keymap FILE` | CLI > env `SIMEARTH_KEYMAP` > prefs > default (none) | **Restart required** | The remap file is validated and loaded into the host keymap at boot; validation parses the candidate with `keymap_load_file` before persisting. Clearing the text edit writes/removes the prefs key (`game_dir`/`exe`/`keymap` empty input = clear the prefs override back to default/auto/none; logging `[UI] cleared ...`). |

Excluded intentionally:

- `--help` / `-h` and `--version` / `-V` are meta actions that print and exit
  before boot; not settings.
- `--prefs FILE` selects the prefs file itself.  It is displayed as the
  overlay's prefs path and is preserved across Restart game, as is `--data-dir`.
- The hidden prefs key `device_volumes` holds the volume of each output device.  It is
  written when Volume changes, and a reset of the Audio tab or of everything removes it.
- The hidden prefs key `guide_seen` holds the player's progress in the [guide](GUIDE.md), and `extensions` the [extension packs](EXTENSION_PACKS.md) that are on.
  A reset of the Enhancements tab or of everything removes it.
- The prefs key `window_state` is data that Lovelock writes on a clean close.  It
  is in the settings table as a hidden row (`HOST_SET_HIDDEN`): not shown and not
  in the reset counts, but cleared by **Reset all** and by the reset of the
  Display tab.  See
  [QOL.md](QOL.md#remembered-window).
- Environment-only `SIMEARTH_*` testing/automation variables (`SIMEARTH_KEYS`,
  `SIMEARTH_TRACE`, `SIMEARTH_WATCHDOG`, `SIMEARTH_UI_SCRIPT`, etc.) are not
  settings rows.  `SIMEARTH_ENHANCE_TRACE` remains environment/prefs
  controlled outside the overlay.

### Reset to defaults

**Reset this tab** and **Reset all settings** ask first, with **Cancel** as the
default button:

- **Save reset** removes the saved keys from the prefs file, including duplicates
  and alternative spellings, and keeps every other line.  Live settings change at
  once; the others wait for Restart game.
- **Don't save** changes the live settings until the game closes and leaves the
  file alone.  Settings that need a restart keep their value, and the status line
  says how many.

- Rows fixed by the command line or environment are skipped, their saved values
  stay, and the status line says how many.
- A default that could not work is refused and the saved value is kept.  This
  matters for `game_dir`: without it the next start would ask for the folder
  again.  `save_dir` is kept too, because your planets would seem to be gone.  To
  get that on purpose, clear the row instead.  The save folder cannot be cleared if
  Lovelock is started in the game folder, because it never saves there.  A new
  `game_dir` that is the start folder is accepted; after the restart Lovelock
  [asks for a save folder](QOL.md#started-in-the-game-folder).
- When there is nothing to reset, no dialog opens.

### Safe mode

With `--safe-mode` ([QOL.md](QOL.md#safe-mode-and-recovery)) the title says so and
the page shows the neutral values in use:

- Changing a live setting affects this session only and writes nothing.
- Settings that need a restart are locked.
- The reset dialogs always open, even with nothing to reset, because **Save
  reset** is the way out.  It then calls `host_prefs_repair()`, which comments out
  any line a normal start would reject.
- Once that has worked, Restart game leaves `--safe-mode` out of the new process.
  The other arguments stay, including a value that happens to be spelled
  `--safe-mode`.  If the file could not be repaired, the restart stays in safe
  mode.

## Persistence and precedence

- Saving uses `host_prefs_update_file()` / `host_prefs_remove_key()` in
  `src/recomp/host/host_settings.c`: reads the
  existing prefs file, replaces active occurrences of the key (case-insensitive,
  also under its other spellings such as `save-backups`; first occurrence position wins, later active duplicates dropped)
  or appends `key = value\n` when absent, and preserves comments, blank
  lines, unrelated keys, a UTF-8 byte order mark and the line endings of
  untouched lines.  A missing
  file is created with just that key; invalid values containing CR/LF are
  rejected.  The prefs path is the resolved host prefs path (never in the game
  directory, never `SIMEARTH.CFG`); a write failure keeps the old value/status
  error in the edit dialog.
- Every write of the file, including the first default one, goes to
  `<prefs>.<pid>-<n>.lvtmp` in the same folder and then replaces the original, so
  a full disk or a crash cannot lose it.  The temporary file is removed on
  failure, or after a crash by a start at least a day later.  The file is written in place, without
  that protection, if it has hard links or is a link to a missing file, if the
  folder takes no new files, and on Wii U.  Symbolic links are followed and stay
  links.  A read-only file is never replaced.  `SIMEARTH_PREFS_FAULT=temp|write|publish`
  makes a step fail in tests.
- Values are written using the same syntax the prefs parser accepts
  (`true`/`false`, enum names, decimal volume, path/list text).  Empty text
  input on the optional path rows (`game_dir`, `exe`, `keymap`) removes that
  key from the prefs file (`host_prefs_remove_key`, preserving the other lines)
  and restores the built-in/default/auto behavior with status `Cleared ...
  (restart required)`.
- During the current session, changing a prefs/default row makes it
  `source=prefs`; hot rows are applied live immediately; restart-required rows
  show `[restart]` on the row, `restart needed` in the title bar, `[UI]
  pending_restart id=... value=...` in trace/log, and are saved for the next
  boot.  CLI/env-locked rows remain locked even after other edits.
- Startup precedence is unchanged: CLI > existing environment > host prefs >
  built-in default.  `substitute_resources` now participates in that
  precedence (new prefs key; existing environment untouched when no CLI/prefs
  export applies); `exe` is CLI > prefs.  `--sound`/`SIMEARTH_SOUND`/prefs
  `sound`, `--keymap`/prefs `keymap`, `--enhance`/prefs `enhance`,
  `--game-dir`/`SIMEARTH_DIR`/prefs `game_dir` and volume/mute/save-backups
  precedence are unchanged.

## Hard restart (`Restart game…`)

Opening the action shows a modal with the warning **“Unsaved progress will be
lost.”** and a second line asking to restart with saved settings.  The default
button is **Cancel** so an accidental Enter does not discard progress; the
user must select **Restart** (Left/Right/Tab) or click its button.

Implementation: **self-relaunch**, not in-process reset.  The runtime keeps
extensive static state (CPU/memory image, video/audio threads, overlay
tables, prefs merge, host UI, timers, sound-driver state); reinitializing all
of it safely in one process would be fragile, while a fresh process naturally
revalidates prefs/args and reboots the guest cleanly.

On confirmation, `host_ui_key_event`/`host_ui_mouse_button` set the UI's
restart request; `platform_ui_poll` (after the message/event loop, for scripted
and real input alike) consumes it through `ui_check_host_restart()`, sets
`g_restart_pending` and calls `sim_terminate(0)`:

1. `sim_terminate(0)` runs the same clean shutdown path as a guest/DOS exit:
   close guest file handles, exit enhancements checkpoint, `g_done=1`
   (stops tick/watchdog work), `audio_shutdown()`, exit snapshot
   (`work/exit.bmp`), runtime/miss reports, `sim_substitute_resources_cleanup()`.
2. At the end of `main`, `host_restart_spawn()` restores every environment
   variable Lovelock may have exported from CLI/prefs to its value before the
   start (unset if it was unset).  The list is every table row with
   `HOST_SET_EXPORT`, so a new setting cannot be forgotten.  It then clears the one-shot test-only `SIMEARTH_UI_SCRIPT`, and
   switches to the original startup cwd.  This preserves CLI > env > prefs on
   the child and keeps relative launch arguments/`--data-dir`/`--prefs`
   resolution identical.
3. The native executable path is resolved (`GetModuleFileNameA` on Windows,
   `/proc/self/exe` or `argv[0]` on POSIX) and started with the **original
   `argv[0..argc-1]`** (minus `--safe-mode` after a [saved reset](#safe-mode)) and inherited standard handles (`_spawnv(_P_NOWAIT, …)`
   on Windows, with each argument quoted by `host/win_args.c`; `fork`+`execv` on POSIX).  The child therefore keeps
   RecompLauncher's forwarded arguments, `--data-dir`, `--prefs`, game dir and
   logging setup; it appends to the same `{data}/logs/lovelock.log`, writes
   `{data}/work/`, and uses `{data}/host.ini`.
4. The parent exits **0** after spawning.  If spawning fails (rare), it logs
   `restart failed: <err>` to stderr/the host log and exits **2**; cleanup has
   already run, so the host reports the failure rather than looping.

Headless verification in `tools/host_ui_test.py` covers cancel (no second
boot), confirmed restart with a prefs-only `--data-dir` (two boots in the
merged output, parent exit 0, child boots with `[HOST] sound=config`, both
`host.ini` and logs under the data dir, `work/exit.bmp` from the parent and
child `work/timeout.bmp` under data dir, nothing written to the original cwd).

## Presentation and coordinate spaces

The overlay is drawn on its own surface at window resolution and blended over
the game image **after** the game has been scaled.  Its text therefore stays
sharp at any window size, and guest snapshots, F12 screenshots and saves never
contain it.  With no page open there is no surface, and the presented frame is
byte-identical to a build without the overlay.

| Space | Size | Used by |
|-------|------|---------|
| Guest px | the game's current mode (640x350, 320x200, or the grown canvas) | the game only |
| Client px | the window client area, or the whole screen in fullscreen | the overlay surface, mouse input, `SIMEARTH_UI_SCRIPT` |
| Logical px | client px divided by a whole-number scale | page layout, drawing and hit tests |

The scale is the largest whole number that leaves at least 640x350 logical px,
and never less than 1: 1x at 640x350, 2x at 1280x700, 3x at 1920x1050 and
1920x1080, 6x at 3840x2160.  It does not depend on the guest mode, so a
320x200 mode in a large window still gets a full-size panel.

| Backend | How the surface is blended |
|---------|----------------------------|
| Win32 GDI | premultiplied 32-bit DIB section, `GdiAlphaBlend` into the existing backbuffer |
| SDL2 | ARGB8888 streaming texture copied after the game texture |
| Wii U (SDL2) | same code; the surface covers the game's destination rectangle, and the pointer is drawn on top while a page is open |

The Wii U path shares the SDL2 presentation code but has not been built or run
for this change.

## Accessibility

Two settings on the Display tab change the look of every page Lovelock draws, also
the error page and first-run setup (#59).  The game's own picture, its saves,
screenshots and the dashboard and map exports stay as they are.

- **Menu contrast** (`ui_contrast`; the game's picture has **Colours**, `palette`,
  instead): `high` draws on black, with white borders and
  yellow focus marks that are also thicker, so they do not depend on color.
- **Menu text size** (`ui_text_size`): `large` uses the largest scale that leaves
  320x175 pixels, at least twice the normal one in a window of 640x350 or more.  The
  letters become twice as wide, but only about 1.4 times as high in most places,
  because the pages change to their compact layout with a lower font.
- **Auto**, the default of both, follows Windows: a contrast theme, or a text size
  of 150% or more under Settings > Accessibility.  Lovelock looks again when its
  window gets the focus.  On Linux, macOS and Wii U, auto is the normal look.

Everything works without a mouse.  Tab and Shift+Tab go through a page's list and
buttons, except in the settings, where they change the tab and the arrow keys reach
every row.  Nothing has to be confirmed within a time.  The 0.4 seconds in which a
new question ignores clicks do not apply to keys.

Lowest contrast ratios, checked by `tools/host_tests/widgets_test.c`:

| Theme | Text on its background | Borders and focus marks | WCAG 2.2 |
|-------|------------------------|-------------------------|----------|
| normal | 4.6:1 | 4.1:1 | AA (4.5:1 and 3:1) |
| high | 7.1:1 | 9.3:1 | AAA for text (7:1) |

`layout_check()` draws a page in each look at 640x350 and in the normal one at
320x200.  It fails for text that is cut off, clipped, outside its panel, covered, on top of
other text or too low in contrast against the pixels behind it, and for a page that
does not show its focus.  Text the page also shows in full elsewhere, such as a
shortened list entry, can be excused by the test.  Set `LOVELOCK_LAYOUT_DUMP` to a
folder to get the pictures.  A test can replace the system's answer with
`SIMEARTH_SYSTEM_LOOK=contrast,large`.

Not covered: screen readers cannot read the pages (Lovelock can [read them
aloud](SPEECH.md) itself), there is no reduced motion setting
(the pages do not animate), and the game's own windows keep their fonts and colors.

**Manual check on a real desktop**, for the Win32 and SDL2 builds:

1. Set both settings to `high` and `large`; open each page of the F9 menu and read it.
2. Unplug the mouse and use every button of every page.
3. With both on `auto`, turn a Windows contrast theme on and off while Lovelock
   runs, and set the text size to 150%; the pages follow when you switch back.
4. Repeat 1 in fullscreen and on a monitor at 200%.

## Reference page

Ctrl+F2 opens a searchable reference to Lovelock and SimEarth, and closes it
again.  Keys and clicks do not reach the game meanwhile, but its time keeps
running: pause it first if it should wait.  The shortcut can be changed like every
[host shortcut](QOL.md#host-shortcuts).

The game has no use for Ctrl+F2.  Its keyboard interrupt handles F1 (table
`DS:9643`): alone it toggles a state byte at `1692:0137`, and with Ctrl, Alt or
Shift it clears it (`fn_1712E`), so Ctrl+F1 is taken.  Its main loop handles plain
F2 to F8 (table `DGROUP:1052`, `fn_0526F`): they open File, Windows, Models,
Graphs, Options, Speed and DataSound.

| Input | Does |
|---|---|
| Typing | search titles, texts and extra words; every word must match |
| Up/Down, PageUp/PageDown | choose a topic, or scroll the text while reading |
| Enter, Tab | switch between the topics and the text |
| Space | next page while reading |
| Esc | from the text back to the topics, then close |
| Mouse | click a topic, wheel or scroll bar over either part, Close/Back button |

From 560 x 240 logical pixels the topics and the text are side by side; a smaller
view shows one at a time.

The topics are the table in `src/recomp/host/reference_entries.c`; the page is
`page_reference.c`.  To add one:

- Give it a permanent `id`.  Its text keys are `reference.<id>.title` and
  `reference.<id>.body`.
- Write the text yourself.  Do not copy or closely rewrite the manual, the game's
  Help or a website.  Name the evidence for statements about the game in
  `source`, and leave out what is not known.
- Write `{action_id}` for a shortcut, never the key itself, so that a changed
  shortcut is shown correctly.
- **A new host action needs a topic** with its id in `actions`; one topic can cover
  several, separated by spaces.  `tools/host_ui_test.py --selftest-only` reads the
  ids of all `HostActionDef` tables in `src/` and fails if one has no topic, also
  in hosted CI.  Lovelock prints a `[HOST] reference:` line at startup as well.

`tools/host_tests/page_reference_test.c` checks the table and the page.

## Building an overlay page

Add one file per page under `src/recomp/host/`.  Describe the page with a
`HostPageDef`, register it on the shared registry, then open it by id:

```c
#include "host_pages.h"
#include "host_text.h"

static void hello_render(void *user, HwCtx *c)
{
    HwRect r = { (c->view.w - 240) / 2, 40, 240, 60 };
    (void)user;
    hw_panel(c, r);
    hw_text_box(c, hw_rect_inset(r, 8, 8), HW_FONT_14,
                host_text("hello.body", "Hello from a page."), 2,
                hw_color(c, HW_COL_TEXT));
}

static const HostPageDef g_hello = {
    .id = "hello", .layer = HOST_PAGE_MODAL, .render = hello_render,
};

/* after host_ui_init() */
host_pages_register(host_ui_pages(&g_host_ui), &g_hello, NULL);
host_pages_open(host_ui_pages(&g_host_ui), "hello");
```

- **Layers.**  `HOST_PAGE_MODAL` pages stack over a dimmed game and take every
  key, character and mouse event.  If the page ignores Escape, it
  closes; if it ignores F9, every page closes.  Return `HANDLED` to cancel something
  first.
  `HOST_PAGE_HUD` pages are drawn without dimming; they see input only while no
  modal page is open, and events they ignore go on to the game.  A HUD page that
  takes a button press also gets its release.
- **Keys.**  `key` receives the held modifiers as `HOST_UI_MOD_*` bits.  Test
  Ctrl shortcuts with `hw_mods_ctrl(mods)`.  A, C, V and X arrive as keys only
  with Ctrl held; otherwise letters arrive through `chr`.
- **Text fields.**  Pass unhandled keys to
  `hw_field_key(&f, key, mods, host_clipboard())`, characters to
  `hw_field_char()` and mouse events to `hw_field_mouse()`, and show
  `host_text_field_note(&f)` when it is not empty.
- **Guest input.**  Opening the first modal page releases held guest keys and
  buttons and shows the OS pointer; closing the last one undoes it.  Pages do
  not handle this themselves.
- **Layout.**  Compute rectangles from `HwView` in one function that both
  render and input use, so drawing and hit tests cannot disagree.  Add
  interactive widgets to an `HwItems` list in tab order;
  `hw_items_focus_step()` and `hw_items_hit()` skip disabled ones.
- **Widgets.**  `hw_panel`, `hw_button`, `hw_tooltip`, `HwScroll`, `HwList`,
  `hw_tabs_*`, `HwTextField` and the line chart in `host_chart.h`.  Bound any region with `hw_clip_push/pop`.
- **Redraws.**  Pages redraw after input, open/close and size changes only.
  Call `host_pages_invalidate()` when something else changes, such as live data.
- **Questions.**  A page that asks something calls `host_pages_question()` when the
  question appears.  Clicks in the next 0.4 seconds are ignored, so a double-click on
  the control that opened it cannot answer it.  Make Cancel the default.
- A drag always ends with a button-up.  If the window loses the focus or the mouse
  capture first, the backend sends one with `host_pages_release_buttons()`.
- **Colors** come from the `HwTheme` table by role (`hw_color(c, HW_COL_...)`),
  never as literals, so that a page also has a high contrast look.
- **Sizes.**  Everything must fit a view of 320x175 (`HW_VIEW_MIN_W/H`), which large
  text uses.  Give a small view `HW_FONT_8`, wrap hints and messages with
  `hw_text_lines()`, and use `hw_button_row()` for buttons.
- **Focus.**  Tab must reach every button, and the focused widget must show it.  The
  widgets do that when they get `HW_FOCUSED` or `HW_SELECTED`; mark anything else
  with `hw_focus_ring()`.  `hw_focus_key()` moves between one list and its buttons.
- **Layout check.**  Call `layout_check()` from `tools/host_tests/layout_audit.h` in
  the page's test, in each state the page can have.  `host_ui_test.py` fails for a
  page without one.  See [Accessibility](#accessibility).
- **Text** is UTF-8.  Wrap every user-visible string in
  `host_text("page.key", "English")`.  Characters CP437 has are drawn from the
  BIOS fonts; accented Latin-1 letters it lacks fall back to the base letter;
  anything else shows a hollow box.  Convert guest strings with
  `hw_cp437_to_utf8()`.  There is no CJK font.

- **Reading aloud.**  Pages made of these widgets are read aloud without extra code.
  `render` then runs with `c->surface` NULL.  Each modal page needs a `SPEAKS()` check in
  its test ([SPEECH.md](SPEECH.md#new-pages)).

Every build picks up `src/recomp/host/*.c` automatically; see
[ADDING_FEATURES.md](ADDING_FEATURES.md#5-new-source-files).

## Planet dashboard

`src/recomp/host/page_dashboard.c` (#52) charts the game's own graph history
and exports it.  It only reads the game: it adds no samples, changes no state
and never appears in saves.  While the page is closed it does no work.  Open it
with F9, **Planet dashboard**; Esc returns to the menu.

| Input | Action |
|-------|--------|
| Up/Down, Home/End, or a click on a row | choose a series |
| Space/Enter, or the click | show or hide it |
| Left/Right, or the pointer over the chart | read out an older sample |
| Tab / Shift+Tab | move to Export CSV, Export PNG, Close |
| Esc / F9 | back to the menu / to the game |

**What is plotted.** The 15 categories of the game's History window, up to 31
samples each, exactly as stored (0 to 239).  Stored samples are scaled and
clamped by the game, so they are graph heights, not game values.  Where the
source counter is known, the page and the CSV also give the range of counter
values that produces the stored sample; at 239 only a lower bound is known.
The game stores no date with a sample, so the x axis counts samples.

| Series | Stored sample | Game value |
|--------|---------------|------------|
| Sea Temperature, Air Temperature, Rainfall | verified | exact map mean, 0..255 game scale |
| Population | verified | range of 10, in millions |
| BioMass | verified | range of 120, unit unknown |
| Diversity | verified | range of 12, unit unknown |
| Fossils, Atomic fuel | verified | range of 500, unit unknown |
| Food | verified | range of 100, unit unknown |
| CO2, O2, CH4 | verified | unknown: passes through an undecoded curve first |
| War, Plague, Pollution | verified | unknown: a running average of undecoded inputs |
| Rows 0, 5 and 8 | not shown | no category uses them |

DaisyWorld records only Air Temperature, BioMass and Diversity
(`daisyworld_temperature_update`).  The other series are greyed out there, marked
"not recorded on this planet", left out of the chart and left empty in the CSV.
Every other planet records all 15.

OMEGA energy has no history row, so only its current value is shown.  "Now"
lines use the live counters, and exist only for counters stored in a save.

**When it reads.** A step updates the rows one at a time and can run the UI in
the middle.  The page therefore copies the history from
`runtime_set_main_loop_hook()`, which runs between steps, at most 10 times a
second.  If a game message is open it says it is waiting.  The chart, CSV and
PNG all use the same copy.

**Exports** go to `work/dashboard_<date>_<time>.csv` or `.png`, next to the
screenshots.  An existing file is never replaced.  If `work/` is inside the
original game folder, also through a link or another letter case, the page
refuses and writes nothing (`export_dir_check()`); use `--data-dir`.

## Headless backend and tests

`HostUi` and everything under `src/recomp/host/` are platform-independent.  The
Win32 and SDL2 code only translates OS events, feeds the shared API client px,
and blends the finished surface.  `host_ui_render_rgb(ui, rgb24, w, h)` and
`HostUiHeadless` (`host_ui_headless_*`) do the same in memory for tests.

### `SIMEARTH_UI_SCRIPT`

Test-only scripted input, a `;`-separated list of `ms:event`:

| Event | Meaning |
|-------|---------|
| `key:NAME` | `UP` `DOWN` `LEFT` `RIGHT` `ENTER`/`RETURN` `ESC`/`ESCAPE` `BACKSPACE`/`BS` `DELETE`/`DEL` `TAB` `BACKTAB` `SPACE` `HOME` `END` `PGUP` `PGDN` `F9` |
| `char:41` / `str:text` | one character by hex code / literal text |
| `mouse:x:y:btn:down` | button 0 (left) or 1 (right), pressed (1) or released (0) |
| `move:x:y` | pointer movement |
| `wheel:x:y:n` | n notches, positive = up |
| `click:x:y` | a left click through `ui_wndproc` or the SDL mouse handler; it reaches the game when no page is open |
| `motion:dx:dy` | move a simulated system pointer by that much and send the event to the backend; it starts at the center.  Only without a window |
| `button:x:y:1:1` | one press (last number 1) or release (0) of the left (0), right (1), middle (2) or a side button (3 back, 4 forward), the same way as `click`; button -1 only moves the pointer.  Without a window, left and right do not reach Lovelock's pages; use `mouse` there |
| `press:CTRL+V` / `down:CTRL` / `up:CTRL` | native key events through `ui_wndproc` or the SDL key handlers; they reach the game when no page is open.  Letters, digits, `CTRL` `SHIFT` `ALT` `ENTER` `ESC` `BACKSPACE` `TAB` `SPACE` `F1`..`F12` `INSERT` `DELETE` `HOME` `END` `PAUSE` and arrows |
| `window:focus` / `blur` / `minimize` / `restore` | that event through `ui_wndproc` or the SDL window handler; no window changes |
| `crash:HOW` | crash now: `kill` ends the process, other words as in `SIMEARTH_CRASH_TEST` ([CRASH.md](CRASH.md)) |
| `pad:connect` / `pad:down:A` / `pad:axis:LX:32767` ... | a gamepad; see [GAMEPAD.md](GAMEPAD.md#tests) |
| `window:start-unfocused` | SDL2 windows, including SDL's `dummy` driver: act as if the window opened without focus.  The time is ignored |
| `clip:text` | fill the in-memory clipboard (63 bytes at most; `clip:` empties it) |
| `dpi:n` | from now on every monitor has this scaling, 96 = 100% (needs a window, such as SDL's dummy driver) |
| `winpos:x:y` | move the SDL window; with `SIMEARTH_UI_MONITORS` this can be to another simulated monitor |
| `stall:ms` | sleep on the main thread, like a busy PC; see [TESTING.md](TESTING.md#script-holds) |
| `snap:name` | write the composed client area to `work/ui_<name>.ppm` |
| `shot:save` / `shot:copy` / `shot:reveal` | the F12, Ctrl+F12 and Shift+F12 screenshot actions (guest frame only, never the overlay) |

**Positions are client px**: the pixel of the window client area (or screen, in
fullscreen) that a real mouse would report, never guest px.  At 2x, the row
drawn at logical (100, 50) is clicked at 200,100.

With `SIMEARTH_HEADLESS=1` there is no window, so the client area is 640x350 at
scale 1, where client, logical and guest px coincide.
`SIMEARTH_UI_CLIENT=WxH` picks another size and `WxH:full` uses fullscreen
geometry (the game at a whole-number scale, centered on black).  A snapshot from
a Win32 build goes through the real GDI compositor using memory DCs.

The script is read only when set and is cleared before a restart, so it does not
replay in the child.

### Running the tests

```powershell
py -3.14 tools/host_ui_test.py --selftest-only
py -3.14 tools/host_ui_test.py --selftest-only --compiler msvc
py -3.14 tools/host_ui_test.py --selftest-only --only widgets_test
py -3.14 tools/host_ui_test.py --exe build/Lovelock.exe
py -3.14 tools/host_ui_test.py --exe build/sdl/Lovelock.exe
```

`--selftest-only` needs no game files and runs in hosted CI.  It builds and runs
every C test it finds:

| Test | Checks | Covers |
|------|--------|--------|
| `tools/host_tests/error_page_test.c` | 28,158 | recorded errors, copied details, the error page at several sizes, its buttons and every way to close it; the pre-boot page host without a window |
| `tools/host_ui_test.c` | 396 | the settings page: inventory, source locks, prefs writer, editing, clipboard, mouse and keyboard, restart decision |
| `tools/host_tests/host_settings_test.c` | 8,945 | the settings table: complete rows, parsing, precedence, export and restore, prefs file and template, safe mode and repair |
| `tools/host_tests/settings_tabs_test.c` | 4,014 | every tab, setting and action by keyboard alone and by mouse alone; the mixer rows, meters and test tone; caret and clipboard keys in every text row; both resets, saved or not, locked rows and refused defaults; safe mode |
| `tools/host_tests/widgets_test.c` | 897 | blending, scaling, clipping, UTF-8/CP437, wrapping, focus, scroll, list, tabs, field, tooltip, the themes and their contrast |
| `tools/host_tests/host_theme_test.c` | 40 | which look the settings and the system choose |
| `tools/host_tests/pages_test.c` | 130 | page stacking, input routing, lost button releases, modifiers, redraw caching |
| `tools/host_tests/clipboard_test.c` | 495 | selection, shortcuts, paste against typing (NUL, newline, overlong, invalid UTF-8), empty and failing clipboards |
| `tools/host_tests/win_args_test.c` | 13 | quoting of restart arguments on Windows, checked with a real child process |
| `tools/host_tests/settings_render_test.c` | 262,561 | the settings page at 11 client sizes from 200x110 to 3840x2160: closed-frame identity, visible rows, hit tests |
| `tools/host_tests/dashboard_test.c` | 115,747 | history reader bounds, chart, dashboard page, CSV and PNG exports, guest memory unchanged |
| `tools/host_tests/events_test.c` | 87,155 | the event log: decoding notices, repeats, planets, a full list, the page by keyboard and mouse at 4 sizes |
| `tools/host_tests/extension_packs_test.c` | 14,941 | the sample pack; damaged, hostile and incompatible packs; links and limits; turning on and off; the page |
| `tools/host_tests/guide_test.c` | 31,858 | the guide: saved progress, the game's windows, what ticks off each step, the panel at 6 sizes, the page by keyboard and mouse |
| `tools/host_tests/save_catalog_test.c` | 92 | saved planets: listing, damaged files, previews equal to the map viewer; copy, rename, remove, trash; the game folder stays unchanged ([SAVE_MANAGER.md](SAVE_MANAGER.md)) |
| `tools/host_tests/page_saves_test.c` | 130,477 | the Saved planets page by keyboard and mouse at 6 client sizes, list and grid |
| `tools/host_tests/open_files_test.c` | 11,949 | recent planets and their page, open requests, `--open`, handing a file to another process, the desktop association against made-up targets |
| `tools/host_tests/assist_test.c` | 3,256 | the [assists](ASSISTS.md) and their page by keyboard and mouse at 5 client sizes |
| `tools/host_tests/mapview_test.c` | 1,561,838 | map viewer: classes, palette, every pixel, picking at every zoom, sizes, DaisyWorld, no planet, PNG export, guest memory unchanged |
| `tools/host_tests/host_actions_test.c` | 895 | host shortcuts: key names, dispatch, release after focus loss, conflicts, capture, profiles, damaged and newer files |
| `tools/host_tests/page_hub_test.c` | 33,607 | the menu: entries, keys, mouse at 3 sizes, commands sent, refused and withdrawn, pause, messages, redraws |
| `tools/host_tests/page_shortcuts_test.c` | 12,217 | the Keyboard shortcuts page by keyboard and mouse at 4 client sizes |
| `tools/host_tests/save_recover_test.c` | 15,214 | recovery after a crash: the session log and its lock, which copies count, damaged and missing ones, the page at 5 client sizes, in every look and read aloud ([RECOVERY.md](RECOVERY.md)) |
| `tools/host_tests/device_volumes_test.c` | 265 | the volume of each output device as one prefs line: names with special characters, SDL's numbers, damage, a full line |
| `tools/host_tests/page_audio_test.c` | 12,781 | the Output device page by keyboard and mouse at 3 client sizes; missing, returning and many devices; the selection after a refresh; a locked setting |
| `tools/host_tests/page_reference_test.c` | grows with the topics | the reference: every topic's id, source, length and characters, live shortcut names, search, scrolling, levels of Esc, mouse, 8 client sizes |
| `tools/host_tests/script_clock_test.c` | 46 | the script clock and its holds ([TESTING.md](TESTING.md#script-holds)) |
| `tools/host_tests/save_sync_test.c` | 143 | names of conflict copies and names that are not, unfinished saves, files held open (Windows), reasons for the player |
| `tools/host_tests/save_bundle_test.c` | 85,076 | bundles of planets: round trip, every changed byte and cut, hostile names, taken names, the game folder, the page at 3 sizes |
| `tools/host_tests/window_size_test.c` | 4,764 | window size for each `scale`, aspect and monitor scaling, and moves between them |
| `tools/host_tests/window_state_test.c` | 970 | the remembered window ([QOL.md](QOL.md#remembered-window)): text format and damage, monitor changes, clamping, overrides, tracking, one-off options, reset |
| `tools/host_tests/host_dpi_test.c` | 590 | monitor scaling at 100 to 300% ([QOL.md](QOL.md#monitor-scaling)): sizes, moving there and back, units, pointer, placement |
| `tools/host_tests/host_motion_test.c` | 22 | reduced motion: the three values, GTK and KDE settings files |
| `tools/host_tests/host_palette_test.c` | 1,459 | color sets: distances with simulated color blindness, contrast, hues, exact original when off, patterns of the map viewer ([VIDEO.md](VIDEO.md#color-sets)) |
| `tools/host_tests/host_present_test.c` | 31,001 | where the game frame goes, mouse mapping and filters ([VIDEO.md](VIDEO.md) section 6) |
| `tools/host_tests/pointer_motion_test.c` | 421 | pointer speed and acceleration: exact distances, fractions, edges, leaving the window, a system that refuses |
| `tools/host_tests/pointer_aid_test.c` | 520 | reading the game's pointer without writing, ring and larger pointer at 8 client sizes, when they are redrawn |
| `tools/host_tests/log_line_test.c` | 30 | trace lines reach stderr in one write, at once and complete, also when long or from two threads |

To add one, create `tools/host_tests/<name>_test.c`, include `host_test.h`, and
list the sources it links (or `none`) in a `host-test-sources:` comment.  Nothing else needs
registering.  A test that links `host_settings.c` includes `settings_stubs.h` for
the callbacks named in the table.

`tools/settings_golden_test.py` runs the finished program in 603 ways and
compares `--help`, the generated prefs file, messages, exit codes and merged
values with `tools/golden/host_settings.json`, recorded before the settings moved
into the table and extended for each option added since.

With `--exe` the runner also boots the game headlessly: 14 settings, prefs,
reset and restart cases, 20 shortcut and menu cases (below), 5 mute cases that send
focus and minimize events in every order, then 5 client areas (640x350, 1280x700, 1920x1050 and two
fullscreen sizes).  An SDL2 build adds 3 cases that run its real window code on
SDL's invisible `dummy` video driver at scales 1x to 3x, 4 that check
the focus at the start, and others that save and
restore the window there.  Two more cases check that a headless run ignores the
remembered window.  Each client case
checks that frames before opening and after closing hold only exact scaled game
pixels, that the panel border sits on the expected client pixels, and that
scripted clicks hit the widgets drawn there.

The display cases boot with other filter, aspect, scaling, curvature, gamma and color settings in 16
client areas, windowed and fullscreen.  Each checks where the picture is, how its
pixels look, that native clicks near all corners reach the right game pixel, and
that F12 still saves the plain 640x350 frame.  An SDL2 build adds three on the
`dummy` driver: opening at 4:3, and changing filter, aspect and gamma in the settings, which
must resize the window and save them; and a video mode change in
fullscreen.

The shortcut cases send `press:`/`down:`/`up:` events and compare the exact
`[IRQ09]` make/break list the game received: none while a page is open, the
usual ones when it is closed, and matched pairs when Ctrl or Alt is held across
opening or closing.  They also check each default host shortcut, changing and
reloading them, keys that stay held, a file from a newer version, and that `SIMEARTH_KEYS` skips them.

In the menu cases, a run opens each kind of entry and checks which page is on top and
which keys the game gets; another picks Save without a planet, Quit while Help is in
the way, and Quit again, which must exit with code 0.  Two more click where Restart
will be, too soon after its question opens and later.  The `lovelock_menu` playtest
covers a running planet: time stops and goes on, the player's pause stays, and Save,
Load with its question and Quit go through.

## Real-window manual verification checklist

Automated tests are headless by project policy; real window rendering/input
needs a manual pass on a Windows interactive desktop (and optionally Linux/
WSLg) for both Win32 GDI (`scripts\build.ps1 -Release`) and SDL2
(`build\sdl\Lovelock.exe`):

1. Launch normally with no options; confirm the game/splash behaves exactly as
   before, F9 is not delivered to the guest, and no `[UI]` output appears.
2. Press F9 mid-game and try each entry of the menu with the keyboard and the mouse:
   Save must show the game's file window in front.  Then press Ctrl+F9: confirm the
   dimmed, centered overlay drawn over the
   game frame, title/footer text legible, selected row highlighted, and the OS
   arrow cursor visible; guest simulation continues behind it and guest
   keyboard/mouse input is paused (mouse movement/clicks/keys do not affect the
   game).
3. Keyboard: visit all seven tabs with Tab/Shift+Tab and again with arrow keys
   only, and read each description; check every row and action with
   arrows/Home/End; change scale (window resizes live), fullscreen (toggles
   and restores), volume/mute (audio changes live), save backups; confirm
   status line reports Saved/apply or restart required and title shows
   `restart needed` when applicable.
4. Mouse: click each tab; hover highlights and changes the description, click row left/middle/right zones changes values,
   click text row opens edit, type/Backspace/Enter saves, click OK/Cancel
   buttons, click Close overlay; verify clicks never reach the guest.
5. Text edit: edit `enhance` (empty→`none`), `keymap`, `exe`, `game_dir`;
   verify invalid paths/enhance lists show an inline error and stay in edit,
   Esc cancels without changing prefs; verify long paths clip cleanly.
6. Launch with `--volume 42 --sound pc --scale 1` (and/or env vars): confirm
   rows show `[CLI]`/`[ENV]` and refuse edits with a status message; prefs file
   stays unchanged for locked rows.  Check prefs file comments/other keys are
   preserved after edits and that `SIMEARTH.CFG`/game dir are untouched.
7. Restart: press Ctrl+F9, select Restart game…, verify modal text warns about
   unsaved progress and default focus is Cancel; Enter/Esc cancels and resumes
   guest input; select Restart and confirm; parent exits cleanly, new window
   starts with original args/settings (e.g. changed restart-required `sound`
   now applied), logs/data dir preserved.  Repeat while in fullscreen and while
   a save/load path is open (progress discard is expected only after confirm).
   Then try Reset this tab and Reset all settings, cancelled and confirmed,
   with and without a `--volume 42` lock.
8. Focus loss: hold a guest key/mouse button, open F9, alt-tab away and back;
   confirm no stuck input and overlay remains responsive; close then confirm
   guest keys/mouse work again.
9. Resize/fullscreen while open: the panel re-centers and its text stays sharp
   at 1x/2x/3x/fit/fullscreen and in alternate modes (V/e/M/m/H/T/2); mouse
   hit-testing matches drawn rows, including on a scaled (high-DPI) desktop.
   Shrink the window until the list scrolls, then use the wheel and drag the
   scrollbar thumb past the window edge.
10. SDL2-specific: verify arrow cursor appears/disappears (transparent
    cursor restore), SDL_TEXTINPUT editing works for letters/digits/punctuation,
    and F9/F11/F12/Alt+Enter are swallowed only as host shortcuts while open.
11. Clipboard, on Win32 GDI and SDL2.  Automated tests never touch the real
    clipboard, so this is its only check: edit `keymap`, paste a path copied from
    another program, select part of it with Shift+arrows and with the mouse, copy
    and cut it, and paste it into another program.  Try an empty clipboard, an
    image, several lines and accented text, and read the message each time.
    Hold Ctrl while pressing F9 and while closing; the game must not act as if
    Ctrl were stuck.  With the overlay closed, Ctrl shortcuts act as before.

12. Host shortcuts, on Win32 GDI and SDL2: change fullscreen to another key, use
    it, restart and use it again.  Try a key the game uses and one another function
    has.  Switch windows while a new shortcut is awaited; the old one must stay.
    On a non-US layout, check that the page shows the characters on your keys.
    On Linux, type AltGr characters in the game with an Alt+letter shortcut assigned:
    AltGr may arrive as plain Alt and trigger it.  With Esc and Caps Lock swapped,
    the key that acts as Esc must cancel a capture.
    Clear every menu key, then open the menu with Ctrl+Shift+F9.

Not implemented / limitations: pasting into the game's own text fields,
Ctrl+arrow word movement, undo, macOS Command-key shortcuts, non-ASCII text
editing in the settings page (its fields accept printable ASCII only, although
`HwTextField` supports UTF-8), CJK glyphs, physical Linux/macOS manual window
verification, and live hot-apply for the restart-required rows listed above
(they are intentionally configured via the confirmed restart).
