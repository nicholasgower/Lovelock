# In-game settings overlay and hard restart (issue #4)

Lovelock has a host-owned settings overlay drawn over the guest framebuffer.
It exposes every host option that is configurable from the command line,
persists changes to the host prefs file, preserves the
CLI > environment > prefs > default precedence, and includes a confirmed
**Restart game** action for options that take effect only after a fresh guest
boot.  No lifted/generated C is edited and no third-party UI library is
linked: the overlay is implemented in `src/recomp/host_ui.h/.c` using the
embedded public IBM VGA 8x8 BIOS font from `src/recomp/bios_font.h`.

With no overlay interaction (the default), the overlay is closed, draws
nothing, logs nothing, and leaves all input, guest execution, snapshots and
saves unchanged.  `F9` is the host-only open/close hotkey; it is swallowed
before guest keyboard translation like F11 (fullscreen) and F12 (screenshot).

## Hotkey and controls

- **F9** opens/closes the overlay in the real Win32 GDI and SDL2 windows.
  While open it captures keyboard and mouse input, releases any guest-held
  keys/buttons on open (`ui_release_all_input`), freezes guest keyboard/mouse
  delivery (paused input) and shows the OS arrow pointer so mouse navigation
  has a visible cursor.  Closing resumes normal guest input.
- F9 was verified against the guest hotkey lookup table (`DS:9643` / linear
  `0x5ACD3` in the MZ image): it contains arrows/Home/End/PgUp/PgDn/Insert/
  Delete/Space/F1 (`0x3B`) and letter keys but **no F9 (`0x43`)** (and no F11/
  F12); the per-scancode table `DS:95C3` is reset to unbound `0x80`.  F9 is
  therefore a non-conflicting host shortcut.
- **Keyboard (list):** Up/Down select rows (wrap), Home/End jump to first/
  last row, Left/Right change a value (enum previous/next, bool toggle, int
  -/+5 clamped 0..100), Enter/Space activate (enum next, bool toggle, int +5,
  text edit, Restart game…, Close overlay), Esc/F9 close.  Locked CLI/env
  rows show a status message and cannot be changed.
- **Keyboard (text edit):** printable ASCII appends; Backspace deletes;
  Enter validates/saves; Esc/F9 cancels the edit (keeps the previous value).
  Delete is ignored.  Mouse **OK**/**Cancel** buttons also work.
- **Keyboard (restart confirm):** default focus is **Cancel**; Left/Right/Tab
  switch buttons; Enter/Space confirms the focused button; Esc/F9 cancels.
- **Mouse (list):** left-click a row to select it; clicking the left third of
  an editable numeric/enum/bool row decreases/toggles, the middle activates/
  toggles/cycles, the right third increases/toggles; clicking a text row opens
  edit; clicking **Restart game…** opens the confirm dialog; clicking **Close
  overlay** closes.  Restart confirm and edit dialogs have clickable buttons.
- Focus loss while open still releases guest input and runs the existing
  focus handlers; the overlay stays open.

## Option inventory and classification

`src/recomp/host_ui.c` owns the table (`host_ui_setting_desc()`, 11 rows).
Every interactive setting is a `key = value` entry in the existing host prefs
file (never `SIMEARTH.CFG`, never the game directory).  `HostUiSource`
records where the session value came from.  Rows whose source is CLI or a
pre-existing environment variable are displayed with `[CLI]`/`[ENV]` and are
locked for the session; edits are refused with a trace/status message so
precedence is preserved.  Prefs/default rows are editable and write prefs.

| # | Prefs key | CLI option(s) | Precedence (source) | Classification | Justification / live path |
|---|-----------|---------------|---------------------|----------------|---------------------------|
| 0 | `scale` | `--scale auto\|1\|2\|3\|fit` | CLI > prefs > default (`auto`) | **Hot-swappable** | Updates `g_host_scale_mode`; resizes the window client immediately through `SDL_SetWindowSize` / `win32_apply_client_size` (fullscreen keeps its presentation until exited, then uses the new scale). |
| 1 | `fullscreen` | `--fullscreen` / `--windowed` | CLI > prefs > default (`false`) | **Hot-swappable** | Calls the same backend toggle as F11/Alt+Enter (`sdl_set_fullscreen` / `ui_win32_set_fullscreen`). |
| 2 | `volume` | `--volume 0..100` | CLI > env `SIMEARTH_VOLUME` > prefs > default (`100`) | **Hot-swappable** | `audio_set_master_volume(v/100)` at the final mixed-PCM boundary (no guest/PIT change) and updates `SIMEARTH_VOLUME`; step ±5. |
| 3 | `mute` | `--mute` / `--no-mute` | CLI > env `SIMEARTH_MUTE` > prefs > default (`off`) | **Hot-swappable** | `audio_set_master_mute()` and updates `SIMEARTH_MUTE`. |
| 4 | `save_backups` | `--save-backups` / `--no-save-backups` | CLI > env `SIMEARTH_SAVE_BACKUPS` > prefs > default (`on`) | **Hot-swappable** | Runtime backup check reads `SIMEARTH_SAVE_BACKUPS` before each write-intent save open; the overlay updates the env var and prefs. |
| 5 | `sound` | `--sound auto\|config\|adlib\|sb\|pc\|covox\|tandy\|none` | CLI > env `SIMEARTH_SOUND` > prefs > default (`auto`) | **Restart required** | The guest config sound policy and sound hardware/driver/timer ISR setup are chosen at boot (`sim_set_config_sound_policy`, audio init); changing live would leave partially initialized guest driver state. |
| 6 | `substitute_resources` | `--substitute-resources` / `--no-substitute-resources` | CLI > env `SIMEARTH_SUBSTITUTE_RESOURCES` > prefs > default (`off`) | **Restart required** | Alternate-mode fallback resources are validated/prepared in a private temp dir during initial resource/mode loading; a restart gives a clean fallback state (also ensures `SIMEARTH_SUBSTITUTE_RESOURCES` is exported before boot). |
| 7 | `enhance` | `--enhance LIST` / `--no-enhance` | CLI > env `SIMEARTH_ENHANCE` > prefs > default (off/`none`) | **Restart required** | Enhancement hooks/features (`guest-trace`, `mute-focus`) are registered/configured at boot; restart re-runs `enhancements_configure` with the saved prefs value. Text edit validates via `enhancements_check_spec`; empty input saves `none`. |
| 8 | `game_dir` | `--game-dir DIR` | CLI > env `SIMEARTH_DIR` > prefs > default built-in path | **Restart required** | The MZ image, overlays, config/resources and game-dir cwd fallback are loaded/validated at boot from the resolved directory; validation requires `SIMEARTH.EXE` in the chosen directory (relative paths resolve from the original startup cwd). |
| 9 | `exe` | `--exe FILE` | CLI > prefs > default (auto `SIMEARTH.EXE` in game dir) | **Restart required** | The guest image is loaded once at boot (`sim_load_image`); validation requires a readable file. `exe` is a new host prefs key (CLI `--exe` still wins). |
| 10 | `keymap` | `--keymap FILE` | CLI > env `SIMEARTH_KEYMAP` > prefs > default (none) | **Restart required** | The remap file is validated and loaded into the host keymap at boot; validation parses the candidate with `keymap_load_file` before persisting. Clearing the text edit writes/removes the prefs key (`game_dir`/`exe`/`keymap` empty input = clear the prefs override back to default/auto/none; logging `[UI] cleared ...`). |

Excluded intentionally:

- `--help` / `-h` and `--version` / `-V` are meta actions that print and exit
  before boot; not settings.
- `--prefs FILE` selects the prefs file itself and `--data-dir DIR` selects the
  process data root/cwd/log location before prefs and boot; both are launch
  context, not guest settings.  `--prefs` is displayed in the overlay's
  prefs path and `--data-dir` is preserved across Restart game.
- Environment-only `SIMEARTH_*` testing/automation variables (`SIMEARTH_KEYS`,
  `SIMEARTH_TRACE`, `SIMEARTH_WATCHDOG`, `SIMEARTH_UI_SCRIPT`, etc.) are not
  settings rows.  `SIMEARTH_ENHANCE_TRACE` remains environment/prefs
  controlled outside the overlay.

## Persistence and precedence

- Saving uses `host_prefs_update_file()` / `host_prefs_remove_key()` in
  `src/recomp/host_ui.c`: reads the
  existing prefs file, replaces active occurrences of the key (case-insensitive
  key match; first occurrence position wins, later active duplicates dropped)
  or appends `key = value\n` when absent, and preserves comments, blank
  lines, unrelated keys and line-ending style of untouched lines.  A missing
  file is created with just that key; invalid values containing CR/LF are
  rejected.  The prefs path is the resolved host prefs path (never in the game
  directory, never `SIMEARTH.CFG`); a write failure keeps the old value/status
  error in the edit dialog.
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
2. At the end of `main`, `host_restart_spawn()` restores the four environment
   variables Lovelock may have exported from CLI/prefs
   (`SIMEARTH_VOLUME`, `SIMEARTH_MUTE`, `SIMEARTH_SAVE_BACKUPS`,
   `SIMEARTH_SUBSTITUTE_RESOURCES`) to their saved pre-start values (unset if
   originally unset), clears the one-shot test-only `SIMEARTH_UI_SCRIPT`, and
   switches to the original startup cwd.  This preserves CLI > env > prefs on
   the child and keeps relative launch arguments/`--data-dir`/`--prefs`
   resolution identical.
3. The native executable path is resolved (`GetModuleFileNameA` on Windows,
   `/proc/self/exe` or `argv[0]` on POSIX) and started with the **original
   `argv[0..argc-1]`** and inherited standard handles (`_spawnv(_P_NOWAIT, …)`
   on Windows, `fork`+`execv` on POSIX).  The child therefore keeps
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

## Headless backend and tests

`HostUi` is platform-independent: `host_ui_key_event()`,
`host_ui_char_event()`, `host_ui_mouse_move()`, `host_ui_mouse_button()` and
`host_ui_render_rgb(ui, rgb24, w, h)` contain the whole state machine and
renderer.  `HostUiHeadless` (`host_ui_headless_*`) is the in-memory headless
test backend (synthetic events + RGB24 game frame, no SDL/Win32 dependency).
The real Win32/SDL2 backends only translate OS events, feed the same API, and
call `host_ui_render_rgb` on the presentation copy after `video_render_rgb`
(so guest framebuffer snapshots/saves stay untouched).

Test-only scripted overlay input for headless executable runs:
`SIMEARTH_UI_SCRIPT="ms:key:F9;ms:key:HOME;ms:key:RIGHT;ms:str:text;ms:key:ENTER;ms:char:41;ms:mouse:x:y:btn:down;..."`.
It is only read when set, drives the real `HostUi` state machine through
`platform_ui_poll` even with `SIMEARTH_HEADLESS=1`, and is cleared before a
restart so it does not replay in the child.  Key names: `UP`, `DOWN`, `LEFT`,
`RIGHT`, `ENTER`/`RETURN`, `ESC`/`ESCAPE`, `BACKSPACE`/`BS`, `DELETE`/`DEL`,
`TAB`, `SPACE`, `HOME`, `END`, `F9`.  `ms:shot:save`, `ms:shot:copy` and
`ms:shot:reveal` run the F12, Ctrl+F12 and Shift+F12 screenshot actions.

Run:

```powershell
py -3.14 tools/host_ui_test.py --exe build/Lovelock.exe
py -3.14 tools/host_ui_test.py --exe build/sdl/Lovelock.exe
py -3.14 tools/host_ui_test.py --selftest-only
py -3.14 tools/host_ui_test.py --selftest-only --compiler msvc
```

- Game-free C selftest (`tools/host_ui_test.c` + `src/recomp/host_ui.c`):
  343 checks covering the 11-row inventory/classification, defaults and
  sources/CLI+env locks, prefs update/removal writer (comments/duplicates/no
  trailing newline/missing file/invalid values), headless rendering
  determinism and closed-pass-through at 640x350 and 320x200, hot changes +
  live apply + persistence, restart-required rows, text edit validation/
  backspace/OK/Cancel/empty-path-clear/empty-enhance→`none`, keyboard and mouse
  navigation, and restart confirm/cancel/mouse-button decision.
- Headless executable integration (`tools/host_ui_test.py`): 12 boot cases on
  both MSVC Win32 GDI and MSYS2 gcc SDL2 builds — help overlay markers,
  unchanged default boot (no `[UI]`), new `substitute_resources`/`exe` prefs
  keys + invalid values, overlay open/close, hot scale/volume/mute persistence
  with comments preserved, CLI-locked volume, restart-required sound/
  substitute_resources persistence (no live apply, no relaunch), enhance text
  edit persist, restart cancel, and confirmed restart with `--data-dir` as
  described above.

## Real-window manual verification checklist

Automated tests are headless by project policy; real window rendering/input
needs a manual pass on a Windows interactive desktop (and optionally Linux/
WSLg) for both Win32 GDI (`scripts\build.ps1 -Release`) and SDL2
(`build\sdl\Lovelock.exe`):

1. Launch normally with no options; confirm the game/splash behaves exactly as
   before, F9 is not delivered to the guest, and no `[UI]` output appears.
2. Press F9 mid-game: confirm the dimmed, centered overlay drawn over the
   game frame, title/footer text legible, selected row highlighted, and the OS
   arrow cursor visible; guest simulation continues behind it and guest
   keyboard/mouse input is paused (mouse movement/clicks/keys do not affect the
   game).
3. Keyboard: navigate all 11 rows plus Restart game…/Close overlay with
   arrows/Home/End; change scale (window resizes live), fullscreen (toggles
   and restores), volume/mute (audio changes live), save backups; confirm
   status line reports Saved/apply or restart required and title shows
   `restart needed` when applicable.
4. Mouse: hover highlights, click row left/middle/right zones changes values,
   click text row opens edit, type/Backspace/Enter saves, click OK/Cancel
   buttons, click Close overlay; verify clicks never reach the guest.
5. Text edit: edit `enhance` (empty→`none`), `keymap`, `exe`, `game_dir`;
   verify invalid paths/enhance lists show an inline error and stay in edit,
   Esc cancels without changing prefs; verify long paths clip cleanly.
6. Launch with `--volume 42 --sound pc --scale 1` (and/or env vars): confirm
   rows show `[CLI]`/`[ENV]` and refuse edits with a status message; prefs file
   stays unchanged for locked rows.  Check prefs file comments/other keys are
   preserved after edits and that `SIMEARTH.CFG`/game dir are untouched.
7. Restart: press F9, select Restart game…, verify modal text warns about
   unsaved progress and default focus is Cancel; Enter/Esc cancels and resumes
   guest input; select Restart and confirm; parent exits cleanly, new window
   starts with original args/settings (e.g. changed restart-required `sound`
   now applied), logs/data dir preserved.  Repeat while in fullscreen and while
   a save/load path is open (progress discard is expected only after confirm).
8. Focus loss: hold a guest key/mouse button, open F9, alt-tab away and back;
   confirm no stuck input and overlay remains responsive; close then confirm
   guest keys/mouse work again.
9. Resize/fullscreen while open: overlay panel re-centers/responds at 1x/2x/3x/
   fit/fullscreen and in alternate modes (V/e/M/m/H/T/2); mouse hit-testing
   matches drawn rows.
10. SDL2-specific: verify arrow cursor appears/disappears (transparent
    cursor restore), SDL_TEXTINPUT editing works for letters/digits/punctuation,
    and F9/F11/F12/Alt+Enter are swallowed only as host shortcuts while open.

Not implemented / limitations: clipboard paste/copy helpers (not needed for
ASCII path/list editing; SDL2/Win32 clipboard integration could be added
later), non-ASCII text editing in overlay fields (ASCII printable only),
mouse wheel scrolling (all rows fit 320x200+), physical Linux/macOS manual
window verification, and live hot-apply for the restart-required rows listed
above (they are intentionally configured via the confirmed restart).
