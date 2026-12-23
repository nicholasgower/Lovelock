# Changelog

## Unreleased

### Added

- **Lovelock's menus in German (`docs/LOCALIZATION.md`, #75):** **Language** on the
  Display tab, `--language`, `SIMEARTH_LANGUAGE` or prefs `language` choose the language
  of everything Lovelock itself shows or reads aloud.  The default is
  English; `auto` follows your system.  The German is a machine translation that no native speaker has checked yet.
  Text files make corrections and more languages easy.  The game stays in English.
- **High contrast and large text for Lovelock's menus (`docs/OVERLAY.md`, #59):**
  **Menu contrast** and **Menu text size** on the Display tab change every page
  Lovelock draws, including the error page and first-run setup.  Both follow Windows
  unless you choose: a contrast theme, or a text size of 150% or more.  Tab now
  reaches the buttons of the sound device, shortcut and reference pages, and text
  that was cut off in small windows now fits.  The game itself looks the same.
- **Gamepad support (`docs/GAMEPAD.md`, #48):** connect a gamepad and play, next to
  the mouse and keyboard.  The left stick or directional pad moves the pointer, A
  clicks, B cancels, the right stick scrolls the map, and Start opens the Lovelock
  menu, which the gamepad can use too.  The buttons follow the SNES version, and you
  can change them on the Keyboard shortcuts page.  The
  pointer speed, stick deadzone and a switch are on the Input tab of the settings.
  The Windows and Linux releases have it; a Windows build without SDL2 does not.
- **Menus read aloud (`docs/SPEECH.md`, #60):** Lovelock can read its menu, settings,
  reference, guide, saved planets and messages aloud with your system's voice.  Turn on
  **Read menus aloud** on the Audio tab or press Ctrl+F10; Ctrl+Shift+F10 reads the page
  again.  The game's own picture cannot be read.  Off by default; works offline on
  Windows and, with speech-dispatcher, on Linux.  Also `--speech` and `--speech-rate`,
  `SIMEARTH_SPEECH` and `SIMEARTH_SPEECH_RATE`, or prefs `speech` and `speech_rate`.
- **Easier keys and clicks (`docs/ACCESSIBILITY.md`, #63):** new options on the Input
  tab help if you cannot hold keys or buttons, or press them quickly.  Shift, Ctrl and
  Alt can stay down for the next key, a mouse button can stay down until you click
  again, you can have more time for a double-click, and a held key can repeat in the
  game's text fields.  All of them are off by default.
- **Ready-made profiles (`docs/ACCESSIBILITY.md`, #63):** play with only a keyboard, only a
  mouse, or a mouse and one hand on the keyboard.  Choose one on the Keyboard shortcuts
  page under **New profile**.  It first shows its shortcuts and the settings it changes.
- **Mouse buttons as shortcuts (`docs/QOL.md`, #63):** the middle and side buttons can have
  any function of the Keyboard shortcuts page.  They do nothing until you choose one.
- **Pause when you look away (`docs/QOL.md`, #29):** turn on **Pause unfocused** or
  **Pause minimized** on the Enhancements tab to stop time while another window is
  active or while the game is minimized.  Coming back brings back the speed you had,
  and a planet you paused yourself stays paused.  Both are off by default and work
  alongside **Pause while open**.  Also `--pause-unfocused` and `--pause-minimized`,
  `SIMEARTH_PAUSE_UNFOCUSED` and `SIMEARTH_PAUSE_MINIMIZED`, or prefs
  `pause_unfocused` and `pause_minimized`.
- **First planet checklist (`docs/GUIDE.md`, #22):** a small panel with five things to
  try on your first planet, ticked off as you do them.  It never stops the game or
  takes its keys.  Off by default; turn it on under **Guide** in the F9 menu.
- **Autosaves (`docs/AUTOSAVE.md`, #30):** Lovelock can save your planet by itself:
  every few minutes, after a number of years on the planet, and when you quit.  Turn
  on **Autosave** on the Saves tab of the settings; it is off by default.  The newest
  five for each planet name are kept in `work/autosaves`, apart from your own saves.
  An autosave never interrupts you and waits while a menu or dialog is open.
- **Saved planets (`docs/SAVE_MANAGER.md`, #34):** the F9 menu has a page that lists
  your planets, quick saves and backups with a small map, name, type and date.  Load,
  copy, rename or remove them there.  Removed files go to the trash if your system has
  one, and Lovelock always asks first.
- **Open planets directly (`docs/OPEN_FILES.md`, #37):** drop a `.pla` file on the
  window, or start Lovelock with `--open` and the file.  If Lovelock is already running,
  the planet opens there.  **Recent planets** in the F9 menu lists the last ten planets
  you saved or loaded, and can make your desktop open `.pla` files with Lovelock.  That
  is off until you turn it on, applies only to your user account, and can be undone.
  Lovelock asks first if you would lose unsaved progress.  Dropped files and the list
  can be turned off on the Saves tab of the settings.
- **Go on where you stopped (`docs/OPEN_FILES.md`, #32):** set **Start with** on the
  Saves tab to `last` to load your last planet at the start, or to `recent` to choose
  from your recent planets.  The game still shows its title and asks its
  copy-protection question.  Without this setting Lovelock starts as before.
- **Explain new windows (`docs/GUIDE.md`, #24):** a small card says what a game window
  is for the first time you open it.  Off by default; turn it on, or read the cards
  again, under **Guide** in the F9 menu.
- **Picture controls (`docs/QOL.md`, #46):** the settings have a new Picture tab.
  Tune the CRT filter's scanlines, colour mask and softness, bend the screen, darken
  its edges, and change brightness and gamma with any filter.  Changes show at once,
  and the defaults look the same as before.
- **Pointer speed and visibility (`docs/QOL.md`, #50):** the Input tab of the
  settings has a pointer speed, an optional acceleration, a ring around the game's
  pointer and a pointer two or three times as large.  The ring and the larger
  pointer are not in screenshots.  All are off by default.
- **Import and export (`docs/SAVE_BUNDLES.md`, #39):** F9 > Import and export puts planets,
  and backups if you like, into one file for another computer or to share.  An import shows
  what is in the file before it copies anything, and never replaces a planet unless you
  choose that; the old one is backed up first.  Damaged or unsafe files are refused.  Also
  on the command line with `--export-saves` and `--import-saves`.
- **Undo for land edits, experimental (`docs/MAP_UNDO.md`, #56):** turn it on in F9 >
  Settings > Enhancements.  Ctrl+Backspace then undoes painting, raising and lowering
  land in the Edit window, and Ctrl+Shift+Backspace redoes it.  Pause first: land
  that the planet has changed since is left alone.  Placing, moving and events
  cannot be undone.  Off by default.
- **Guided goals (`docs/GUIDE.md`, #58):** three goals for a Random World, from first
  life to a growing civilization, with your progress and hints in a small panel.  The
  game itself does not change.  Off by default; under **Guide** in the F9 menu.
- **Extension packs (`docs/EXTENSION_PACKS.md`, #77):** share topics for the Reference,
  shortcuts and picture settings as a folder.  Put a pack into `extensions` in your data
  folder and turn it on under **Extension packs** in the F9 menu, which shows what it
  holds first.  Packs are off until you turn them on.  They contain no programs and
  cannot change the game's rules or your saves.
- **Native Wayland windows on Linux:** start Lovelock with `SDL_VIDEODRIVER=wayland`
  for a sharp picture on scaled monitors.  It also works on Wayland systems without
  XWayland now.  Please report how it does on your desktop: it has only been tested
  without a screen.
- **Assists (`docs/ASSISTS.md`, #57):** the F9 menu has an Assists page that makes the
  planet you are playing easier.  Have fewer random disasters or none, and get the
  energy you spend straight back.  Both are off unless you turn them on.  The menu and
  the window title show when one is on.  They end when you start or load a planet or
  close Lovelock, and saves stay ordinary planet files.
- **Colour sets (`docs/QOL.md`, #61):** **Colours** on the Picture tab changes the
  game's 16 colours for protanopia, deuteranopia or tritanopia, or for more contrast.
  Saves and screenshots keep the game's own colours.
- **Reduce motion (`docs/QOL.md`, #64):** hides the moving sound meters and shows fewer
  messages, for longer.  On the Picture tab; by default it follows Windows, KDE or
  GTK.  The game itself does not change.
- **Restore a backup (`docs/SAVE_MANAGER.md`, #36):** the Backups tab of that page shows
  which file each backup came from, and when and why it was made.  Restore puts it back
  or saves it as a new file, and loads it.  The file it replaces is backed up first.
- **Limits for old backups (`docs/AUTOSAVE.md`, #38):** all backups are kept, as before.
  On the Saves tab you can set how many to keep of each planet file, and a limit for the
  space.  Your own saves, everything from the last 7 days, the newest good backup and all
  backups from earlier versions are never removed.
- **Clean up in Saved planets (`docs/SAVE_MANAGER.md`, #38):** a button on the Backups and
  Autosaves tabs shows how many old files your limits would remove, how much space that
  frees and why the others stay.  Files are removed only after you confirm.
- **Recovery after a crash (`docs/RECOVERY.md`, #33):** if Lovelock crashed or was
  killed, it offers the autosaves and backups that are newer than your last save, with
  the date on the planet.  Nothing is loaded unless you agree, and no file is changed.
  Turn it off with **Offer recovery** on the Saves tab, `--no-save-recovery`,
  `SIMEARTH_SAVE_RECOVERY=0` or `save_recovery = off`.

### Changed

- **Save folder holds only planets (`docs/CLOUD_SAVES.md`, #74):** the setting can now
  be a synced folder.  Backups, quick saves, screenshots and logs stay on this computer,
  in `data` beside the settings file.  Your quick saves are copied there at the next
  start; older backups and screenshots stay where they are.  If the folder disappears
  while you play, the save fails with a message and your planet goes on.  `--data-dir`
  and launchers still move everything.
- **SDL2 on Windows (`docs/QOL.md`, #48):** the Windows release now builds the game with
  SDL2 instead of Win32 GDI, so gamepads work.  Lovelock asks you to build
  again after the update; settings, saves and window place stay.  The download is 1.1 MB
  larger.  For developers: `scripts\build.ps1` and CMake now need SDL2
  (`scripts\get_sdl_windows.py`) and stop without it; `-Gdi` or
  `-DSIMEARTH_USE_SDL2=OFF` builds the old window, without gamepad support.

### Fixed

- **Pointer moved with the arrow keys (#63):** a gamepad and *Hold or let go of left button*
  now start where the arrow keys have put the game's pointer, not where the mouse was last,
  and opening the Lovelock menu no longer moves it.
- **Arrow keys in the game's text fields:** an arrow key that a text field cannot use
  called a part of the game that Lovelock did not have.
- **Loading saves on Linux:** the game's own Load Planet list could not open a save
  with small letters in its name, such as `test.pla`.  If the game folder had a planet
  of the same name, that one was loaded instead.  Saving under a name that exists in
  other letters now replaces that file, as in DOS.
- **SimEarth folders with small letters on Linux:** a folder with `simearth.exe`,
  `shared.ndx` and so on is accepted.  Setup called it damaged.
- **First start on Linux and macOS:** setup no longer takes the current folder for
  your SimEarth folder when the settings file names an `exe` that is gone.
- **Window larger than the screen:** on a scaled monitor on macOS or Wayland, the
  first window now takes a smaller size if the usual one does not fit.

## 0.7.0 — 2026-12-22

F9 now opens a Lovelock menu, and Lovelock asks before you lose unsaved progress.
New are first-run setup, quick-saves, saves in synced folders, an event log, map and
history pages, a sound mixer and a choice of sound device.

### Before you update

- **Settings file:** 0.6.1 and earlier may refuse to start with a settings file that
  0.7.0 has saved, because they do not know the new settings.  To run one of them
  as well, give it a file of its own with `--prefs other.ini`.
- **Windows shutdown:** shutting down or signing out of Windows with unsaved progress
  still loses it without a question.  Save first.
- **Synced folders:** if you choose a synced folder as **Save folder**, your backups,
  quick saves, screenshots and logs are synced too for now.
- **Speed keys:** the game's keys 0 to 3 chose the wrong speed in earlier releases.
  They are correct again, so they may do something else than you are used to.

### Added

- **Event log (`docs/EVENT_LOG.md`, #55):** the F9 menu has an Event log that lists
  what has happened on your planet, with dates: new life, new time scales, alerts,
  wars and events on the map.  Filter it by kind, change the order and dismiss
  entries.  It works when the game's Messages option is off, and something that keeps
  happening is listed once with a count.  **Show new events** on the Enhancements tab,
  off by default, also shows each new one for a moment.  It only reads the game, and
  the list is cleared when you close Lovelock.
- **Sharp picture on scaled monitors (`docs/QOL.md`, #73):** each monitor's own
  scaling is now used on Windows and macOS.  The window opens larger on a monitor
  at 150% or more, and keeps its apparent size when you move it to a monitor with
  another scaling, instead of becoming blurry or tiny.  The game shows the same
  picture and every game pixel stays a whole number of screen pixels.  Nothing
  changes at 100%, and a window size saved by an earlier version is kept.
- **First-run setup (`docs/QOL.md`, #21):** started without a game folder,
  Lovelock now opens a setup window.  Choose your SimEarth folder or drop it on the
  window, see which files are missing or damaged, pick a folder for saves, and copy
  old saves if you like.  It remembers the choice in its settings file and never
  writes to the SimEarth folder.  The save folder is also a new setting: **Save
  folder** on the Saves tab of the settings, or prefs `save_dir`.  If you start Lovelock in the
  SimEarth folder without a save folder, it asks for one, so nothing is written
  there; saves already in it stay and can be copied.  Launchers, `--data-dir` and runs
  without a window work as before.
- **Volume per output device (`docs/AUDIO.md` section 10, #69):** each device you
  choose under **Output device** remembers its own volume.  Change **Volume** while it
  plays; the system default and new devices use the main volume.  `--volume` and
  `SIMEARTH_VOLUME` still win for every device.  Mute stays one setting for all.
- **Output device and latency (`docs/AUDIO.md` section 9, #66):** choose the sound
  device under **Output device** on the Audio tab of the settings, or with
  `--audio-device`, `SIMEARTH_AUDIO_DEVICE` or prefs `audio_device`.  Changes apply
  at once and notes keep playing.  If the device is unplugged, the system default
  takes over until it is back.  **Latency** (`--audio-latency low|normal|high|very-high`)
  sets how much sound is prepared ahead.  The defaults are as before.
- **Lovelock menu (`docs/OVERLAY.md`, #25):** F9 now opens a menu with pause, save,
  load, settings, the reference, the map viewer, the planet dashboard, the event
  log, restart and quit.  Save runs the game's own command, and
  Quit and Restart ask first if you would lose unsaved progress.  Esc goes back one step and F9
  closes everything.  **Ctrl+F9** opens the settings directly.
- **Pause while open (`docs/OVERLAY.md`, #25):** turn it on with the **Pause while
  open** setting, `--pause-while-open`, `SIMEARTH_PAUSE_WHILE_OPEN` or prefs
  `pause_while_open` to stop time while a Lovelock page is open.  Closing it brings
  back the speed you had.  Off by default.
- **Quick-save and quick-load (`docs/QOL.md`, #31):** Ctrl+1, 2 and 3 save the
  planet to one of three slots, and Ctrl+Shift+1, 2 and 3 load it again.  If the
  planet has changed since your last save or load, Lovelock asks before it loads
  another.  Slots are ordinary `.pla` files in `work/quick/`.  A damaged slot or
  a full disk gives a message and leaves the planet running.  All six shortcuts
  can be changed on the Keyboard shortcuts page.
- **Asks before closing (`docs/QOL.md`, #31):** closing the window or restarting
  with unsaved progress now asks: Save, Don't save or Cancel.  Save uses the
  planet's own file.  It opens the Save dialog if there is none, or if another
  program or computer has changed it.  If saving fails or
  you cancel it, the game stays open.
- **In-game reference (`docs/OVERLAY.md`, #23):** Ctrl+F2 opens a searchable page
  about Lovelock's shortcuts and settings, saving, display, sound and the main
  ideas of SimEarth.  It shows the shortcuts you have set, and Ctrl+F2 or Esc
  returns to the game.
- **Mute when minimized (`docs/AUDIO.md`, #69):** turn on **Mute minimized** on the
  Audio tab of the settings, or use `--mute-minimized`,
  `SIMEARTH_MUTE_MINIMIZED` or prefs `mute_minimized`, to silence the game while its
  window is minimized.  It is off by default and works alongside `mute-focus`.  The
  settings now say when the game is silent for a reason other than the Mute setting.
- **Saves in synced folders (`docs/CLOUD_SAVES.md`, #74):** planets can live in a
  folder that OneDrive, Dropbox, Nextcloud, Syncthing or a similar program keeps in
  sync.  Unfinished saves have names that most of them skip.  Lovelock points out
  when there are two versions of a planet and never replaces or deletes the other
  one by itself.  Backups stay on this computer unless your **Save folder** is synced.
- **A failed load keeps your planet (#74):** a save that is cut short, damaged, in
  use, online only or on a missing drive is refused with a reason.  Before, the
  game cleared the running planet first.
- **Fixes in the game's own file list (#74):** a save that exists but cannot be read
  is no longer replaced without a question, and your planet is loaded even if the game
  folder has one of the same name.
- **Speed shortcuts (`docs/QOL.md`, #28):** Pause pauses and resumes, Ctrl+F6 and
  Ctrl+F7 go slower and faster, and holding F10 runs at Uncapped until you let go.
  A short message shows the result.  All four can be changed on the Keyboard
  shortcuts page, which now also warns about the game's menu keys, such as F2 to
  F8.  Nothing changes unless you use them.
- **Error page (`docs/CRASH.md`, #27):** when the game cannot start, or a save,
  backup, snapshot or file window fails, Lovelock now says what failed, names the
  file or folder and tells you what to do.  Buttons copy the details, open the
  folder, choose the game folder, start in safe mode or reset the display
  settings, depending on the problem.  Console messages and exit codes are
  unchanged, and runs without a window show nothing.
- **Remembered window (`docs/QOL.md`, #43):** Lovelock reopens its window on the
  same monitor, at the same place and size, and maximized or fullscreen if it was.
  If that monitor is gone, the window opens where you can see all of it.
  `--scale`, `--display-aspect`, `--fullscreen` and `--windowed` still win and are
  not remembered.  Turn it off with **Display > Remember window** in the settings or `--no-remember-window`; both
  resets there also forget the saved place.
- **Display filters and aspect ratio (`docs/QOL.md`, #42):** the Display tab has
  three new settings.  Filter offers exact pixels, a sharp filter for uneven
  window sizes, and a CRT look with scanlines.  Aspect offers square pixels, 4:3
  as on a monitor of the time, or stretch.  Scaling offers whole-number sizes or
  the largest fit.  They apply at once, and clicks still land where you point.
  The defaults look exactly as before, and saves and screenshots do not change.
- **PC speaker tone (`docs/AUDIO.md`, #67):** the Audio tab can soften the PC
  speaker's harsh buzz with a gentle filter or a low-pass filter with its own
  cutoff, and play a tone to preview it.  This only affects PC speaker mode
  (`--sound pc`); the default sound setting plays AdLib.  The original sound stays
  the default and is unchanged.
- **Change host shortcuts (`docs/QOL.md`, #47):** the Input tab of the settings
  has a Keyboard shortcuts page for fullscreen, screenshots and opening the
  settings.  It warns before taking a key from another function or from the game,
  and sets of shortcuts can be saved as profiles.  Ctrl+Shift+F9 always opens the
  menu.  The default shortcuts are unchanged.
- **Planet dashboard (`docs/OVERLAY.md`, #52):** the F9 menu has a Planet
  dashboard that charts the history the game records, such as temperature, rainfall,
  population and biomass.  Read any sample with the pointer or arrow keys, and
  export the chart as CSV or PNG to `work/`.  It only reads the game.  Exports
  and F12 screenshots are now refused inside the original game folder.
- **Map viewer (`docs/MAP_VIEWER.md`, #54):** the F9 menu has a Map viewer that
  shows the planet's map layers in full window detail.  Zoom with the wheel, drag
  to move, point at a cell to read it, and export a layer with its legend as PNG
  to `work/`.  Zoomed in or exported, classes also have patterns and letters or arrows.
  It only reads the game; edit in the game's own map.
- **Map inspector (`docs/MAP_INSPECTOR.md`, #53):** see what is in the map cell
  under the pointer in the Map and Edit windows.  `pointer` shows the
  coordinates and main values beside the pointer; `pinned` shows every known
  value and a legend for the current layer in a corner.  Turn it on in the settings >
  Enhancements, or with `--map-inspector`, `SIMEARTH_MAP_INSPECTOR` or prefs
  `map_inspector`.  It is off by default, never changes the game, and stays out
  of screenshots and saves.
- **Mouse wheel in game windows (`docs/QOL.md`, #49):** the wheel zooms the Edit
  map between the game's two scales and scrolls the Tutorial, Load and Save
  lists as well as Help.  It also works on enlarged game areas.  Turn it off with
  **Mouse wheel** on the Input tab of the settings, `--no-mouse-wheel`,
  `SIMEARTH_MOUSE_WHEEL=0` or prefs `mouse_wheel = off`.  Help no longer
  scrolls by wheel while another window covers part of its text or scrollbar,
  because the text was drawn over the window in front; click Help first.
- **Safe mode (`docs/QOL.md`, #26):** if a setting keeps the game from starting
  or makes it unusable, start it with `--safe-mode`.  It opens in a small window
  with default settings and ignores the saved ones, even if the settings file is
  damaged.  Press Ctrl+F9 there to reset them.  Resetting now asks whether to save the
  reset or use it for this session only.
- **Safer settings file and restart (#26):** a full disk or a crash while
  settings are saved no longer loses the old file.  On Windows, **Restart game**
  works when a folder or file name contains spaces.
- **Sound mixer (`docs/AUDIO.md`, #65):** the Audio tab of the settings now has
  a level for each kind of sound hardware, balance, mono, a limiter against
  distortion, live level bars and a test tone.  Changes fade in without clicks,
  and each setting also has a command line option, an environment variable and a
  prefs key.  Sound is now sent in stereo; with the default settings both sides
  play exactly what they did before.
- **Settings tabs (`docs/OVERLAY.md`, #41):** the settings (Ctrl+F9) are sorted into
  Display, Audio, Input, Saves, Enhancements and Advanced tabs.  Each setting has
  a description that also says where its value comes from and whether a change
  needs a restart.  You can reset one tab or everything to the defaults, and the
  screenshot format is now on the page.  A sound mode given with `--sound` or
  `SIMEARTH_SOUND` is now shown and locked correctly.  Command line options,
  settings files and their precedence work as before.
- **macOS app build (`docs/MACOS.md`, #71):** Lovelock now builds on a Mac as
  `Lovelock.app`, with the macOS save and open panels for planets and its own
  icon.  The build and game-free tests run on Apple Silicon, but the game itself
  has not been run on a Mac yet.  You build it yourself; there is no download.
- **ARM64 Linux builds (`docs/ARM64.md`, #72):** Lovelock builds and runs on
  ARM64 Linux, and saves and pictures match x64 exactly in the tested games.
  Fixes a sound queue ordering bug and slightly different sound samples on
  ARM64.  There is no ARM64 download yet.
- **PNG screenshots (`docs/QOL.md`, #44):** F12 now saves the guest frame to a
  new `work/screenshot_<date>_<time>.png` and never overwrites a file.
  Ctrl+F12 copies the last screenshot to the clipboard on Windows, and
  Shift+F12 shows it in its folder.  `--screenshot-format bmp`,
  `SIMEARTH_SCREENSHOT_FORMAT` or prefs `screenshot_format` keeps BMP files,
  which now use the timestamped names too.  Scripted BMP snapshots and the
  game's PCX snapshots are unchanged.
- **Live window title and application icon (issue #45, `docs/QOL.md`):** the
  title bar, taskbar and Alt-Tab show the planet, scenario, date and speed, for
  example `Lovelock - Mars, 12.4 Years - Fast`, and `Paused` while paused.  It
  is plain `Lovelock` until a planet is running.  The game window, `Lovelock.exe`
  and the AppImage have an original planet icon.
- **Guest text research (`docs/GUEST_TEXT.md`, issue #76):** a map of how the
  game draws, measures and lays out its own text, with a comparison of ways to
  translate it.  The semantic catalog gains 18 functions and 5 data entries.
- **`menu-es` enhancement (research prototype, off by default):**
  `--enhance menu-es` shows the menu bar and the File and Options menus in
  Spanish, using the game's own menu layout, clicks and check marks.
- **Closer sound card synthesis (#68, `docs/AUDIO.md`):** the opt-in
  `--enhance reference-audio` makes AdLib, Covox and Tandy sound follow DOSBox
  measurements and chip documentation more closely.  AdLib changes the most:
  notes that used to hang at full level now decay, and FM voices have their
  full brightness.  It has been measured but not yet judged by ear, so the
  default sound is unchanged.

- **Clipboard and selection in host text fields (`docs/OVERLAY.md`, #51):** text
  boxes in the F9 overlay support Ctrl+A/C/X/V, Shift+arrows and mouse
  selection.  Pasted text follows the same rules as typing, with a message when
  something had to be left out.  These keys never reach the game while the
  overlay is open.  Releasing Alt inside the overlay can no longer leave it stuck
  in the game.

### Changed

- **Faster tests (`docs/TESTING.md`):** the suites that boot the game run on a
  virtual clock and no longer wait for real time to pass; `--real-time` turns that
  off.  `playtest.py` runs the 90-second Uncapped scenario only with `--all`, which
  release verification uses.
- **Much lower CPU use (`docs/PERFORMANCE.md`):** the same simulation work now takes
  less than half the CPU time, with identical results.  Uncapped still uses a full core but simulates faster.
- **Safer saves (`docs/SAVE_FORMAT.md`, issue #35):** a planet save now replaces
  the old file only once it is completely written and checked.  If the disk
  fills up, the write fails or the game is closed or killed part-way, the
  previous save stays exactly as it was.  Failed saves show the game's own
  error message, and leftover temporary files are removed later.  Backups are
  now made when a save is replaced, so answering No to `OVERWRITE` no longer
  creates one.
- **Saves with any file name (`docs/SAVE_FORMAT.md`):** saves, loads and backups
  now work in folders and under names with letters from any language, and with
  very long paths.  A backup cut off by a crash or a full disk no longer leaves
  a damaged `.pla` file.  Links that lead into the original game folder are now
  refused as well, and so is a `SIMEARTH_BACKUP_DIR` inside it.
  When a save is refused or a backup cannot be made, the error page says why.
- **Sharper, scalable settings overlay (#40, `docs/OVERLAY.md`):** the F9
  overlay is now drawn at window resolution over the scaled game, with larger
  text, so it stays readable at every window size, in fullscreen and in
  320x200 modes.  It also takes PageUp/PageDown, the mouse wheel and a
  scrollbar when the window is too small for the whole list.  Underneath is a
  new widget and page layer (`src/recomp/host/`) for future overlays.

### Fixed

- **Alt+F4:** it now closes the window in Windows builds without SDL2.  In all builds
  it no longer opens the game's Models menu.
- **Saving under a name without `.pla`:** if you type `mars` and `mars.pla` exists,
  the Save dialog now opens again so that you can confirm or choose another name.
  Before, the Linux dialog could replace that file without asking.
- **Mute changed while another window is active (#69):** with `mute-focus` on, a
  mute change made while the window was not active was lost when you came back, and
  unmuting then made sound at once.  Your choice is now kept, and the game stays
  silent until its window is active again.
- **Sound from a game that starts behind another window (#69):** with `mute-focus`
  on, it is now silent until you switch to it.
- **Speed keys 0 to 3:** the game's own keys select Pause, Slow, Moderate and Fast
  again.  Since the Ultra Fast row was added they picked the wrong speed; in 0.6,
  0 gave Moderate and 3 gave Uncapped.
- **Crash report names the error (`docs/CRASH.md`):** a stack overflow in the game was
  sometimes reported only as "exit code 255".
- **Shorter output on quit:** quitting the game normally no longer prints a list of
  the last 4096 internal calls to the console.
- **Slow trace logs:** with `SIMEARTH_TRACE=1`, SDL2 builds on Windows start much
  faster, because each log line is written in one go.
- **AppImage on systems without glibc:** on Alpine or NixOS the AppImage now says
  what is missing instead of only "not found".

## 0.6.1 — 2026-12-22

Patch release for the Linux download.  There are no new features, and the game
itself is unchanged on Windows.

### Fixed

- **Window and sound in the Linux download (`docs/RELEASE.md`):** the Linux
  tarball and AppImage of 0.6.0 could not open a window or play sound: the setup
  window never appeared, and a game built with them ran unseen and silent.
  0.5.0 was built the same way, so its game should have the same fault, but that
  was not tested.  Both programs now work on X11, or on Wayland through XWayland,
  with PulseAudio, PipeWire's PulseAudio service or ALSA, on x64 systems with
  glibc 2.17 or newer.  Without a display Lovelock stops and says why, and it
  warns when it has no sound.
- **Updates (`docs/BUILDER.md`):** after an update, the setup window said that
  Lovelock was already built and started the program of the old version.  It now
  asks you to press Build again, and `--play` stops with a message.  If your
  SimEarth folder is gone, the copy from the last build is used.  This also
  affected Windows.
- **SDL driver settings on Linux:** if `SDL_VIDEODRIVER` or `SDL_AUDIODRIVER`
  asks for a driver that Lovelock does not have, such as `wayland` or `pipewire`,
  Lovelock now chooses another one and says so.

### Changed

- **AppImage runtime (`docs/RELEASE.md`):** the small program that opens the
  AppImage is now a fixed, checked version, and its licenses are included.

## 0.6.0 — 2026-12-22

Minor release after 0.5.0: a graphical builder menu, a resizable game
workspace, live window dragging, mouse-wheel Help scrolling, smoother cursor
movement, a Wii U build target, and new guides for working on the game.

### Added

- **Resizable virtual EGA workspace (`docs/QOL.md`, `docs/VIDEO.md`):**
  resizing the host window now keeps the DOS-scale UI/header-button size and
  expands the guest's virtual EGA canvas instead of zooming the whole game:
  the cyan header stretches across the full top width, game windows stay at
  their DOS pixel size/positions, and the extra right/bottom area becomes gray
  desktop workspace.  The initial 1280x700 window still boots 640x350 (native
  headless snapshots unchanged); larger clients/`--scale 3`/`fit`/fullscreen
  grow the virtual canvas at the base 2x scale (1x when explicitly selected),
  raising the integer physical scale only when EGA plane/line-table limits
  would be exceeded.  Live resizes update DGROUP `7FAA`/`7FAC`/`7FAE` and the
  line table, migrate the existing planar framebuffer to the new stride/height
  (preserving pixels and extending header/workspace colors), relocate the
  GR.OVL font/UI cache across the 64 KiB plane boundary, lift the MAP/GLOBE
  blitters with the live row stride instead of a fixed 80 bytes, and normalize
  INT33 mouse coordinates against the active virtual size.  The cursor and
  windows can be moved into the expanded area, the tile-info popup draws and
  clears correctly there, canvases taller than 480 rows no longer overwrite the
  guest's fill patterns, and the guest repaints its desktop after each resize
  so cropped windows and an open globe come back intact.  Title bars respond
  along their whole length anywhere on the canvas, and dialogs open in its
  middle.  Added game-free
  `ui_virtual_res_for_client()`/mouse/INT10 virtual checks in
  `tools/runtime_selftest.c`, virtual-canvas migration tests in
  `tools/video_selftest.c`, the headless `virtual_resize`,
  `virtual_workspace` and `virtual_dialogs` playtest scenarios, and test hooks
  `SIMEARTH_VIRTUAL_RES`/`SIMEARTH_VIRTUAL_SCRIPT`.
- **Live window dragging (`docs/QOL.md`):** dragging an in-game window by its
  title bar now moves the whole rendered window with the pointer, and
  repaints what it uncovers, instead of XORing an outline.  The guest's own
  drag loop still decides snapping, limits and the final position, so the
  dropped layout is the same as before.  Resizing keeps the outline.
  `SIMEARTH_WINDOW_DRAG=outline` restores the original behavior.  Added the
  `window_drag` playtest scenario, runtime selftest coverage (suite now 947
  checks) and per-mode framebuffer index read/write checks in the video
  selftest (now 233 checks).
- **Graphical builder menu (`docs/BUILDER.md`):** opening the shipped
  `Lovelock` bootstrap outside a terminal with no arguments now opens a
  640x400 pixel-style builder window instead of only printing CLI help.
  Windows links the bootstrap as a GUI-subsystem executable
  (`-Wl,--subsystem,windows`; no console flash, parent console attached for
  CLI runs) and uses Win32 GDI plus `SHBrowseForFolderW`; Linux uses the
  bundled static SDL2 and zenity/kdialog pickers (path fields remain editable
  if no picker is installed).  The menu has an editable SimEarth folder field
  with a live 10-file required-file checklist, an editable data folder
  (per-user default, remembered alongside the game folder in `builder.ini`),
  a progress bar, scrolling build log pane, **Build Lovelock**, **Play
  Lovelock** (hides the menu while the game runs and restores it on exit) and
  **Quit**.  `--gui` forces the menu from a terminal; `--prepare`/`--play`
  and RecompLauncher behavior are unchanged.  Builds/play run on worker
  threads through the existing `prepare()`/`play` code with output hooked
  into the log pane while `logs/setup.log` still records everything; prepare
  environment overrides are restored afterwards.  Test-only
  `LOVELOCK_BUILDER_UI_SCRIPT` drives the real UI headlessly (click/text/key/
  pick/wait/dump-state/snap/quit) and `tools/builder_gui_test.py` covers 35
  game-free checks on Windows / 37 on Linux plus full staged build/Play flows
  (57 Windows / 59 Linux checks).  Hosted CI installs `libsdl2-dev`, compiles
  the Linux bootstrap and runs the game-free GUI selftest.
- **Mouse-wheel scrolling over in-game Help (`docs/QOL.md`):** host mouse
  wheel input (Win32 `WM_MOUSEWHEEL`, SDL2 `SDL_MOUSEWHEEL`) now scrolls the
  topmost in-game Help window when the pointer hovers over it, 3 lines per
  notch through the guest's own `fn_1ED68` scrollbar entry with first/last
  page clamping, thumb/text synchronization and no scrolling over other
  windows, covered/hidden Help, or while the F9 settings overlay is open.
  Added the headless `SIMEARTH_WHEEL_SCRIPT` timeline, `help_wheel` playtest
  scenario and `runtime_selftest` Help wheel/clamping/z-order checks (suite
  now 947 checks).
- **Wii U / Aroma homebrew port (`docs/WIIU.md`):** added a native Wii U
  target built with devkitPro (devkitPPC + wut + `wiiu-sdl2`) and a
  one-command Aroma pipeline (`scripts/build_wiiu.ps1` /
  `scripts/build_wiiu.sh`) that lifts as needed, stages user-supplied
  SimEarth files under gitignored `work/wiiu/content`, builds
  `Lovelock.rpx` + `Lovelock.wuhb` (embedded game content, generated
  icon/TV/GamePad splash art), validates artifacts with
  `tools/check_wiiu_build.py` and packages the Aroma SD layout
  (`wiiu/apps/Lovelock/Lovelock.wuhb`) plus `Lovelock-WiiU-Aroma.zip`.
  Runtime adaptations: big-endian-safe x86 register unions
  (`scalar_storage_order`) and little-endian BMP headers, cooperative
  tick/watchdog pumping instead of pthreads, WUT time base, no signal/tee
  crash guard or native host file dialog on Wii U, `/vol/content` game
  mount with writable `sd:/wiiu/apps/lovelock` data directory, aspect-fit
  1280x720 TV/GamePad presentation, and GamePad input mapping where the
  touchscreen is an absolute left-button mouse (tap and drag), right stick
  moves a host-drawn pointer, ZR/ZL are left/right mouse buttons, face
  buttons/D-pad emit guest keys, Plus toggles the settings overlay and Minus
  opens the Wii U software keyboard.  Cemu 2.6 bring-up (temporary virtual
  desktop, harness untracked) verified boot/rendering, touch menus and
  press-drag-release, New Planet copy-protection Continue, and Plus overlay
  open/close; physical hardware, right-stick/ZR/ZL/SWKBD/audio remain
  unverified.
- **Simulation reference (`docs/SIMULATION.md`):** the order of one simulation
  step for every timescale, phase schedules, the state each stage reads and
  writes, safe hook points and a tested example that scales rainfall.  The
  symbol catalog gains 33 functions and 7 data entries, and the coarse map
  layers are now identified (air and sea temperature, rainfall, air and ocean
  currents, continental drift, map events).
- **Guest UI reference (`docs/GUEST_UI.md`):** window table and IDs, object
  records, scrolling text, events and menu commands.  The symbol catalog gains
  29 functions and 12 data entries, including every guest function that host
  code names.
- **Feature guide (`docs/ADDING_FEATURES.md`):** explains which layer to use
  and gives a recipe, shipped example and test list for host options, menu
  items, input, dialogs, guest-function overrides and calls, opt-in
  enhancements and playtests.  Also corrects stale polling, stub-count,
  override and Speed menu descriptions in the existing docs.
- **Docs checks:** `tools/check_docs.py` now also fails on broken Markdown
  links and on guest functions named in host code but missing from the catalog.
  Lift, catalog and playtest counts are kept in one table in `docs/STATUS.md`,
  and `AGENTS.md` links to topic docs instead of repeating status history.

### Fixed

- **Mouse cursor lag:** host frame/cursor presentation now polls at the active
  host display's refresh rate (SDL2 display mode query; Win32
  `EnumDisplaySettings` for the window's monitor with `VREFRESH`/60 Hz fallback)
  instead of a fixed 33 ms/30 Hz interval.  Deadlines advance by whole refresh
  periods so the guest's software cursor stays in step with the host pointer.
- **Linux builder payload nested headers:** `scripts/package_builder.py` now
  copies nested `src/recomp/` files (including
  `src/recomp/platform/font8x8.h`, required by the SDL2 `crash_report.c` error
  window) into `payload/app/src/recomp` and includes them in
  `payload_build_id`.  Previously only top-level files were copied, so Linux
  `--prepare` player compilation failed at `crash_report.c`.

## 0.5.0 — 2026-12-21

First minor release after 0.4.1: crash-hardening fixes, native crash window,
in-game settings overlay, native file dialogs, smaller portable packages, and
new crash-debugging helpers.

### Added

- **Crash debugging helpers (`docs/DEBUGGING.md`):** added three headless
  tools with game-free `--selftest` modes and hosted-CI coverage:
  `tools/debug_run.py` (isolated `work/debug/<name>/run` repro runner with
  scrubbed env, forced headless/trace/watchdog and `artifacts.json`),
  `tools/crash_triage.py` (read-only log/report/miss summary classifying guest
  stack overflow vs host fault, candidate vs cascade misses, stack/IRQ/trace
  signals and bounded output) and `tools/inspect_miss.py` (read-only overlay/
  resident target lookup, bytes, Capstone/raw decode, seed/generated status and
  bogus/zero/data/candidate verdict).  CI runs all three `--selftest` modes;
  `scripts/verify_release.ps1 --full-tests` also includes them.

- **Crash reporting / error window (`docs/CRASH.md`):** guest execution is
  hosted inside a dedicated crash boundary (`src/recomp/crash_report.c/.h`)
  using Win32 SEH `__try`/`__except` on MSVC and POSIX/CRT signal handlers with
  an alternate signal stack elsewhere. A bounded 64 KiB stdout/stderr tee
  captures console output; host faults, nonzero DOS termination, guest
  R6000/R6001 runtime errors and fatal runtime validation failures write
  `work/crash_report.txt` (version/platform/settings/report metadata and
  recent console output only; never game file bytes or save contents) and open
  a self-contained error window with **Copy report**, **Open GitHub Issue**
  (pre-filled issue title/compact console tail; full report copied to the
  clipboard; nothing auto-submitted) and **Close** actions. Headless
  `SIMEARTH_HEADLESS=1` keeps console output/exit codes without blocking on a
  GUI, and clean `File -> Quit` exit 0 does not trigger it. Added the test-only
  `SIMEARTH_CRASH_TEST` fault-injection hook, `tools/crash_report_test.py`
  (12 headless cases), crash-report format/action/recursion checks in
  `tools/runtime_selftest.c` (813 checks), and a manual real-window checklist
  in `docs/CRASH.md`.

### Fixed

- **Globe scroll crash (issue #2):** rapidly dragging inside the Globe window
  could hit the unlifted `ovl05_2C8A0` fallthrough at the end of `ovl05_2C6A9`,
  skipping its `pop bp; retf` epilogue and corrupting BP/SP until the guest
  reported `R6000` stack overflow / `R6001` null pointer assignment with
  cascading garbage dispatch misses.  Promoted `5 2C8A0` in
  `analysis/lift_misses.txt`; `tools/playtest.py` now has 34 parallel scenarios
  with a `globe_scroll` regression covering the rapid-drag path.

### Changed

- **Smaller portable download and data folder (issue #6):** the bundled
  Python is pruned to the lifter's stdlib closure, Zig keeps only the
  Windows/Linux target headers and libc/libraries, and bootstrap/player builds
  are stripped (`-s`).  `--prepare` now removes build-only `src/.cache/tmp`,
  `lift_report.txt` and PDB scratch after writing `ready.json`, keeping the
  built program, game copy and kept-copy rebuild behavior.  Measured:
  Windows zip 117.1 -> 75.7 MB, Linux tar.gz 139.3 -> 75.2 MB, AppImage
  107.3 -> 68.7 MB, post-build Windows data directory 246 -> 11.2 MB.
  Details and the Rust/Zig/compiler-requirement audit are in `docs/SIZE.md`.

## 0.4.1 — 2026-12-20

### Fixed

- **OS mouse pointer over the game window:** the system arrow is now hidden
  over the game client area (Win32 `WM_SETCURSOR` and SDL2 transparent cursor)
  so only the guest's own software cursor is shown.
- **Header-menu clicks stay open:** clicking a top menu-bar title (any press
  duration) now leaves its dropdown open like keyboard Space instead of closing
  on mouse release; press-drag-release item selection, outside-click close and
  Escape close still work.
- **PC-speaker high-pitched noise:** ultrasonic PIT channel 2 frequencies
  (including the driver's divisor-4 rest/percussion event at ~298 kHz) are now
  rendered as silence instead of being clamped to 16 kHz.
- **Default sound system:** `--sound auto` (default) upgrades the original
  installer's `Sound Mode: I` to AdLib/OPL2 `A` in an in-memory config copy,
  without modifying `SIMEARTH.CFG`; `--sound`/`SIMEARTH_SOUND`/prefs `sound`
  select `config`, `adlib`, `sb`, `pc`, `covox`, `tandy`, or `none`.
- **Uncapped long-run stack overflow (issue #1):** long simulations reaching
  ~5 billion years previously let the periodic SIM.OVL cell chain scan
  (`ovl27_2F5D0 -> ovl27_2FA98 -> recursive ovl27_2FE6E`) exhaust the guest
  stack and abort with CRT R6000 / DOS exit 255.  The runtime now intercepts
  `ovl27_2FE6E` and executes the same traversal and post-order chunk-1
  elevation merge iteratively on a bounded host frame stack, preserving
  Uncapped behavior and generated C; `runtime_report` also reports
  `[STACK] main_ss_min_sp=... limit=... headroom=...`.  New headless playtest
  `uncapped_long_run` runs past 5 billion simulated years and asserts no
  R6000/R6001, bounded guest stack headroom, zero dispatch misses and clean
  watchdog shutdown.
- **Scenario UI reset dispatch miss:** promoted the previously unresolved
  `far_048D_097C` target (`0524C`) into the lift, removing the intermittent
  missed UI reset call during scenario/new-world transitions.

## 0.4.0 — 2026-12-20

### Added

- **Renamed to Lovelock:** the project and executable are now `Lovelock`
  (`Lovelock.exe` on Windows), with prefs under the per-user `Lovelock` folder
  (or `DATA_DIR/host.ini` when a data directory is used).  Game identifiers
  such as `SIMEARTH.EXE`, `SIMEARTH_DIR` and the `SIMEARTH_*` test/runtime
  environment variables keep their existing names.
- **On-device builder / RecompLauncher support:** releases ship a small
  project-owned `Lovelock` setup/play bootstrap plus pinned Python, Zig and
  (on Linux) SDL2 build tools, with no lifted code or game files.  The
  bootstrap validates the user's SimEarth DOS folder, copies its files under
  `{data}/build/game`, lifts with the bundled pcrecomp tools, compiles the
  native program into `{data}/build`, and writes an atomic `ready.json`; a
  repeat run prints `progress 1 Already built`.  `--play` starts the locally
  built program and forwards game options.  `recomplauncher.json` provides
  Easy Setup, settings, saves (`{data}/*.pla`), logs, and keeps the copied
  game files for rebuilds after updates; `scripts/package_builder.py` builds
  the Windows zip and Linux tarball/AppImage with pinned checksum-verified
  toolchains.
- **Writable data root and run logs:** `--data-dir DIR` or
  `RECOMPLAUNCHER_DATA` switches the working directory to that folder before
  boot, uses `DIR/host.ini` for prefs, writes `work/` under it, and logs
  startup/exit to `DIR/logs/lovelock.log`; no `%APPDATA%` or install-folder
  writes occur when a data directory is supplied.  Host prefs now accept
  `scale = auto`, and a case-insensitive game-directory fallback lets the DOS
  guest open lowercase names such as `simearth.cfg` on case-sensitive Linux
  filesystems.
- **Ultra Fast speed option:** the in-game Speed menu now includes `Ultra Fast`
  at the top so speed options are always displayed fastest-first (Ultra Fast,
  Fast, Moderate, Slow, Pause), advancing the simulation at twice Fast's rate
  (1.5 vs 3 game timer ticks per step) while leaving the guest timer, audio
  and input timing normal.  Implemented in the host runtime by extending the
  loaded guest Speed submenu table and pacing the main-loop `fn_1AF13` delay;
  `menu_titles` asserts the rendered row order and `speed_dates` covers the
  clock rate (~2x Fast).  Reverse-engineering notes are in
  `docs/MENU_SPEED.md`.
- **Headless dosbox-automation conformance:** installed dosbox-automation
  0.85.1 (`C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe`) and
  rewrote `tools/conformance.py` to drive it headlessly with SDL dummy
  video/audio drivers and its loopback REST API (input sequences, relative
  mouse injection with top-left homing, native-framebuffer PNG capture), so
  all DOSBox reference tests run without opening a window or touching the
  desktop.  Session copies live under `work/conformance_tmp` (system temp
  paths are unmountable by dosbox-automation).  The 98% `--check`
  static-chrome gate is scanline-aligned to tolerate the one-row DOSBox
  Staging text baseline; all 5 scenarios pass (raw exact 97.59-98.33%,
  aligned 99.85-99.95%) with save differential/determinism.
- **Default host prefs on first run:** when the resolved host prefs file
  (`--prefs`, `SIMEARTH_PREFS`, or the per-user `host.ini`) does not exist, the
  host creates missing parent folders and writes a default commented template
  with the supported settings; existing files are never overwritten and
  generation is best-effort.  `host_options_test.py` adds first-run template
  and no-overwrite checks (50 headless cases).

### Fixed

- **Win32 fullscreen flicker:** the GDI presenter now composes the black
  letterbox bars and scaled guest frame into an offscreen backbuffer and
  blits the result in one operation, instead of clearing the visible window
  black before each fullscreen frame.

- **Semantic save-chunk classification (Phase 6.1):** expanded
  `analysis/semantic_symbols.toml` to 114 functions (70 resident + 44 overlay)
  and 79 data/global entries (193 emitted symbols, 22 host hook points, 11
  modules) with verified `.pla` chunks 63..81 parameter-mirror transforms
  (including `signed/4` and `8 - trunc(v/2)` corrections), chunks 82/83 derived
  mirrors, sea-level derivation (`clamp(chunk38 + chunk31 + chunk27, 0, 31)`
  and displayed chunk40 copy/`0xFFFF` sentinel), land-cell count (chunk55),
  history sample buffer/count and `DGROUP:1D34` category->row mapping
  (chunks 98/99), scenario ID/clock/random flag (chunks 90..94), OMEGA
  energy used/budget (chunks 95/96), history-series counters (chunks 51..57),
  event flags/tables/counters/state (chunks 20..22, 36/37, 49/50, 58..62,
  84..89), last-edit coordinates (chunks 41..46) and terrain dirty flag
  (chunk19), with curated functions for scenario init/update/event/date/history
  paths and newly classified data anchors.  Updated `docs/SAVE_FORMAT.md`,
  `docs/GUEST_ABI.md`, `docs/MODULES.md`, `docs/STATUS.md`,
  `docs/ROADMAP.md`, `docs/TESTING.md` and `docs/LIFT.md`; corrected chunk37 to
  the verified 80-word (16x5 word) history ring and corrected multi-segment
  overlay segment validation in `tools/check_symbols.py`.
  `tools/save_format.py` now checks all chunk63..81 mirror transforms, the
  sea-level formula and displayed-threshold copy, and land-count/history-count
  ranges on concrete saves (`--selftest`: 100 table records/40,987 bytes);
  `tools/check_symbols.py` reports 24 selftest drift cases, 225 save-contract
  checks and 204 docs id/evidence checks.  Header opaque bytes, parameter
  units, chunks 25/47, coarse-layer physical identities and many flag/slot
  meanings remain explicitly open.

## 0.3.0 — 2026-12-18

### Added

- **Host-only QOL options (docs/QOL.md):** separate read-only host prefs file
  (`SIMEARTH_PREFS`/`--prefs`, never `SIMEARTH.CFG` or the game dir),
  `--help`/`--version`, `--scale 1|2|3|fit`, `--fullscreen`/`--windowed`,
  Alt+Enter/F11 fullscreen, F12 host BMP screenshots under `work/`,
  focus-loss key/mouse release, and forwarding of
  `--volume`/`--mute`/`--save-backups` to
  `SIMEARTH_VOLUME`/`SIMEARTH_MUTE`/`SIMEARTH_SAVE_BACKUPS` before
  runtime/audio init.  Real Win32/SDL2 window input composes physical PC set-1
  scan + host layout/Shift/Caps/AltGr Unicode->CP437 text (deferred Alt, dead
  keys) and supports optional `--keymap`/`SIMEARTH_KEYMAP`/prefs host key
  remapping; default authentic 2x/1x windowed behavior is unchanged.
  `tools/host_options_test.py` covers 48 headless CLI/prefs/env/keymap cases
  plus 58 `--window` real-window cases on both Win32 GDI and SDL2 builds.
- **Automatic save backups:** before overwriting an existing cwd `.pla`, the
  host copies prior bytes to `work/backups/<stem>_<timestamp>-<seq>.pla`
  (collision-safe, configurable via `SIMEARTH_SAVE_BACKUPS`/
  `SIMEARTH_BACKUP_DIR`), never blocks/fails a guest save, and never touches
  the game dir.  `tools/save_backup_test.py` covers 7 cases.
- **Deep save/state layout catalog (Phase 6.1):** expanded
  `analysis/semantic_symbols.toml` to 105 functions (67 resident + 38 overlay)
  and 60 data/global entries (165 emitted symbols, 22 host hook points, 11
  modules) with verified 128x64 primary/byte grids, seven 64x32 coarse layers
  and `DGROUP:0D16` map-layer mapping, sea-level threshold (`DGROUP:0ACE`),
  5-word PRNG state (chunk 11), Population/BioMass counters (chunks 54/56),
  status-slot tables (chunks 36/37/49), graph view index/title table
  (`DGROUP:0D2C`/`19D6`), plus map-layer handler, graph-view setter, PRNG,
  status-panel and scenario-grid-reset entries.  Updated
  `docs/SAVE_FORMAT.md`, `docs/GUEST_ABI.md` and `docs/MODULES.md`;
  `tools/save_format.py` and `tools/check_symbols.py` cross-check grid/layout
  contracts (`save_format.py --selftest`: 100 table records/40,987 bytes;
  `check_symbols.py`: 120 save-contract checks, 176 docs/MODULES.md id/evidence
  checks, `--selftest` 19 drift cases).  New game-free `tools/check_docs.py`
  (+ `--selftest`) checks current-state docs/test-count markers against tracked
  source-of-truth inputs (lift report, catalog, playtest registry, save-format
  table, version).  Remaining coarse-layer physical identities and scalar/flag
  chunks stay open.
- **Opt-in enhancement/hook layer (Phase 6.1):** new default-off
  `src/recomp/enhancements.c/.h` with named typed hooks at DOS/file,
  BIOS/video/INT 10h/mode/present, input/keyboard/mouse/INT 16h/33h/focus,
  audio init/port/speaker/PCM-helper, timer/state-checkpoint, overlay-load and
  named generated-metadata guest-function boundaries; guest overrides use
  `RECOMP_ENTER` skip semantics without editing generated C.  Default off emits
  no logs/changes state/files; enabled via `--enhance`/`--no-enhance`,
  `SIMEARTH_ENHANCE` or host prefs `enhance` (CLI > env > prefs; invalid specs
  exit 2 before boot), with `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` hook-fire
  telemetry and exit summary.  Two off-by-default pilots: `guest-trace`
  (curated named guest entries, optional `SIMEARTH_ENHANCE_GUEST` selection)
  and `mute-focus` (host master mute on window focus loss, restores prior user
  mute on gain).  Documented in `docs/ENHANCEMENTS.md`; build integration in
  CMake/build.ps1/runtime selftest; `tools/runtime_selftest.c` includes 127
  layer checks (suite total 755 game-free checks, including live `audio.pcm`
  bridge/writable-PCM checks) and `tools/enhancements_test.py` covers 17
  cases; real-window mute-focus and guest-trace checks pass in
  `host_options_test.py --window`.  `audio.pcm` hooks are now wired into the
  live `audio_fill` mixed-PCM boundary via `audio_set_pcm_hook` (atomic
  active-slot swap, reentrancy guard, default off byte-identical).
- **Audio synthesis for all sound modes + host volume/mute:** documented Sound
  Mode letters (`I/N/A/B/C/T`) in `docs/AUDIO.md`; beyond Mode I internal PC
  speaker, `audio.c` now has deterministic AdLib/SB OPL2 (A/B), Covox Sound
  Master AY8930 (C) and Tandy SN76489 (T) synthesis fed by an ordered
  register-event ring (winmm waveOut on Windows, SDL2 audio callback on
  non-Windows SDL2 builds, silent stub only without SDL2).  Fidelity
  improvements: OPL2 log-domain envelopes/KSR/KSL/EG-type/feedback/waveforms
  and read-driven timer A/B probe; AY8930 banked Bank A/B registers, duty
  cycles, 16-bit expanded periods (with hardware-verified octave rule),
  5-bit volume, 32-step envelopes and LFSR noise; SN76489 15-bit LFSR
  white/periodic noise rates and 2 dB/step volume curve; per-engine
  approximations and remaining gaps documented in `docs/AUDIO.md`.  Host
  `SIMEARTH_VOLUME`/`SIMEARTH_MUTE` master gain/mute applies to every
  backend/mode; Mode N remains silent.  `tools/audio_test.py` runs 18 live
  port/ISR/volume cases plus 87 deterministic offline synthesis/scheduler
  checks (44 original + 43 fidelity/PCM-hook checks) with WAVs in
  `work/audio_tests/synth_*.wav`.
- **Conformance SMC fixes and 98% static-chrome gate:** fixed GR.OVL
  self-modifying blitter masks (`recomp_smc_exec8`), bringing all 5 DOSBox
  conformance scenarios to `issues=none` and 99.89-100.00% static-chrome exact
  match (3 scenarios 100%, cursor/year-digit overlays only remaining), gated at
  `--min-chrome 98%` (up from 85%); Mars save stable-prefix differential and
  repeated-recomp byte determinism pass; whole-frame exact ~72.6-99.8% because
  the no-game terrain map is randomized.
- **Asynchronous guest INT 09h keyboard dispatch / loop-back polling:**
  enabled `RECOMP_IRQ` so lift16's `RECOMP_TICK(cpu)` loop back-edges call
  `recomp_tick()`, which shares `runtime_service_polls()` with `recomp_enter`
  to pump `platform_ui_poll`, timer IRQs, mouse callbacks and keyboard IRQs
  during guest spin-waits.  Key events invoke the guest hook `1692:071A` with
  a real IRET frame, PIC EOI accounting (`out 0x20` / built-in `F000:E009`
  chain, auto-EOI fallback), BDA key/flag updates, and stack-balance checking.
  Added `[IRQ09]` `src=` origin tracing, `[IRQ]` counters
  (`kbd_from_tick`/`tick_polls`/`pic_eoi`/`eoi_auto`/`unbalanced`),
  `SIMEARTH_TICK_BUDGET`, new `int09_async` playtest (44 guest-hook events,
  12-14 delivered via `src=tick`, 0 misses/unbalanced), strengthened
  `keyboard_events`/`smoke_test` assertions.
- **Real interactive input QA and fixes:** `tools/real_window_smoke.py` drives
  real OS keyboard/mouse input on Win32 GDI and MSYS2 SDL2 windows through
  Save-with-typing, Quit-Discard, Load, resizing, zero-delay clicks, Globe and
  window close (5/5 scenarios on both builds, ~26 s each at default
  `--time-scale 4`); `src/main.c` queues raw mouse button edge snapshots so
  fast press+release pairs are not collapsed, SDL presentation recreates its
  streaming texture when video dimensions change, and both Windows backends
  are DPI-aware.  The earlier header-menu freeze is fixed by pumping window
  messages from `recomp_enter` via `platform_ui_poll`
  (`tools/real_mouse_smoke.py`).  `tools/mode_window_smoke.py` covers 6/6
  interactive display modes E/V/e/M/m/H on both builds.
- **Tail-jump trampoline + map paint / Air Sample regressions:** fixed the
  host stack overflow (`0xC00000FD`) in the mutually tail-jumping map/edit UI
  loop (`ovl26_2EA5A` <-> `ovl26_2F12B`) with `recomp_tail_set`/
  `recomp_tail_set_dispatch`/`recomp_run_tail`/`recomp_tail_drain` emitted by
  the lift driver and drained by the runtime/main/dispatch; no pcrecomp edits
  or new lift seeds and lift counts unchanged.  Added
  `tools/test_lift_tables.py` tail-rewrite check and runtime direct/dynamic
  trampoline checks.  `map_paint` (Edit canvas + terrain Rock brush drag
  stroke) and `air_sample` (Graphs -> Air Sample paused/no-game open/close)
  playtests pass with no misses/stack overflow.
- **Playtest coverage and parallel runner:** `tools/playtest.py` now has 33
  parallel scenarios (default `--jobs min(8, cpu_count//2)`, `--jobs 1`
  sequential), all passing in ~100 s with 8 workers: New Planet/setup,
  copy-protection, all 8 scenario planets, Experimental/Average/Hard/Easy
  toggles, Save/Load/Save As plus Cancel/OVERWRITE No/Yes and
  directory-collision/read-only error modals, PCX Snapshot one/four plus
  Cancel/auto-number/collision-delete/deep `snap6` numbering, in-game control
  sweep, Models diagrams + energy-row selection + slider OMEGA
  spend/regeneration OCR, Windows Gaia/Report/Tutorial/Glossary/History (15
  graph categories), Graphs ratio windows and Air Sample, Options toggles +
  Compress Edit Screen + cwd `simearth.win`, Speed/Date controls, terrain/
  disaster palettes + Earthquake direction, climate/data layers and Earth
  Modern maps, map painting, and 42 s long simulation with evolution-notice
  dismissal.
- **Error/config hardening and tests:** `tools/error_config_test.py` (72 cases)
  covers config syntax/letters, host `[CFG]` token/size rejection, CLI errors,
  missing/truncated EXE/OVL/DAT/NDX/WIN, read-only game-dir save isolation,
  guest-initiated delete isolation, and original game-dir integrity.  Host
  propagates guest DOS exit codes (invalid config/display returns 1), validates
  resources pre-boot, restricts writes/deletes to cwd basenames, and validates
  overlay section extents.
- **Display modes:** promoted genuine misses for Lores EGA, mono/Hercules and
  VGA mode 12 (`tools/mode_test.py` now fails on unexpected misses; invalid
  `C`/`L` exit 1; E/V/e and substituted M/m/H run with 0 misses;
  `docs/VIDEO.md` updated); interactive window coverage in
  `tools/mode_window_smoke.py`.
- **Linux/WSLg validation:** proper X11/Wayland windowed runs and
  PulseAudio/dummy/ALSA-fallback audio checks; persistent audio backend
  reporting after clean window close (`audio.c`); `ensure_work_dir()` on fresh
  cwd; `tools/linux_window_smoke.py` passes 3/3 scenarios (flow 12 checks,
  modal_close 4 checks, audio) with XSendEvent/XTEST, screenshots and
  PulseAudio monitor PC-speaker PCM capture (~8.7 s active across 9 tone runs
  over the flow).  Physical Linux desktop/audio hardware and macOS remain
  unverified.
- **Release/CI verification and packaging:** version `0.3.0` aligned across
  `CMakeLists.txt`, `CHANGELOG.md` and `docs/RELEASE.md`; annotated local
  `v0.3.0` tag created on the verified release commit (not pushed/public yet)).  Added `scripts/verify_release.ps1` (user-supplied
  `--game-dir`/`SIMEARTH_DIR`, preflight, fresh lift to
  `work/release/lift_report.txt`, `check_symbols.py`, `check_docs.py`, Release
  build, repo audit, headless smoke, optional
  `--full-tests`/`--desktop-tests`/`--package`/`--dry-run`) and
  `scripts/package_release.ps1` (source-only `git archive` zip with version
  alignment, clean-tree/forbidden-entry checks, `.sha256` and manifest; never
  overwrites unless `--force`; excludes game data, `src/recomp/gen/`, `work/`,
  build outputs and binaries).  Hardened `.github/workflows/repo-hygiene.yml`
  with Python/PowerShell syntax, game-free lift-table/video/runtime selftests,
  `check_symbols.py --selftest`, `save_format.py --selftest`, `check_docs.py`
  (+ `--selftest`), audit and packaging dry run; added manual self-hosted
  `.github/workflows/release-verify-selfhosted.yml` for full verification with
  runner-local game files; added `docs/RELEASE.md` (fresh clone, release
  checklist, versioning/tagging, artifact contents, hosted-CI limitation and
  limitations) and refreshed README/AGENTS/STATUS.
- **Docs/tests:** refreshed README/AGENTS/STATUS/TESTING/PLAYTEST/CONFORMANCE/
  ROADMAP/GUEST_ABI/SAVE_FORMAT/MODULES/QOL/ENHANCEMENTS/AUDIO/VIDEO/IRQ/
  ANATOMY, added `docs/AUDIO.md`, `docs/RELEASE.md`, `tools/audio_test.py`/
  `error_config_test.py`/`real_window_smoke.py`/`mode_window_smoke.py`/
  `save_backup_test.py`/`check_docs.py`; final lift 1,552 functions (1,253
  resident + 299 overlay), 21 chunks, 0 errors, 4 unresolved dynamic stubs.

### Known limitations

- Physical Linux desktop/GPU/audio hardware and macOS runtime validation
  remain incomplete (WSL2/WSLg X11/Wayland + PulseAudio monitor capture and
  dummy drivers validated; no physical playback listening).
- Alternate display modes lack authentic `lcegaIA`/`monoIA`/`tdygaIA`
  resources in the reference install; HAL/headless and substituted-resource
  interactive smoke tests pass, but `T`/`2` abort at the missing font loader
  and mono/Hercules substituted art is not authentic; no full alternate-mode
  playthrough.
- Audio synthesis for A/B/C/T is approximate (no exact OPL2/AY8930 timing or
  rhythm mode); real-hardware/DOSBox audio comparison and interactive
  listening remain unverified, and host volume/mute has no in-game mixer UI.
- Remaining save/state fields (physical coarse-layer identities, most
  scalar/flag chunks, full climate/biology/civ/UI layouts), additional
  terrain/civilization brush types/multi-stroke edits, quantitative simulation
  effects, disk-full/arbitrary permission write errors, snapshot numbering past
  `snap6`/100+ wrap and physical non-US keyboard hardware validation remain
  follow-up work.
- Hardware IRQs are dispatched cooperatively on the main thread (function
  entries, blocking waits and 8192-iteration loop back-edges), not on a
  separate preemptive CPU thread; instruction-level latency differs from
  DOSBox.
- Public hosted CI cannot lift/build/smoke without user-supplied game files;
  it runs only game-free checks, while full verification runs locally or on a
  self-hosted runner with a game directory.

## 0.2.2 - 2026-12-18

### Fixed

- **Interactive window froze on real mouse header clicks:** top menu/header
  buttons enter a guest modal loop that runs lifted code without software
  interrupts.  Headless scripted mouse input fed `platform_mouse()` directly
  and never exercised the Win32/SDL message queue, so real mouse events stopped
  being pumped and the window wedged.  `recomp_enter` now calls
  `platform_ui_poll(g_cpu)` before the mouse/keyboard polls so messages are
  drained during modal loops.  Added `tools/real_mouse_smoke.py`, which drives
  a real OS File-header drag and Continue click; passes on both Win32 GDI and
  MSYS2 SDL2 builds with the window responsive throughout.

## 0.2.1 ? 2026-12-18

### Fixed / added

- **Overlay switch tables:** fixed `tools/lift_simearth.py:jump_tables` to
  index overlay tables relative to the overlay code slice, accept partial
  range-guarded tables, and validate embedded-table arm targets by decoding
  at the target.  This lifts `ovl19`/`ovl21`/`ovl23` switch arms to internal
  `switch` cases and fixes stack-overflow crashes when selecting Aquarium,
  Stag Nation, Earth Cambrian/Modern, Mars, Venus or Daisyworld.
- **New lift seeds:** promoted the scenario initialization/switch/thunk
  targets (`2EC56`, `2EC6F`, `2EC87`, `2DBE0`..`2DBFA`, `023CE`, `0D989`/
  `0D98F`/`0D995`/`0D99B`); lift is now 1,366 functions (1,082 resident +
  284 overlay), 19 chunks, 0 errors, 10 unresolved dynamic stubs.
- **Playtest coverage:** added `planets` (all 8 built-in scenario planets
  start and close Help into a running simulation with 0 misses) and
  `game_modes` (Experimental checkbox and Average/Hard/Easy radios), bringing
  `tools/playtest.py` to 12 scenarios, all passing.

## 0.2.0 — 2026-12-18

### New / fixed

- **Text rendering:** implemented BIOS `INT 10h AH=11h AL=30h` font-info
  service and embedded IBM VGA 8x8/8x14/8x16 ROM glyphs; top menu/status,
  window titles, Help, dialogs and the Atmosphere Model diagram now render
  legibly and match DOSBox layout.
- **Menu/UI input:** press-drag-release menus, File -> New Planet / Load /
  Save / Quit, right-side Edit/Globe/Info, view icons and left controls work
  in the playtest flows; menu behavior and no-game disabled controls were
  calibrated against DOSBox 0.74-3.
- **Copy protection:** embedded the public Appendix C planetary fact table
  (Venus/Earth/Mars) and auto-fill the answer at the `fn_261CC` comparison so
  empty Continue proceeds on both pre-patched and unmodified `SIMEARTH.EXE`.
- **New Planet:** full flow (setup, difficulty, random/Aquarium/Mars/etc.
  choices, time-scale dialog, Dawn of Gaia intro, running simulation) works.
- **Save/load:** File -> Save Planet writes complete files in the process cwd
  (unbuffered DOS-style writes, handles closed on termination); File -> Load
  Planet enumerates `.PLA` files, opens and resumes the simulation.
- **DOS runtime:** added INT 21h `3Bh` chdir, `4Eh/4Fh` find-first/next with
  DTA records and wildcard matching, safe delete/write path handling (never
  modifies the original game directory).
- **Playtest:** 10 scripted scenarios now pass, including New Planet,
  save/load round-trip and clean File -> Quit exit 0.
- **Conformance:** entry slice `difftest16` now 146/146 agree after upstream
  fixes; DOSBox harness scenarios updated for Enter-to-close-Help and longer
  initial waits; all recomp logs have no issues after promoting `27180`.
- **Portability/audio:** Linux/WSL2 builds validated (SDL2 and headless
  no-SDL2); SDL2 non-Windows PC-speaker audio callback added; silent stub
  without SDL2.
- **Upstream pcrecomp:** computed-ret opt-in in `lift16` and `difftest16`
  `_CODE_SEG` fix landed locally with tests and consumed by the lift driver.
- **Docs/release:** refreshed README, AGENTS, STATUS, ROADMAP, TESTING,
  PLAYTEST, CONFORMANCE; added LICENSE (MIT), NOTICE and this changelog.

### Known limitations

- Real Linux desktop display/audio and macOS runtime validation not done
  (WSL2 headless + dummy SDL2 drivers only).
- Alternate display modes only have HAL smoke tests; Display Mode E / EGA
  mode 10h is the fully validated path.
- Audio covers Sound Mode I internal PC speaker only; AdLib/Sound Blaster/
  Covox modes are not implemented.
- Guest INT 09h keyboard ISR was polled via INT 16h/33h rather than dispatched
  asynchronously; INT 08h timer IRQ was dispatched (resolved in 0.3.0: both
  are dispatched as hardware IRQs at function entries and loop back-edges).
- Broader manual QA across all built-in scenario planets, Experimental mode,
  every tool and save-as/snapshot/edge cases remains.
- 10 unresolved dynamic far stubs remain in the dispatch table (not hit on
  tested paths).
