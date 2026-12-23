# Lovelock — verification and test notes

Date of last full verification: 2026-12-18, Windows host (MSVC 19.52,
CMake 4.3.3), MSYS2 gcc SDL2 build, and WSL2 Ubuntu 24.04.5 (gcc 13.3,
CMake 3.28, SDL2 2.30 with WSLg X11/Wayland/PulseAudio).  Details of the
DOSBox reference harness are in `docs/CONFORMANCE.md`; scripted scenarios are
in `docs/PLAYTEST.md`.

## Agent test policy

All agent-run tests must be **headless**, including DOSBox checks.  Headless
`conformance.py` uses dosbox-automation (SDL dummy video/audio + loopback REST
API; default `C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe`) and
is allowed.  Do not run visible-window/desktop-driving tests
(`real_window_smoke.py`, `real_mouse_smoke.py`, `host_options_test.py
--window`, `mode_window_smoke.py`, `linux_window_smoke.py`) from agent
sessions; they hijack the user's desktop.  Skip/report any check that only has
an interactive path until a headless implementation exists.

`tools/host_ui_test.py` (issue #4, see `docs/OVERLAY.md`) compiles/runs the
game-free C selftests for `src/recomp/host_ui.c` and `src/recomp/host/` (every
`tools/host_tests/*_test.c`, 69,169 checks in total, plus the reference page test,
which grows with its topics) and 70 headless (113 on SDL2)
boot integration cases (scripted `SIMEARTH_UI_SCRIPT` events, prefs
persistence, CLI locks, restart-required rows, confirmed self-relaunch with
`--data-dir`, composed client-area snapshots) on both Windows builds; it is also wired into
`scripts/verify_release.ps1 --full-tests` and game-free CI.

## Commands that pass today

```powershell
py -3.14 tools/lift_simearth.py
py -3.14 tools\check_symbols.py
py -3.14 tools\check_symbols.py --selftest
py -3.14 tools\check_docs.py
py -3.14 tools\check_docs.py --selftest
py -3.14 tools\crash_triage.py --selftest
py -3.14 tools\debug_run.py --selftest
py -3.14 tools\inspect_miss.py --selftest
py -3.14 tools/test_lift_tables.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
py -3.14 tools\crash_report_test.py
py -3.14 tools\host_options_test.py
py -3.14 tools\settings_golden_test.py --exe build\Lovelock.exe
py -3.14 tools\safe_mode_test.py --exe build\Lovelock.exe
py -3.14 tools\error_page_test.py --exe build\Lovelock.exe
py -3.14 tools\first_run_test.py --exe build\Lovelock.exe
py -3.14 tools\host_ui_test.py --exe build\Lovelock.exe
py -3.14 tools\screenshot_test.py
py -3.14 tools\host_title_test.py --exe build\Lovelock.exe
py -3.14 tools\map_inspector_test.py
py -3.14 tools\enhancements_test.py
py -3.14 tools\playtest.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\save_format.py --selftest
py -3.14 tools\builder_test.py --stage work\release_builder\Lovelock-v0.7.0-Windows-x64 --game-dir "<SimEarth dir>"
py -3.14 tools\builder_gui_test.py --exe work\release_builder\Lovelock-v0.7.0-Windows-x64\Lovelock.exe --game-dir "<SimEarth dir>"
py -3.14 tools\audio_test.py
py -3.14 tools\audio_fidelity.py --check
py -3.14 tools\audio_mixer_test.py
py -3.14 tools\mode_test.py
py -3.14 tools\error_config_test.py
py -3.14 tools\save_backup_test.py
py -3.14 tools\save_bundle_test.py
py -3.14 tools\save_atomic_test.py
py -3.14 tools\file_dialog_test.py
py -3.14 tools\arch_fixture_test.py
py -3.14 tools\conformance.py run --scenario all --check
py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .
# Interactive/desktop-only (NOT for agent runs; see Agent test policy):
#   py -3.14 tools\host_options_test.py --window
#   py -3.14 tools\real_mouse_smoke.py
#   py -3.14 tools\real_window_smoke.py
#   py -3.14 tools\mode_window_smoke.py
```

Latest results:

| Check | Result |
|---|---|
| Builder GUI (`tools/builder_gui_test.py`, headless) | 47 game-free checks on Windows GUI-subsystem bootstrap / 49 on Linux SDL2 build (plus hosted CI compile + game-free run); full staged flow passes 69 checks on Windows and 71 on Linux (WSL2 Ubuntu 24.04, SDL dummy): picker queue/cancel, live 10-file checklist, text edit/Tab focus/config persistence, BMP 640x400 snapshots, worker build (`Built Lovelock` log, 100% progress, `ready.json`, uppercase game copy), Play hides menu (`window_visible=0`, buttons disabled), headless game watchdog exit 3, menu restored + `Lovelock exited (status 3).` log, already-built Play state; Linux no-args/no-TTY launch opens hidden GUI |
| Lift (`tools/lift_simearth.py`) | 0 lift errors ([current numbers](STATUS.md#current-numbers)); includes Sound Mode C/T ISRs, Snapshot seeds, `26212` (Save As OVERWRITE No), Globe callback/table seeds (`2812B`, `27DA7`, `0E086`), `2C8A0` (Globe scroll fallthrough), `03F10` (longer simulation ticks) and `238F4` (disaster palette/Plague), plus self-modifying 8-bit blitter instruction sites; SMC emitted via `recomp_smc_exec8` |
| Driver jump-table/SMC/tail test | `tools/test_lift_tables.py`: `ok: 3 overlay switch arms discovered with data_base`; `ok: 2 SMC sites discovered/emitted (unsupported ignored)`; `ok: tail jumps use trampoline and direct calls drain it` |
| Symbol metadata (`tools/check_symbols.py`) | `OK`: every catalog function, thunk, host symbol, emitted symbol and required runtime reference resolves; save-contract and `docs/MODULES.md` cross-checks pass; `--selftest` 24 positive/negative drift cases pass |
| MSVC Release build | succeeds (`scripts\build.ps1 -Release`) |
| Smoke (`tools/smoke_test.py`) | `SMOKE OK`, 640x350, 13 colours, nonblack samples ~5265, 0 misses, exit 3 (watchdog) |
| Crash reporting (`tools/crash_report_test.py`, headless) | 12/12 cases on MSVC Release and MSYS2 SDL2 builds: synthetic host faults `segv`/`abort`/`fpe`/`ill` (exit 139/134/136/132), recursion guard (`[CRASH] nested crash ignored`), `r6000`/`r6001` (exit 255), `guest_exit:9` (exit 9), `fatal_validation` and real missing-`--exe` validation failure (exit 1, no guest boot), report metadata/console capture/console output and normal watchdog exit 3 writing no report; manual visible-window checklist in `docs/CRASH.md` |
| Crash debugging helpers (`tools/crash_triage.py`, `tools/debug_run.py`, `tools/inspect_miss.py`) | game-free selftests pass in hosted CI: `crash_triage` 12/12 (R6000/cascade vs host-fault/clean/alternate-stack fixtures, UTF-16 logs), `debug_run` 17/17 (env scrub, protected vars, artifact classification, UTF-16), `inspect_miss` 8/8 (synthetic overlay mapping/file offset, bogus resident target, zero-filled target); live checks: `debug_run --name smoke --seconds 2` collected `run.log`/snapshots/dump and `crash_triage work/debug/smoke --json` reported `clean_watchdog` with `headroom=3870`; `inspect_miss 5 2C8A0` reported GLOBE.OVL section 5 offset `0x1110` with `lcall/dec/pop bp/retf` and `seeded=True generated_dispatch=True`; `inspect_miss -1 3443F` reported `bogus/invalid` outside resident range |
| Real-mouse smoke (`tools/real_mouse_smoke.py`) | passes on Win32 GDI and MSYS2 SDL2 builds: real OS File-header drag + Continue click, window stays responsive, `[COPYPROT]` reached |
| Real-window smoke (`tools/real_window_smoke.py`) | 5/5 scenarios (save, load, resize, modal_close, globe) pass on both Win32 GDI (MSVC Release) and MSYS2 gcc/Ninja SDL2 builds at default `--time-scale 4` (25.9 s GDI / 26.3 s SDL2) with 0 failures/misses; real keyboard, full New Planet/Save/Load/Quit flow, resizing coordinate mapping, WM_CLOSE + close button clean exit 0, and real Windows -> Globe open/animate/close |
| Mode-window smoke (`tools/mode_window_smoke.py`) | 6/6 default interactive modes pass on both Win32 GDI and MSYS2 SDL2 (~52-53 s each with full real-time drag cadence); current Win32 GDI re-run passes all 6 in 51.5 s with runtime `--substitute-resources`, and opt-in `--only T,2` passes both new modes in 19.6 s on Win32 GDI (SDL2 T/2 not re-run): native 2x client sizes, real splash/Help/main + resized File->New Planet + Continue clicks, 2-colour mono/Hercules, 0 misses, clean WM_CLOSE exit 0; details in `docs/VIDEO.md` |
| Playtest (`tools/playtest.py`) | full suite with `--all`, 0 failures (see `docs/PLAYTEST.md`) |
| Audio tests (`tools/audio_test.py`) | 19 live cases pass: Sound Mode I/i/N/A/a/B/b/C/c/T/t boot cleanly (I cases via explicit `--sound pc`); default-auto `Sound Mode: I` upgrades to AdLib/OPL2 A and dispatches `22C9:0596`; invalid D/x rejected with message and exit 1; sound modes program PIT0 divisor 18432 (~64.73 Hz) with expected timer dispatch rate, mode N stays BIOS 18.2 Hz, scale-4 confirms 4x fast-forward, and `SIMEARTH_VOLUME`/`SIMEARTH_MUTE` clamp/mute cases pass; plus 91 offline synthesis/scheduler checks (original 44 + 44 fidelity/PCM-hook checks: OPL2 envelope/waveform/TL/KSL/timer properties, AY8930 banking/duty/volume/envelope/noise, Tandy volume/noise/LFSR/period, speaker shape/frequency/ultrasonic-silence, and `audio.pcm` hook hash invariance/mutation/reentrancy; PIT0 scheduler math; WAVs in `work/audio_tests/synth_*.wav`) |
| Audio fidelity (`tools/audio_fidelity.py`) | game-free, in hosted CI: `--selftest` 37 metric checks; `--check` 92 checks on 25 synthetic register traces against stored DOSBox measurements (OPL2, SN76489) and documented equations (AY8930). `--baseline REF` shows both synths are byte-identical to `REF`, in mono and on both stereo channels; `--capture` re-records in headless dosbox-automation. See `docs/AUDIO.md` section 6 |
| Audio mixer (`tools/audio_mixer_test.py`) | game-free and silent, in hosted CI: unity identity, source gains, balance, mono, limiter ceiling, click-free fades, hook contract, test tone and meters offline, and the PC speaker tone filter (authentic identity, response, spectrum, note timing, click-free changes, NaN and silence) (MSVC and gcc); then the winmm backend on a fake device and the SDL2 backend on the `dummy` driver, with live control changes, no clicks from the mixer controls and no underruns.  There the speaker tone is only checked to take effect and stay in range; that its live changes are click-free is shown by the offline test.  Output device and latency (`audio_output_test.c`): missing, unplugged, failing and returning devices, and a switch during notes that keeps every sample; both backends also switch while playing. The volume of each device is set before it plays, and mute stays. See `docs/AUDIO.md` sections 7 to 10 |
| Video selftest | `video_selftest: ok, 233 checks` |
| Runtime unit selftest (`tools/run_runtime_selftest.py`) | `runtime_selftest: ok, 1748 checks` with MSVC `cl` and MSYS2 `gcc` on Windows, and on Linux and macOS; game-free sandbox under `work/runtime_selftest/` (emits catalog symbol metadata into the sandbox), synthetic game-dir fixtures unchanged; includes pure keymap.h checks, SMC 8-bit AND/OR/XOR/NOT/NEG dispatch/flag checks, tail-jump trampoline direct/dynamic drain checks, dynamic stack `CD imm CB` INT thunk handling, Help mouse-wheel scrolling (z-order/covered window, title fallback, clamping, CPU preservation and guest stack arguments), atomic `.pla` saves under every injected fault, Phase 6.1 enhancement-layer default-off/on hooks, typed boundaries, generated-metadata guest observe/override, mute-focus, guest-trace and `audio.pcm` bridge/buffer tests, plus crash report formatting, GitHub URL encoding/truncation, injected Copy/Open GitHub callbacks and recursion-guard checks |
| Enhancement layer (`tools/enhancements_test.py`) | 18/18 cases pass: help/CLI/prefs/env validation before boot, default-off boot no `[ENH]` + 640x350 snapshot, `guest-trace` named entries + `[ENH] fire` telemetry, `mute-focus` clean enable, CLI > env > prefs precedence, `--no-enhance`, custom `SIMEARTH_ENHANCE_GUEST` selection/bad-symbol rejection |
| Save-format selftest (`tools/save_format.py --selftest`) | `selftest ok: 100 table records, 40987 bytes, save + PCX checks passed` (game-free, read-only; includes chunk 63..83 mirror-transform, sea-level formula/displayed-copy/range relation checks, grid/layout contract drift selftest and `--fields` verified chunk roles/relations/contracts) |
| Semantic symbol check (`tools/check_symbols.py`) | after lift: all catalog entries validated against `src/recomp/gen` and the lift report; save-format/layout contract and docs references cross-checked; `--selftest` 24/24 drift cases pass |
| Mode tests | default `tools/mode_test.py`: E/V render clean, e/M/m/H blank with known missing-resource warnings (x7 for M/m/H), T/2 abort at font loader with exit 0, invalid C/L exit 1; `tools/mode_test.py --substitute` (runtime `--substitute-resources` private-temp fallback): E/V/e/M/m/H/T/2 all render nonblank frames (Tandy mode 09h 16 colours at 320x200, mode 13h 20 colours/nonblank linear at 320x200) with 0 unhandled ports and 0 dispatch misses, no font/tile aborts and no placeholder files left in temp game dirs |
| Error/config tests (`tools/error_config_test.py`) | 74 cases pass: config variants, host `[CFG]` token/size rejection, bad CLI/game dirs, missing/truncated EXE/OVL/DAT/NDX/WIN, read-only game-dir save isolation and guest-initiated delete isolation; original game dir hash unchanged |
| Save backup tests (`tools/save_backup_test.py`) | 7 cases pass: fresh create has no backup; Save As OVERWRITE Yes backs up exact sentinel bytes to sortable/collision-safe `work/backups/alt_<timestamp>-<seq>.pla` while guest save stays 40,987 bytes; Load/read-only leaves save unchanged with no backup; `SIMEARTH_SAVE_BACKUPS=0` disables; `SIMEARTH_BACKUP_DIR` override works; unwritable backup dir warns but guest save completes; isolated + original game dirs unchanged |
| Atomic saves (`tools/save_atomic_test.py`) | 8 game-free C/Python validator parity cases (`--selftest-only`), then 9 lifted-writer cases: successful overwrite, short write, disk full, failed rename, new save on a full disk, host-dialog destination, kill mid-write, temp cleanup on the next start, and game dir unchanged |
| Architecture fixture (`tools/arch_fixture_test.py`, issue #72) | 11 game-free digests of CPU helpers, video, PNG and audio match the recorded x64 values with GCC, MSVC and on ARM64 |
| ARM64 emulation (`tools/arm64_emu_test.py`, issue #72) | Needs Zig and QEMU ([ARM64.md](ARM64.md)): smoke test and two playtests on ARM64 Linux, and two whole Mars games whose saves and final frames are byte-identical to x64 |
| Linux package (`tools/linux_package_test.py`) | Linux only, game-free: the release tarball or AppImage opens a real X11 setup window, builds a stand-in game with its bundled tools, shows the right picture and plays a tone through PulseAudio; also native Wayland windows in Weston (`--wayland`), ALSA, no display, no sound server, and the oldest glibc.  Runs in CI job `linux-package`, and on Ubuntu 18.04 there ([RELEASE.md](RELEASE.md#linux-programs-glibc-and-sdl2)) |
| Windows backends (`tools/windows_backends_test.py`, issue #48) | Game-free, also on Linux: the game of a staged Windows package compiles and links with SDL2 and with Win32 GDI; nothing is started.  Runs in CI job `linux-package` |
| macOS app (`tools/macos_app_test.py`, issue #71) | Mac only, game-free: bundle contents, icon, linked libraries, `--version`/`--help`, start without game files from a folder and from `/`, and 24 save/open panel checks.  `--stub --modal` runs in CI job `macos` ([MACOS.md](MACOS.md)) |
| Host file dialog adapter (`tools/file_dialog_test.py`) | 14 cases pass headlessly with `SIMEARTH_FILE_DIALOG_SCRIPT` fake provider (no visible dialogs): Save Planet to chosen path outside cwd, Save As to a name no single code page holds, Load from chosen path (copy protection + resume), Save/Load Cancel, overwrite with mapped backup, backups disabled, `SIMEARTH_BACKUP_DIR` override, invalid save destination, missing load file, `guest` fallback picker, game-dir refusal (directly and through a folder link), and isolated/original game dirs unchanged. Native dialog appearance is manual-only (see `docs/QOL.md` checklist) |
| Host options (`tools/host_options_test.py`) | 67/67 headless CLI/prefs/env/keymap/screenshot-format/mouse-wheel cases; before the PNG change, 58/58 `--window` real Win32 GDI/SDL2 cases on both builds (scaling/fullscreen/F12/focus/keymap/mute-focus/guest-trace; details below) |
| Map-cell inspector (`tools/map_inspector_test.py`, issue #53) | Game-free, gcc and MSVC: C checks for the grid decoder, pointer mapping, text, legends and page, then 8,192 cells compared with the `tools/save_format.py` layout; the live check is the `map_inspector` playtest |
| Map viewer (`tools/host_tests/mapview_test.c`, issue #54) | Game-free, gcc and MSVC, run by `tools/host_ui_test.py`; the live check is the `map_viewer` playtest, which compares two exported layers with the saved planet ([MAP_VIEWER.md](MAP_VIEWER.md)) |
| Undo of land edits (`tools/host_tests/map_undo_test.c`, issue #56) | Game-free, run by `tools/host_ui_test.py`; the live check is the `map_undo` playtest ([MAP_UNDO.md](MAP_UNDO.md)) |
| Window title and icon (`tools/host_title_test.py`, issue #45) | Game-free C checks with gcc and MSVC: fake-memory snapshots, date rules per timescale, scenario/speed text, static fallback, CP437, truncation, change detection; icon files match their generator; `--exe` checks the icon resource without starting the program |
| First-run setup (`tools/first_run_test.py`, issue #21) | 88/88 headless cases on MSVC Win32 GDI and MSYS2 gcc SDL2 builds: a first start by folder window, typing and dropping, leaving on either page, wrong, incomplete and damaged folders, the save folder, copying old saves, starts in the game folder by every route, later starts without setup, and runs that must never see it; every copy of the game stays unchanged |
| Error page (`tools/error_page_test.py`, issue #27) | 76/76 headless cases (MSYS2 gcc SDL2 build): sixteen startup errors, folders with letters outside the system code page, closing by key, mouse and window close, every button, save, snapshot, backup and file window errors while playing with the wording the player reads (disk full, no such folder, in the game folder directly or through a link, backup folder blocked or refused, name too long, file in use, second version from a sync program), loads that fail with the running planet kept (cut short, online only, unreadable, in use, folder gone), the game's own file list (a save that cannot be read is not replaced, a refused load keeps the file name, a file changed after the check, a same-named planet in the game folder), the Save folder setting (planets only, gone or replaced by a link to the game folder while playing, `--data-dir`, quick-saves brought along), unchanged exit codes, nothing shown without a script; game folder untouched |
| Bundles of planets (`tools/save_bundle_test.py`, issue #39) | 4/4 cases, no game files needed: export and import on the command line, taken names, 25 hostile or damaged bundles that must leave no file behind, the game folder and wrong options |
| Host settings baseline (`tools/settings_golden_test.py`, issue #41) | 603/603 cases on MSVC Win32 GDI and MSYS2 gcc SDL2 builds: `--help`, generated prefs file, messages, exit codes and precedence of every option equal the recording made before the options moved into one table, extended for each option added since |
| Safe mode (`tools/safe_mode_test.py`, issue #26) | 27/27 headless cases on MSVC Win32 GDI and MSYS2 gcc SDL2 builds: eight kinds of broken prefs file and an unreadable one stop a normal start and not safe mode; prefs bytes kept until a reset is saved; Restart game before and after that; read-only file, failed write and no file at all; restart with spaces in every path; shortcuts file neither read nor written; game folder untouched |
| Host UI overlay (`tools/host_ui_test.py`, issue #4) | `host_ui selftest: OK (510 checks)` (game-free inventory/classes, source locks, comment-preserving prefs writer, headless 640x350/320x200 rendering, hot/restart-required commits, text edit, mouse/keyboard/restart decision), `host_widgets: OK (897 checks)`, `dashboard: OK (115747 checks)`, `events_test: OK (87155 checks)`, `mapview: OK (1561838 checks)`, `host_pages: OK (130 checks)`, `host_clipboard: OK (495 checks)`, `settings_render: OK (267926 checks)`, `host_settings: OK (9175 checks)`, `settings_tabs: OK (4089 checks)`, `win_args: OK (13 checks)`, `host_actions_test: OK (895 checks)`, `page_shortcuts_test: OK (12217 checks)`, `host_present: OK (31001 checks)`, `host_palette: OK (1459 checks)`, `window_state: OK (970 checks)`, `script_clock: OK (46 checks)` + 105 headless boot cases (155 on SDL2) on MSVC Win32 GDI and MSYS2 gcc SDL2 builds (help, unchanged default, new `substitute_resources`/`exe` prefs keys/errors, F9 open/close, hot persistence+live apply, mouse wheel switched off and on while Help is open, CLI lock, restart-required rows, text edit, reset all with a locked row, restart cancel, confirmed `--data-dir` self-relaunch with parent exit 0/child prefs/logs/work, composed client area at 1x-3x and fullscreen sizes, SDL dummy-driver window at 1x-3x); real-window checklist in `docs/OVERLAY.md` |
| Screenshots (`tools/screenshot_test.py`) | 9/9 cases on MSVC Win32 GDI and MSYS2 SDL2 builds: 127 C checks; every PNG decoded with the Python stdlib (CRC, Adler-32, size) and equal to the `video_snapshot()` BMP in 10 display modes; names, same-second collisions, read-only directory, provider stub, real `CF_DIB` on a private window station; headless boots at 640x350 and 960x540, with the F9 overlay open, in BMP format with the fallback messages, and refused inside the game folder.  `--selftest-only` is game-free and runs in hosted CI |
| Docs drift (`tools/check_docs.py`) | game-free: `docs/STATUS.md` numbers and documented versions match their sources, Markdown links resolve, guest functions named in host code are catalogued; `--selftest` negative cases pass |
| Conformance (`tools/conformance.py`, headless dosbox-automation 0.85.1) | all 5 scenarios captured via SDL-dummy REST API, recomp logs `issues=none`; scanline-aligned static chrome 99.85-99.95% (raw exact 97.59-98.33%; the aligned gate tolerates a +/-1-row Staging font/text baseline), gated at `--min-chrome` 98%; whole-frame exact ~71.4-97.9% (randomized map excluded) |
| Repo audit | `CLEAN -- nothing tracked but our own work` |
| pcrecomp CPU selftest | 217 checks, 0 failures |
| difftest16 entry slice | 146/146 (instruction, vector) pairs agree |
| Linux/WSL2 SDL2 + no-SDL2 smoke | both `SMOKE OK`, 0 misses (details below) |
| Linux/WSL2 WSLg windowed/audio | X11 + Wayland windows, real PulseAudio driver, 0 misses (details below) |
| Linux/WSL2 WSLg interactive smoke (`tools/linux_window_smoke.py`) | 8/8 scenarios pass (`flow` 12 checks, `modal_close` 4 checks, `audio`, `host` 23 checks, `save` 18 checks, `load` 9 checks, `resize` 14 checks, `qol` 7 checks): full splash/Help/File->New Planet/copy-protection/setup/simulation/Quit-Discard and WM_DELETE_WINDOW paths with XSendEvent+XTEST, screenshots, 0 misses; PulseAudio monitor capture non-silent peak 4500/RMS 4500 active, 9 tone runs in flow capture; follow-up covers host CLI/prefs/keymap/enhancement flags, Save-with-typing complete 40,987-byte `.pla` + Load resume, real X11 resize coordinate mapping/zero-delay click, keymap remap/focus-loss input release, mute-focus and guest-trace (details below) |

Smoke check details: the deterministic script sends Enter leave the splash and
clicks a bottom category tab; it asserts boot banner, mode 10h, overlay 0,
no dispatch miss / unhandled INT / port I/O / `[chkstk] FAIL` / guest
`run-time error` or `stack overflow`, and a 640x350 BMP with >= 8 colours and
nonblack pixels.  Exit code 3 is the watchdog's intentional exit; clean guest
DOS exit is code 0 (exercised by the `dos_exit_attempt` playtest scenario).

## Virtual clock

The suites that boot the game count time by guest work instead of the wall
clock (`tools/test_clock.py`, `SIMEARTH_VCLOCK_NS` in
[PERFORMANCE.md](PERFORMANCE.md#measuring)).  Every wait is skipped, so a 20 s
script takes well under a second.  Scripted events also land at the same point of
the game in every run: three full playtest runs gave 572 identical snapshots.  A
busy PC only makes a run slower.

- `SIMEARTH_WATCHDOG` follows the same clock.  Exit code 3, the message and the
  files in `work/` are unchanged.
- Guest code that stops polling stops virtual time.  A backstop ends such a run
  after 5 s of real time with `[watchdog] stuck: no poll for 5000 ms`.
- The date is fixed, so "random" planets are the same in every run.
- Pass `--real-time` to any of these suites to use the wall clock again.

Do that when changing the timer and watchdog threads, idle sleeps or host pacing:
the virtual clock skips them.  These always use the wall clock: `smoke_test.py`,
`crash_report_test.py`, `conformance.py`, Sound Modes `I` and `N` in
`audio_test.py`, and all window tests.

For a new test that boots the game, add `**test_clock.env()` to its environment
before the settings of the single run.  `test_clock.REAL_TIME` puts one run back
on the wall clock.

## The player's settings

Without `--prefs` or `SIMEARTH_PREFS` the game uses `host.ini` in the user's settings
folder.  Tests must never read or write that file: it is the player's, and a key that
only one branch knows stops every other build.  Every script that starts the game
imports `tools/test_settings.py`, which points `APPDATA` and `XDG_CONFIG_HOME` at an
empty folder under `work/test_settings/` and removes it at the end.  `playtest.py`
gives each run a folder of its own.  Starting `Lovelock.exe` by hand does not do this.

## Linux without a desktop

The headless suites, playtests included, pass on Ubuntu 24.04 with its SDL2 2.30.
In WSL, take the desktop away first.  WSLg shows Linux windows on the Windows desktop,
and programs look for its `wayland-0` socket even when `WAYLAND_DISPLAY` is not set:

```bash
unset DISPLAY WAYLAND_DISPLAY PULSE_SERVER
export XDG_RUNTIME_DIR=$(mktemp -d)
python3 tools/playtest.py --exe "$PWD/build/linux/Lovelock" --game-dir "$GAME" --jobs 4
```

`SIMEARTH_UI_DPI` and `SIMEARTH_UI_MONITORS` simulate scaling as on Windows, where
window sizes are pixels.  SDL's dummy driver cannot draw more pixels than the window
has units, so points (macOS, Wayland) are covered by `host_dpi_test.c`,
`window_size_test.c` and the test below.

### Native Wayland without a desktop

`tools/linux_wayland_test.py` opens the real game in a native Wayland window.  Sway and
Weston draw into a private Xvfb, and xdotool gives them a pointer and a keyboard, so the
input takes the real way through the compositor.  Use the program that the Linux package
built, because it has the SDL2 players get:

```bash
sudo apt install xvfb xdotool x11-utils x11-apps sway grim zenity weston libdecor-0-plugin-1-cairo
python3 tools/linux_wayland_test.py --exe "$DATA/build/Lovelock" --game-dir "$GAME"
```

It checks picture and clicks at 100, 125, 150 and 200%, resizing, F11, two monitors with
different scaling, focus, zenity's file window, closing, and libdecor's title bar.  In
WSL, first run `sudo umount /tmp/.X11-unix`: WSLg's folder is read-only, and Xvfb needs
to write there.

It cannot show what depends on a real desktop: GNOME's and KDE's own rules for windows,
a graphics driver, tearing and smoothness, touchpads, input methods, portals, icons, and
dragging a window between monitors by hand.  `docs/QOL.md` has a list to try.

## Script holds

`SIMEARTH_KEY_SCRIPT`, `SIMEARTH_MOUSE_SCRIPT`, `SIMEARTH_SNAP_SCRIPT`,
`SIMEARTH_UI_SCRIPT`, `SIMEARTH_WHEEL_SCRIPT` and `SIMEARTH_VIRTUAL_SCRIPT` run at
fixed times after start.  On a busy PC the game falls behind, and a click or a
snapshot comes too early.  Holds make the script wait for the game:

```
SIMEARTH_SCRIPT_HOLDS="4900:window:30;13400:planet;18700:paused"
```

With at least one hold set, all these scripts share a script clock:

- It stops just before a hold's time until the condition is true.  Events before
  that time have run; events at that time wait.  The log then says
  `[SCRIPT] hold planet 840ms`.
- It moves at most 20 ms per poll.  After a stall, late events still arrive one
  after another and not all in one poll.
- A hold that is still false after 40 s ends the run with exit code 4 and
  `[SCRIPT] hold planet never came true`.  The limit is above the 30 s that an
  event notice can block the game.
- The watchdog waits longer by the time the script clock lost.  If the game stops
  polling, the watchdog fires as usual and names a hold that was still waiting.
- The game's own clock keeps running during a hold.
- `SIMEARTH_SNAP_SCRIPT` pictures are taken when the game next asks for input, or
  after 200 ms, so they do not catch a window or the map's view box half drawn.

Without the variable nothing changes: scripts use wall time, and each poll costs
one extra comparison.  A bad entry stops the start with exit code 2.

| Condition | True when |
|---|---|
| `planet` | a planet is running: its date changed twice since the hold began |
| `paused` | Speed -> Pause is on and the last simulation step has finished |
| `window:N` | guest window N is in front ([GUEST_UI.md](GUEST_UI.md#window-ids)): 7 title page, 26 Help and scenario intros, 1 Map, 30 copy-protection question, 6 New Planet, 12 planet name and time scale, 23 / 24 Load / Save |
| `intro` | same as `window:11`: The Dawn of Gaia, also used by some event notices |
| `menu-open`, `menu-closed` | a menu is open, or none is |
| `sampled` | the open dashboard or map viewer page has data |
| `x>=N`, `x<=N`, `y>=N`, `y<=N` | the game's own pointer is there, for steering it with the arrow keys |

Conditions only read memory, and only when the game asks for keyboard input, so
the window in question is completely drawn.  With `SIMEARTH_TRACE=1` the log also
shows each change of the front window, with script time + time lost.

In `tools/playtest.py`, pass `run_scenario(..., holds=[(4900, "window:30")])`.
`common_boot_checks` fails unless every hold was reached and came true, and notes
each one that took a second or more.  Hold for the state the next step needs, and
keep checking the result itself: a hold shows that the script waited, not that
the picture is right.  An event notice (window 10 or 11) takes the next click, so
press Enter and hold for `window:1` first.

To test this without loading the PC, add `stall:3000` to `SIMEARTH_UI_SCRIPT`: the
main thread sleeps for 3 s.

## Covered gameplay / runtime paths

- MZ loader at segment 0 with 5,115 relocations validated; PSP/env/stack setup.
- Lifted Microsoft C CRT startup, `_chkstk`, heap/config/resource loading.
- Overlay manager/thunks and 29 overlay sections (`GR`, `GLOBE`, `MAP`, `SIM`).
- EGA mode 10h planar framebuffer, palette, GC write modes 0/1/2, set/reset,
  rotate/logic ops, bit masks, latches, CRTC, BMP snapshots.
- BIOS `INT 10h` text/cursor/font services, including `AH=11h AL=30h` font
  info using embedded IBM VGA 8x8/8x14/8x16 ROM glyphs; menu/title/status,
  Help, dialog and diagram text render legibly.
- DOS `INT 21h` file create/open/read/write/seek/close/delete/chdir/find-first/
  find-next (DTA records), memory allocation/resize, console, vectors,
  date/time, version, exit; writes/deletes stay in the process cwd and never
  touch the original game directory.
- Keyboard scripted/real input delivered as hardware INT 09h IRQs to the
  guest hook `1692:071A` (real IRET frame, PIC EOI/chain to built-in
  `F000:E009`, BDA ring/shift flags), including loop back-edge `RECOMP_TICK`
  polling via `recomp_tick` (`RECOMP_IRQ`) that also pumps `platform_ui_poll`
  during guest spin-waits; mouse callback `INT 33h AX=0Ch`, guest timer IRQ:
  PIT channel 0 divisor programming is tracked (BIOS default 18.2 Hz; sound
  drivers reprogram to divisor `0x4800` = 64.73 Hz and the in-guest `0x4800`
  carry chains to `1692:05F0` at ~18.2 Hz, restoring normal music tempo at
  `SIMEARTH_TIME_SCALE=1` and consistent 4x fast-forward at scale 4);
  PC speaker PIT ch2/port 61 init.
- Menu click-to-open/sticky dropdowns and press-drag-release selection, titlebar zoom, right-side Edit/Globe/Info,
  bottom view icons, no-game left controls (active controls redraw; the
  no-game no-op set matches DOSBox), and Windows -> Globe (animated Globe
  window opens cleanly, stays responsive, and closes back to the Terrain Map).
- New Planet flow through copy-protection auto-answer, difficulty/planet
  selection, time-scale dialog, intro, and running simulation; all 8 built-in
  scenario planets plus Experimental/Average/Hard/Easy toggles load into
  simulation with no dispatch misses or errors.
- Deeper UI/gameplay paths (2026-12-18 scenarios): Models diagrams
  (Geosphere/Atmosphere/Biosphere/Civilization plus energy investment/
  allocation row selection, NEXT cycling all four diagrams, and the model
  vertical slider spending 30 OMEGA per click or step per drag with
  OCR-verified readout 5000 -> 4970 -> 4940 -> 4910 -> 4880 -> 4730 after a
  5-step thumb drag, row/bar clicks changing only highlight with no energy
  change, insufficient-energy budget modal on a Technology-timescale world,
  and regeneration after unpausing with OCR'd title clock years), Windows-menu
  Gaia/Report/Tutorial/Glossary/History including all 15 History graph
  categories, Graphs Biomes/Life-Forms/Technology, Options toggle arrows (29
  dark-blue arrow pixels -> 0 after the static-chrome fill fix) + Compress
  Edit Screen + cwd `simearth.win` save, Speed Relative/Absolute Date and
  Slow/Moderate/Fast/Ultra-Fast/Pause progression (with OCR'd title-clock years), and rendered Speed menu row
  order assertion (Ultra Fast, Fast, Moderate, Slow, Pause fastest-first),
  all terrain and direct disaster palette entries plus Earthquake direction
  submenu, Save As directory-collision and read-only target error modals,
  Snapshot directory-collision skip to `snap2.pcx`, deep auto-numbering
  through `snap6.pcx`, wide numbering to unpadded `snap10.pcx` with nine
  sentinels intact, bound numbering to `snap98.pcx` with 97 sentinels intact
  and read-only-target retry to `snap2.pcx`, climate/data-layer combination and
  exact round-trip toggles (including Earth Modern Life/Cities/Events/Biomes/
  Oceans/Heat data maps and Technology Report Population OCR `385 million`
  stable while paused), all 8 terrain palette brushes and repeat multi-strokes
  on the Edit canvas with per-stroke OMEGA cost OCR and paused stability,
  Civilized-timescale Stone/Bronze/Iron Age city plus Biome Factory and Mammal
  placement rows, Geologic-timescale rejection banner, and a 42 s unpaused
  simulation run that dismisses evolution notice modals with Enter and
  verifies post-dismissal progression with 0 misses/errors.
- Save Planet writes complete `test.pla` (40,987 bytes); Load Planet lists,
  opens and resumes the saved simulation; File -> Quit exits cleanly with
  DOS code 0.
- Copy-protection auto-answer verified both on the supplied pre-patched EXE
  and on a temporary copy with the original reject-wrong-answer branch
  restored, showing an empty Continue still proceeds via the embedded public
  Appendix C fact table.

## Error / configuration edge-case tests (2026-12-18)

Command:

```powershell
py -3.14 tools\error_config_test.py
py -3.14 tools\error_config_test.py --only readonly --verbose
py -3.14 tools\error_config_test.py --only config/bad_sound_X
```

`tools/error_config_test.py` creates its own copies under
`work/error_config_tests/<case>/game/` and runs headlessly with cwd in a
separate writable `run/` directory (snapshots/logs stay under `run/work/`).
Each case has a watchdog/timeout; it asserts the expected exit status and
guest error text, zero dispatch misses / unhandled INTs or ports / stack
errors, and hashes every file in the temp game dir before/after.  It also
hashes the original source game directory before/after the whole suite and
fails if anything changed.  `--only` filters by section or case substring
(`config`, `resource`, `readonly`, `delete`).

### SIMEARTH.CFG behaviour

The guest parser itself produces these messages/exit codes for missing or
malformed keys (the lifted code was not rewritten); the host now propagates
the DOS exit code to the process status (`main.c` returns
`g_sim_exit_code & 0xFF`), so config errors exit 1.

The lifted guest config reader (`fn_03BD3` -> `fn_03BA9`/`fn_03B33`) parses
six whitespace-delimited tokens plus three single characters and copies each
token into a fixed 30-byte stack buffer.  A token longer than 29 bytes
overflows its caller's locals and can spin in a text-mode loop until
watchdog.  Host pre-validation (`config_file_valid()` in `runtime16.c`, run
inside `sim_validate_resources()` before platform/boot setup) now rejects any
config with a whitespace-delimited token over 29 bytes or a file over 65,536
bytes with a clear `[CFG] ERROR:` message and exit 1, without booting the
guest or logging dispatch misses.  Missing/empty/other malformed configs are
still handed to the guest parser so its own messages are preserved.

| CFG input | Observed result |
|---|---|
| Missing `SIMEARTH.CFG` | `SimEarth configuration file missing`, DOS exit 1, no misses/hang |
| Valid E/I with CRLF, LF, CR-only, tabs, trailing/leading spaces, blank lines, lowercase keys, lowercase sound letter | boots EGA mode 10h, watchdog exit 3, 0 misses/ports, 13-colour 640x350 snapshot |
| Zero-byte file; truncated `Display Mode:`; missing display line; empty letter; bad display literal `C`/`L`/`Z`/digit | `Bad 'Display Mode' in configuration file`, DOS exit 1 |
| Missing/truncated sound line or key; empty/bad sound literal `X`/`Z`/digit | `Bad sound mode in configuration file`, DOS exit 1 |
| Two spaces after `Display Mode:`; no space after colon; unknown leading key line | guest rejects with `Bad 'Display Mode'` (matches the 1990 parser's strict field format) |
| Valid sound letters this build accepts: `I`/`i` (internal speaker), `N` (none), `A`/`B` (AdLib/OPL2), `C` (SB/Covox AY PSG), `T` (Tandy/SN76489) | all boot cleanly, 0 misses/unhandled ports; `I` drives PIT ch2/port 61, `A/B` 388/389 OPL2, `C` 220 AY, `T` C0/C1 SN76489; all synth engines produce non-silent output in offline checks (`audio_test.py`) |
| Short trailing extra key line (`Extra: junk`) | ignored by the guest's sixth-token parse and boots normally (host validation allows tokens <=29 bytes) |
| Trailing token 30+ bytes (line 3, no newline, first token, long letter run) or a >65,536-byte config | host `[CFG] ERROR: ... has an overlong token ...` / `... is too large`, exit 1 before guest boot, 0 misses/ports/watchdog, game dir unchanged |

### Resource and command-line edge cases

Pre-boot validation in `sim_validate_resources()` (`runtime16.c`, called by
`main.c` after MZ load, before the window/guest entry) now fails fast with a
clear `[OVL] ERROR:` / `[RES] ERROR:` message and exit 1 for missing or
truncated required files instead of booting into zero code or a hang:

- Overlay files are checked against the descriptor table's declared section
  extents (final sections may be up to 15 bytes short of the declared
  paragraph and are zero-padded; originals are short by 2, 9 and 10 bytes).
  Missing/zero-byte/truncated `GR.OVL`, `GLOBE.OVL`, `MAP.OVL` or `SIM.OVL`
  all exit cleanly with no dispatch misses; `overlay_load()` also aborts via
  `sim_terminate(1)` if an overlay becomes unavailable later.
- `SHARED.DAT`/`SHARED.NDX` must exist, be non-empty, have an NDX of
  28 + 8*N bytes, and `SHARED.NDX` record offsets must fit in the DAT.
  `HCEGAIA.DAT`/`HCEGAIA.NDX` are validated the same way when the config
  selects the default E/V resource set (fundamental flag<=7 record offsets are
  bounds-checked because HCEGAIA.NDX also has high-type offsets past the DAT
  in a valid install).  Missing/zero-byte/truncated copies exit 1 with no
  misses/hang.  Alternate-display-mode resource handling is unchanged
  (`mode_test.py` still exercises the documented placeholder/abort paths).
- Missing/truncated `SIMEARTH.WIN` is optional: the guest logs an open fail
  for `simearth.win` and boots normally inside mode 10h with 0 misses/ports.
- Missing `SIMEARTH.EXE` (or nonexistent `--game-dir`) logs `cannot open ...`
  and exits 1; non-MZ/truncated/zero-byte EXE exits 1 (`not an MZ file` /
  `bad MZ header`).  Empty `--game-dir ""`, missing option values
  (`--game-dir`, `--exe`) and overlong paths exit 2 with a CLI message instead
  of reading past the path buffer; a trailing slash in `--game-dir` works.
- File write/delete isolation was hardened: writable `open_game_file()`
  rejects path traversal/absolute/drive-qualified paths by reducing to the
  cwd basename, and DOS delete (`INT 21h AH=41h`) only removes that cwd
  basename, never the game directory.  DOS `open` (`AH=3Dh`) write-intent
  requests no longer fall back to the game directory: the read-only fallback
  for the guest's `O_RDWR` resource opens applies only to plain relative
  resource names, while `O_WRONLY` opens (e.g. the CRT `O_CREAT|O_EXCL`
  snapshot-name probe) stay strictly cwd-relative.  `[DOS] delete` is now
  traced with the guest name, cwd basename and result.
- Read-only game directory save test (chmod read-only files/dir on non-Windows,
  read-only file attributes on Windows; separate writable cwd): scripted
  New Planet -> Save Planet completes with 0 misses/errors and writes complete
  `test.pla` = 40,987 bytes in cwd only; every game-dir file hash is unchanged,
  no `test.pla` appears in the game dir, and the original source install hash
  is unchanged.
- Guest-initiated delete isolation test (`delete/delete_isolation`): temp
  game copy with a read-only `snap1.pcx` sentinel plus cwd `snap1a.pcx`
  sentinel, no-game scripted File -> Snapshot one-file.  The guest's
  `O_CREAT|O_EXCL` probe creates cwd `snap1.pcx`, sees `snap1a.pcx`, deletes
  cwd `snap1.pcx` via `INT 21h AH=41h` (logged `[DOS] delete 'snap1.pcx' (cwd
  'snap1.pcx') -> ok`) and retries, writing complete `snap2.pcx` (127,904
  bytes); cwd `snap1a.pcx` and the read-only game-dir `snap1.pcx` sentinel stay
  byte-identical, no `snap2.pcx` appears in the game dir, and all game-dir
  hashes are unchanged.

### Fixes and lift updates from this pass

- `main.c`: empty/truncated path guards, missing `--game-dir`/`--exe` argument
  errors, pre-boot resource validation call, and host process exit code
  propagates the guest DOS exit code.  `tools/mode_test.py` and
  `docs/VIDEO.md` updated for invalid display letters now returning 1 instead
  of 0.
- `runtime16.c`: overlay file cache/validation with single error per unique
  file and abort-on-load-error; SHARED/HCEGAIA data/index structural checks;
  host config token/size pre-validation (`[CFG] ERROR`); cwd-only writable
  path, write-intent open and delete handling; traced `[DOS] delete`;
  stubbed hardware probe ports for accepted Sound Modes A/B/C/T (AdLib
  388/389, SB/Covox 220-22F, Tandy PSG C0/C1) so those configs boot without
  `[PORT]` noise.
- `tools/error_config_test.py`: added 6 host `[CFG]` rejection cases, the
  short trailing-key boot case, and the guest-initiated delete isolation case
  (74 cases total).
- `tools/playtest.py`: added `save_as_edges` (Cancel after typing; existing
  `alt.pla` OVERWRITE No keeps sentinel; Yes replaces with complete 40,987-byte
  save then Saved correctly/Continue returns to simulation) and
  `snapshot_edges` (Cancel leaves existing sentinel byte-identical and creates
  nothing; existing `snap1.pcx` auto-numbers to `snap2.pcx`; cwd `snap1a.pcx`
  collision triggers guest delete of cwd `snap1.pcx` and writes `snap2.pcx`;
  deep numbering with `snap1`..`snap5` present writes complete `snap6.pcx`;
  later widened to 7 parallel subruns covering `snap1`..`snap9` -> unpadded
  complete `snap10.pcx`, `snap1`..`snap97` -> complete `snap98.pcx`, and a
  read-only `snap1.pcx` sentinel skipped with `create snap1.pcx -> fail` to
  complete `snap2.pcx` while preserving bytes/read-only attribute; manual
  probing of the reference numeric limit found 98 existing sentinels create a
  0-byte `snap99.pcx` without writer output and 99 existing sentinels create
  nothing, documented in PLAYTEST); plus `int09_async` (guest INT 09h hook
  delivery from loop back-edges with `SIMEARTH_TICK_BUDGET=1`), then
  `model_views`, `window_views`, `history_graph`, `graph_views`,
  `options_toggles`, `speed_dates` (with calibrated 9-row title-clock OCR year
  progression/pause assertions), `tool_palettes`, `write_error_paths`
  (directory collision, read-only target error modal, snapshot collision skip)
  and `long_simulation` (post-evolution modal dismissal with periodic Enter,
  42 s post-dismissal checkpoints and title-clock OCR progression), plus
  `energy_controls` (row/bar highlight-only probes, slider click/drag waste
  and NEXT/close OCR, insufficient-energy rejection in `map_paint` budget
  subrun, running title-year regeneration), `climate_layers` (random
  climate/data toggles, Earth Modern data maps and Technology Report
  Population OCR `385 million` stable paused), `map_paint` (5 parallel
  subruns: all 8 terrain brushes + repeat Swamp multi-strokes + Edit-layout
  readout no-op, Civilized-timescale Stone/Bronze/Iron Age + Biome Factory +
  Mammal placements, Geologic rejection banner, Technology insufficient-energy
  modal, through the tail-jump trampoline), `air_sample` (Graphs -> Air
  Sample paused/no-game open/stable/close) and `uncapped_long_run` (90 s
  Uncapped random-world run past 5 billion simulated years asserting no
  R6000/R6001, `[STACK]` main-stack headroom >= 256 after the host iterative
  override of recursive `ovl27_2FE6E`, no dispatch misses and clean watchdog
  exit); 34 scenarios total.  `playtest.py`
  also got OCR helpers (`read_title_year`, `read_status_population`,
  `NINE_ROW_DIGIT_GLYPHS`), read-only-safe `remove_tree` cleanup (Windows) and
  dark-blue arrow pixel counting for the checks after the static-chrome menu
  fill fix.
- `analysis/lift_misses.txt`: promoted valid resident entries `23388`/`234D0`
  (Sound Mode C/T), `26212` (resident `2444:1DD2` helper reached by Save As
  OVERWRITE No), Globe closure/tail seeds `2812B`/`27DA7`/`0E086`, `03F10`
  (resident `03D4:01D0` simulation helper reached during longer Relative
  Date/Slow/Moderate/Fast ticks) and `238F4` (resident `237D:0124` disaster
  palette/Plague path; resolved `far_237D_0124`).  Lift total is now 1,564
  functions = 1,254 resident + 310 overlay, 0 lift errors, 3 unresolved
  dynamic far stubs.

### Tail-jump trampoline and map/Air Sample regressions (2026-12-18)

- **Root cause found for map/edit `0xC00000FD`:** the game's map/edit UI is a
  mutually tail-jumping loop (`ovl26_2EA5A` <-> `ovl26_2F12B`).  Lifted C
  emitted guest `jmp` targets as `target(cpu); return;` and relied on C
  sibling-call optimization; MSVC optimized one direction to `jmp` but left a
  mid-function tail jump in the other as `call` + epilogue, so host C stack
  grew ~120 bytes per loop iteration until Windows stack overflow, with guest
  SP unchanged and 0 dispatch misses.
- **Fix:** `tools/lift_simearth.py` (`SmcLifter`) now emits known tail jumps as
  `recomp_tail_set(cpu, fn); return;`, indirect/dynamic tail jumps as
  `recomp_tail_set_dispatch(cpu, seg, off); return;`, and drains after direct
  lifted calls with `recomp_tail_drain(cpu)`.  `src/recomp/cpu.h` carries
  pending tail state; `runtime16.c` implements `recomp_run_tail` (flat loop
  over direct/dynamic targets), drains after mouse/IRQ/software-INT guest
  dispatch, and `main.c` drains after `fn_2A0EF`; generated
  `dispatch_near`/`dispatch_far` drain after dispatch.  No pcrecomp edits were
  needed; lift counts unchanged (1,564 = 1,254 resident + 310 overlay, 21
  chunks, 0 lift errors, 3 unresolved far stubs).
- **Air Sample verification:** reproduced/traced `Graphs -> Air Sample` on the
  current lift; no dispatch misses or stack overflow remain (the shared UI
  loop is now flat as well).  No new `analysis/lift_misses.txt` seed was
  required.  `air_sample` regression covers paused-world and no-game open,
  stable render, and title-bar close.
- **Regressions/results:** `tools/test_lift_tables.py` checks tail-jump
  rewriting (`ok: tail jumps use trampoline and direct calls drain it`);
  `tools/runtime_selftest.c` adds direct mutual-tail and dynamic-dispatch
  trampoline checks (suite total is now 759 checks after the later
  `audio.pcm` and stack-thunk checks); `tools/playtest.py --only
  map_paint, air_sample --jobs 8` passes (map_paint has since grown to five
  parallel subruns covering all terrain/civ palette rows, multi-strokes,
  timescale/energy rejections and per-stroke energy OCR; Air Sample open
  ~35k-38k, stable 0, closed-vs-base ~182 px; 0 misses/errors); full
  `py -3.14 tools/playtest.py --jobs 8` passed this intermediate 30/30 run in
  90.7 s (current suite is 34/34 in ~100 s);
  `smoke_test.py SMOKE OK`, `check_symbols.py OK`, and `test_lift_tables.py`
  pass.  Also corrected `options_toggles` arrow counting to count the
  dark-blue arrow glyph on the bright-cyan Options fill (matches static-chrome
  palette).

### Known limitations (error/config area)

- Sound Modes A/B/C/T use deterministic OPL2/AY8930/SN76489 synthesis in
  `audio.c` with log-domain OPL2 envelopes/KSR/KSL/EG-type and read-driven
  timers, banked AY8930 expanded mode/duty/envelopes/LFSR noise, and
  SN76489 LFSR/volume/noise rate models; remaining approximations (rhythm
  mode, AY noise masks/IO, exact DAC/analog response, wall-clock timers) are
  listed in `docs/AUDIO.md`.  Mode I PC speaker and Mode N silent behavior
  are preserved.  Real-hardware/DOSBox audio comparison and interactive
  listening are still follow-up work.
- The guest config parser is strict about the two-line field format; only
  single whitespace separators/tabs and documented accepted letters are
  honored.  Host validation only rejects overlong tokens (>29 bytes) and
  oversized files (>65,536 bytes); other malformed short configs are still
  diagnosed by the guest with its DOS messages and exit 1.
- `save_as_edges`/`snapshot_edges`/`write_error_paths` cover Cancel,
  OVERWRITE No/Yes, directory-collision and read-only-target error dialogs,
  auto-number/collision delete, deep numbering through `snap6`, wide numbering
  through `snap10`, upper usable bound `snap98`, and read-only snapshot target
  skip to `snap2`, but Save As disk-full/arbitrary permission failures and
  torn-mid-write files are not scripted (no clean host failure hook was added).
  Manual probes of the reference pickup loop show 98 existing snapshots create
  a 0-byte `snap99.pcx` without writer output and 99 existing snapshots create
  nothing, so no 100+ snapshot filename is attempted; 100+ wrap is therefore
  documented rather than scenario-asserted.  Shifted/layout text and host-remap
  helpers plus real-window US Shift+1/Shift+A/remap checks are covered
  elsewhere, while shifted/non-US typing inside the save dialog and physical
  non-US hardware remain unscripted.
- Quantitative simulation outcomes remain partly unasserted: title-clock year
  progression (Relative/Absolute, Slow/Moderate/Fast/Ultra Fast/Pause, long-run modal
  freeze), energy readout OCR (terrain/city/device/life costs, slider click/
  drag steps, regeneration), and Technology Report paused Population OCR are
  now checked, but detailed climate/biology/civilization value evolution
  (temperature/rainfall, species counts, growing city/population/technology
  trajectories) is not asserted.  Map/edit brush coverage exercises all 8
  terrain palette rows, repeat multi-strokes, Civilized Stone/Bronze/Iron Age
  plus Biome Factory/Mammal placements, and timescale/energy rejections with
  paused canvas stability; long-term simulation effects of painted edits and
  the direct non-palette tool icons are not deeply asserted, and no undo/erase
  toolbar exists in the Edit UI.

## Runtime unit selftests (2026-12-18)

Command (Windows MSVC and MSYS2 gcc both supported; auto picks gcc if found,
else MSVC; `--compiler msvc` / `--compiler gcc` select explicitly):

```powershell
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\run_runtime_selftest.py --compiler msvc --verbose
py -3.14 tools\run_runtime_selftest.py --compiler gcc
```

`tools/run_runtime_selftest.py` compiles `tools/runtime_selftest.c` with
`src/recomp/runtime16.c`, `src/recomp/video.c` and
`src/recomp/enhancements.c` (defines
`RECOMP_MEM_HOOK`, `RECOMP_TRACE`, `SIMEARTH_SELFTEST`) into
`work/runtime_selftest/build/` and runs it from a fresh
`work/runtime_selftest/run/` cwd against a synthetic game directory at
`work/runtime_selftest/game/`.  The runner first emits symbol metadata from
the tracked catalog via `tools/symbol_metadata.py` into the build sandbox and
compiles it with the runtime, so it remains game-free while exercising the
same generated `recomp_symbols.h/.c` types/API.  No lifted game code or
original SimEarth files are needed; the runner verifies the synthetic game
fixtures are byte-identical afterward.  Small test-only timing hooks (`runtime_test_set_ms`,
`runtime_test_reset_timing`) exist in `runtime16.c`/`runtime16.h` only under
`SIMEARTH_SELFTEST`; production builds use the OS clock.  The pure window
geometry helpers (`src/recomp/ui_geometry.h`) and host-key/Unicode-CP437/remap
helpers (`src/recomp/keymap.h`) are shared with `main.c` and tested directly
without SDL2/Win32 headers.

The checks cover:

- **Low memory / loader:** synthetic minimal MZ load, PSP/env layout, ROM font
  copies at `C0000`/`C1000`/`C2000`, virtual `0x000..0x4FF` bounds, default
  `F000:E0xx` IVT, BDA keyboard ring init, and `runtime_set_bda_ticks()`
  little-endian dword updates through both `lowmem_read8` and the guest
  memory hook.
- **DOS INT 21h:** version/default drive/break/PSP/DTA/current-directory,
  attrs/device-info, date/time ranges, `48h`/`49h`/`4Ah` allocation math and
  failure, `25h`/`35h` vector get/set sharing bytes with direct IVT accesses,
  and unknown-AH fallback.
- **Interrupts / vectors:** built-in `runtime_dispatch_builtin` handling and
  frame consumption (`INT 08/21/24/03/unknown`, non-built-in returns 0),
  dynamic stack `int 10h; retf` (`CD 10 CB`) thunk execution/frame consumption,
  software guest-vector frames with IF cleared and `sim_int_calls` accounting,
  `INT 09` hardware IRQ make/break delivery with shift/lock flags and BDA ring
  insertion, guest `INT 09` hook dispatch + chain to `F000:E009`, INT 16h
  peek/pop/status, INT 21h console status/input, and INT 24h/03 behavior.
- **DOS file table / cwd isolation:** create/open/read/write/seek/close,
  relative/absolute/negative seek positions (including `AL=1`/`AL=2` negative
  offsets; fix sign-extends the DOS 32-bit offset for hosts with 64-bit
  `long`), EOF reads, unbuffered writes visible before close, 35-handle
  limit (`AX=4`) and reuse, invalid-handle seek (`AX=6`), cwd-first read
  fallback to the game directory, drive-qualified read resolution,
  write-intent opens staying cwd-only (modes 1/2), traversal/drive/absolute
  writes reduced to cwd basename, cwd-only delete isolation, wildcard
  find-first/next DTA name/size/sort/exhaustion, and `INT 21h AH=4Ch`
  terminating through `sim_terminate` with code + close-all + complete tail.
- **Crash report/actions (game-free):** report formatting metadata/sanitization/
  truncation, GitHub issue URL encoding/title/body/truncation, injected Copy
  and Open GitHub callbacks (no auto-submit), `handle_fatal` report file write
  and recursion guard, and `SIMEARTH_CRASH_TEST` selector parsing.
- **Mouse / geometry:** `INT 33h` reset/range mapping/clamping, `AX=0Bh`
  motion deltas, left/right press/release counters (`AX=05/06`), `AX=0Ch`
  user callback dispatch payload/masks via `recomp_enter`, and
  `ui_geometry.h` native 2x/1x client-size fitting plus window-resize pixel
  mapping (edges, centre, degenerate sizes).
- **Help mouse wheel:** pending host wheel requests drain at the INT 16h
  keyboard-poll safe boundary and invoke guest `fn_1ED68` (`1ECC:00A8`) with
  the scrollbar handle/line/redraw arguments on the guest stack while
  restoring all interrupted CPU registers; checks open Help 3-line scrolling
  and max-line clamping, outside/covered/top/bottom/short-text and non-Help
  no-ops, title-string fallback for a non-26 window, and draining multiple
  queued wheel events.
- **Mouse wheel in other windows:** Tutorial, Load and Save scroll; window 11,
  unlisted windows, unclickable scrollbars, overlapped windows, open menus and
  modal windows do not; the Edit map posts command `42` once per scale change,
  never while an event waits or a button is held; the off switch covers Help too.
- **Live window dragging:** `fn_1D564` entry captures the window and restores
  the guest stack and window order; replaced `fn_1C858` draws move the whole
  window image and restore the backdrop pixel-exactly, including past the
  screen edges; presentation is held until `fn_1D950` and never beyond
  500 ms; zero-distance drops hold nothing; resizing keeps the outline.
- **Keymap helpers (`keymap.h`):** SDL USB-HID usages -> PC set-1 scans
  (letters/digits/OEM keys/arrows/F1-F10/modifier left/right), composed guest
  AX words for shifted and non-US examples (US Shift+1 `02:21`/`!`, Shift+A
  `1E:41`/`A`, AZERTY physical A -> `1E:71`/`q`, QWERTZ physical Y/Z ->
  `15:7A`/`2C:79`), UTF-8/Unicode -> CP437 mapping (`é` `82`, `É` `90`, `ü`
  `81`, `ß` `E1`, `ñ` `A4`, `Ç` `80`, curly quote fold, `€`/unknown `?`,
  combining mark ignored, controls passed), remap syntax (`A`/`F1`/`9`
  names, `0xNN`/two-digit scans, `SSAA`, `SS:AA`, bare scan, duplicate last
  wins, comments/blank lines), UTF-8 BOM + CRLF file loading, missing-file
  error, and line-numbered diagnostics for bad host keys/guest words/scans/
  missing `=`/junk.
- **Video / INT 10h runtime integration:** mode set BDA mode/columns, mode
  query, EGA info, display combo, `AH=11h AL=30h` font pointers/heights/rows
  for modes 03/0D/10/12, runtime port routing into planar GC/map-mask memory
  hook pixels, XYZ retrace toggle, Hercules `3Bx` ports, and a 24-bit 640x350
  BMP snapshot header/pixel check.  Virtual UI canvas checks cover the DGROUP
  geometry globals, the line table and rows past it, the clip and click regions,
  INT 33h limits, the deferred repaint, centered dialogs and fallback to native
  for invalid sizes.  Planar register modes/ops remain covered
  by `tools/run_video_selftest.py` (233 checks).
- **Timer / PIT:** `vga_ticks` 18.2 Hz conversion with `SIMEARTH_TIME_SCALE`
  values `0/-5/abc/1/4/32/999` (clamped 1..32), 54/55 ms tick boundary,
  `INT 1Ah` CX:DX split including high word, guest INT 08h catch-up capped at
  `4*scale` ticks (16 at scale 4, 4 at scale 1) with CPU state/frame restore,
  built-in `F000:E008` no-op, and PIT ch2/port 61 gate/divisor/frequency
  updates plus PIT ch0 latched readback.
- **Generated symbols / copy-protection:** generated `SIMEARTH_SYM_*` values
  for MZ entry/overlay descriptors/copy-protection match the established
  literals; metadata lookup by linear, seg:off, overlay index, id and module
  name works; copy-protection autofill still fills only for caller segment
  `0x1676` + lifted name `fn_261CC` (via the generated constants), and not for
  a wrong caller segment or lifted function name.
- **Opt-in enhancement layer:** see the dedicated section below (117 added
  checks for default-off inertness, typed boundary hooks, generated-metadata
  guest observe/override, mute-focus and guest-trace).
- **Tail-jump trampoline:** direct mutual tail jumps (`recomp_tail_set` +
  `recomp_tail_drain`) alternate flat for a bounded chain with the pending
  state cleared, and a dynamic `recomp_tail_set_dispatch(seg, off)` target
  drains through `recomp_dispatch` with the expected seg:off.

Limits: this suite exercises runtime helpers against platform stubs and a
fake clock, not the lifted game, real DOSBox, SDL2/Win32 event loops or
physical audio/input hardware; real window input/resizing and display modes
remain covered by `real_window_smoke.py`, `mode_window_smoke.py`,
`linux_window_smoke.py` and `mode_test.py`.  The 4x/32x tick test fails if
`SIMEARTH_TIME_SCALE` parsing regresses; it does not measure wall-clock drift
on real hardware.

## Automatic save backups (QOL host feature, 2026-12-18)

The host backs up an existing `.pla` (extension matched case-insensitively)
once, just before a completed save replaces it.  Answering No to `OVERWRITE`, or
a save that fails while writing, makes no backup.  It copies the prior bytes to `work/backups/<stem>_<YYYYMMDD-HHMMSS-mmm>-<seq>.pla` (dirs
created on demand, collision suffix, never overwriting an older backup) and
logs `[DOS] backup '<src>' -> '<dest>' (<n> bytes)`.  Read-only opens
(Load/read-only), missing targets, non-overwriting creates and game-dir files
are not backed up.  The guest-visible cwd file/DOS return values and the
original game dir are untouched; backup read/write failure logs a
`[DOS] backup warning: ...; guest save continues` and never blocks the save.
`SIMEARTH_SAVE_BACKUPS=0` (also `false`/`no`/`off`) disables backups;
`SIMEARTH_BACKUP_DIR=<path>` overrides the destination; a folder inside the
original game folder is refused.  A backup is written under a temporary name and
renamed when complete.  `tools/host_tests/save_paths_test.c` covers failed and
interrupted backups, links, long and non-ASCII names.  Backups live only
under `work/` by default and are gitignored.

Test command: `py -3.14 tools\save_backup_test.py` (self-contained,
parallel-safe under `work/save_backup_tests/`, runs fresh Save Planet, Save
As OVERWRITE Yes over a sentinel `.pla`, Load/read-only, disabled, override,
and unwritable-backup-dir cases against an isolated game-dir copy while
hashing the original game dir before/after).  Each scripted case retries once
only if host contention skipped a timed mouse event in the headless script.


## Builds / portability

- **MSVC Release** (`scripts\build.ps1 -Release`) and CMake Visual Studio
  generator: pass.
- **MSYS2 gcc + Ninja + SDL2** (`build/sdl`): compiles and passes headless
  smoke (`SMOKE OK`, 640x350, 13 colours, 0 misses); 2 s windowed run via
  watchdog has 0 misses.
- **Linux/WSL2 Ubuntu 24.04.5** using generated sources from the Windows side:
  both SDL2 and `-DSIMEARTH_USE_SDL2=OFF` builds compile and pass
  `tools/smoke_test.py` (0 misses, 13 colours).  Windowed SDL2 runs were also
  exercised on the live WSLg desktop (X11 and Wayland drivers) with real
  PulseAudio (`RDP Sink`) and with SDL dummy drivers; see "Linux/WSL2 WSLg
  windowed and audio validation" below.  Physical Linux desktop/audio
  hardware and macOS remain untested.
- **ARM64 Linux:** the `linux-arm64-cross` preset builds with Zig and passes
  headless tests under QEMU; see [ARM64.md](ARM64.md).
- **macOS:** the `macos` preset builds `Lovelock.app`; hosted CI covers only the
  game-free parts.  Mac owners can run the checks in [MACOS.md](MACOS.md).
- **Windows interactive window:** SDL2, or Win32 GDI on request (`-Gdi`); headless
  BMP/scripted-input mode remains for tests.

## Windows -> Globe freeze fix (2026-12-18)

Opening Windows -> Globe froze because the lifted path dispatched to code
blocks missing from the lift/dispatch tables: GLOBE.OVL loaded and called the
MBF conversion helper `0E086` (far call `0E08:0006`) and callbacks `2812B` /
`27DA7` (near `call dx` with offsets `3CEB` / `3967`), and `0E086`'s embedded
jump table reached arm `0E1B5`.  The repeated misses (and guest `pow: `
stderr writes) left the Globe loop spinning without drawing or processing
input.  `tools/lift_simearth.py` now promotes relative conditional/loop/jump
tail targets outside a function's linear slice and jump-table switch arms
outside `valid_addrs` to forced entries; `2812B`, `27DA7` and `0E086` are
tracked in `analysis/lift_misses.txt`.  At that point re-lift gave 1,551
functions (intermediate count; current `analysis/lift_report.txt` reports
1,566 = 1,255 resident + 311 overlay, 21 chunks, 0 errors, 2 unresolved far
stubs) and the Globe path logs 0 misses.  Regression:
`tools/playtest.py --only window_globe` (uses the new `window_globe` scenario)
and `tools/real_window_smoke.py --only globe` (real mouse/OS window).

## Globe scroll stack overflow fix (2026-12-21, issue #2)

Rapidly dragging inside the open Globe window ended in guest
`run-time error R6000 - stack overflow` / `R6001 - null pointer assignment`,
DOS exit code 255 and cascading dispatch misses.  The first miss was
`ovl5 2C8A:0000` (linear `2C8A0`): `ovl05_2C6A9` falls through to the
unlifted `lcall 1692:01E8; dec byte ss:[7FCC]; pop bp; retf` tail when
`ss:853F == 0`.  Missing dispatch skipped that `pop bp; retf` epilogue, left
BP/SP corrupted, and the guest later collapsed its stack (final SP ~5353) and
hit `_chkstk` in `fn_05845`.  The later misses (`004F/005F:0E08`, `6E75:5220`,
`6668:8677`) were garbage targets read after the stack corruption, not lift
seeds.  Promoted only `5 2C8A0` in `analysis/lift_misses.txt` (`ovl05` entries
5 -> 6, overlay functions 310 -> 311, total 1,564 -> 1,565); relift promotes
`2C8A0..2C8AC` and the rapid-drag path now reports 0 misses, no R6000/R6001 and
clean watchdog shutdown.  Regression: `tools/playtest.py --only globe_scroll`
(new `globe_scroll` scenario; 34-scenario suite).

## Real interactive Windows window validation (2026-12-18)

`tools/real_window_smoke.py` drives a visible interactive window with real OS
input (no `SIMEARTH_KEY_SCRIPT` / `SIMEARTH_MOUSE_SCRIPT`): `keybd_event` /
`SendInput` keyboard events after `conformance.focus_window`, real mouse clicks
and press-drag-release gestures, real OS close-button clicks and posted
`WM_CLOSE`, window resizes with clicks remapped to each new client size, and
desktop `BitBlt` screen captures of the window client to verify that the
presented frame actually changes.  Every dialog/menu state is also probed with
`SendMessageTimeout` (`WM_NULL`) so a wedged modal loop fails immediately.

```powershell
# Win32 GDI (MSVC Release) build
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\real_window_smoke.py

# MSYS2 SDL2 build (script prepends C:\msys64\ucrt64\bin to the child PATH)
cmake -S . -B build/sdl -G Ninja -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/sdl
py -3.14 tools\real_window_smoke.py --exe build\sdl\Lovelock.exe

# Optional subset / verbose capture statistics
py -3.14 tools\real_window_smoke.py --only save,resize --verbose
```

The script exits 2 with a clear `SKIP:` message when the executable is missing,
when not running on Windows, or when the process window station/desktop is not
interactive (e.g. a service session).  It fails (exit 1) if an interactive
desktop exists but the window cannot be shown/focused or the app misbehaves.
The harness makes itself DPI-aware so physical desktop `BitBlt` pixels match
`GetClientRect`/`ClientToScreen`/`SetCursorPos` coordinates on scaled displays.
The app windows are now DPI-aware too (`SetProcessDPIAware()` in both Win32 and
SDL UI init paths, added with the interactive alternate-mode work), so their
client sizes are exact physical pixels and the frame is no longer bilinear-
stretched by Windows on this 150% host.  Re-running both builds after that
change still passed 4/4 scenarios in ~22 s each at that intermediate point
(initial client 1280x700 and 11/19/3 probes; the earlier table below records
the pre-DPI-aware run's client 1920x1050 and timing; the capture/content
checks are otherwise the same, and the current suite is 5/5 including `globe`
at default `--time-scale 4`).

Host: Windows, primary display 3840x2160 at 150% scaling (2560x1440 logical,
96-DPI-virtualized for the DPI-unaware app).  The original pass verified
identical behavior on Win32 GDI and MSYS2 gcc SDL2 windows; the added `globe`
scenario was verified on the Win32 GDI (MSVC Release) build.

| Scenario | Result (both Win32 GDI and SDL2) |
|---|---|
| `save` | 30 responsiveness probes; real Enter x2 dismissed splash -> Help -> main (screen-capture diffs 33k / 40k sampled pixels); real File-header drag -> New Planet; Continue auto-answer; Easy/Random/Geologic/Begin/intro clicks each changed the presented frame (diffs 265 / 52k / 125 / 55k / 68k); simulation advanced (diff 54k); File -> Save dialog, real typed `test` (diff 196, lowercase `[IRQ09]` make events for `t/e/s/t`), complete 40,987-byte `test.pla`; "Saved correctly" modal -> Continue (diff 43k / 31k); File -> Quit opened the unsaved-changes `Save Changes` modal -> Discard (diff 31k) -> clean guest exit code 0; ~18 s |
| `load` | 11 probes; real keyboard/File -> Load drag -> Continue -> saved row -> Load opened `TEST.pla`, screen changed from file list to loaded planet and advanced (diffs 71k / 25k); posted `WM_CLOSE` exited cleanly code 0; ~8.5 s |
| `resize` | 19 probes; initial client 1920x1050; resized to ~480x263, 960x525 and 520x285 while capturing the resized client; real File -> New Planet drag mapped correctly at 480 width; a zero-delay (`hold=0`) Continue click mapped at 960x525 width hit copy-protection (diff 17.5k, regression for the edge-queue fix); setup clicks mapped at 520 width through running simulation (diffs 28 / 4.3k / 12 / 4.1k / 5.0k); real OS title-bar close button click exited cleanly code 0; ~11 s |
| `modal_close` | 3 probes; opened the copy-protection modal loop and posted `WM_CLOSE`; exited cleanly code 0 without clicking Continue; ~5 s |
| `globe` | 6 probes; real Windows -> Globe drag opened the animated Globe window (capture diff 37k, frame advance 20k), real click on its title-bar close gadget returned to the main map (diffs 35k / 10k), then posted `WM_CLOSE` exited cleanly code 0; ~4.4 s |

`real_window_smoke.py` defaults to `--time-scale 4` (`SIMEARTH_TIME_SCALE=4`
for the guest BIOS/INT 08 clock) with settle sleeps shortened 2x; all five
scenarios total **~27 s per build** in that mode (~50 s at `--time-scale 1`).
The table above records the original real-time pass; the accelerated runs
produce the same state/capture checks.  All five scenarios pass these common
log checks:
no `[INPUT]` scripted timeline markers, real `[IRQ09]` make/break events
delivered, dispatch-miss report `0 missed this run`, no unhandled
INT/DOS/port/CRT errors, no watchdog firing, and `lifted program terminated via
DOS exit code 0`.

Fixes found by this validation:

- **Fast real click edge loss (both Win32 and SDL):** a press+release whose OS
  events both arrived between two guest mouse polls was collapsed to a final
  "up" state, dropping the click (a zero-delay synthetic OS click reproduced it
  on both builds).  `src/main.c` now queues raw mouse button transitions as
  state snapshots and `platform_mouse()` hands them to the guest oldest-first,
  preserving press/release edges and their click coordinates.  The `resize`
  scenario's zero-delay Continue click is the regression check.
- **SDL presentation texture across video-size changes:** `sdl_present()` now
  recreates its streaming texture when `video_get_size()` reports a different
  size rather than reusing texture dimensions from the first mode.  Alternate
  display-mode resolutions are now covered interactively by
  `tools/mode_window_smoke.py` (section below).
- **Test harness DPI capture:** on a 150%-scaled display a DPI-unaware screen
  capture process gets virtualized `ClientToScreen` coordinates while desktop
  `BitBlt` still uses physical pixels, cropping the capture.  The script opts
  into per-monitor DPI awareness so real window captures and resize checks
  match the window's actual client rectangle.

Behavioral notes for manual/real-input QA: after File -> Save completes, the
game shows a `Saved correctly` modal with a **Continue** button (guest 313,188);
during a running simulation File -> Quit opens `Save Changes to <planet>` with
**Cancel / Discard / Save Change** (Discard at guest 408,226 exits without
saving).  The real-window script drives both.  Existing headless
`smoke_test.py` and all 15 `playtest.py` scenarios still passed unchanged (0
dispatch misses) after the input queue change at that point (current suite is
34 scenarios).

Remaining real-window limitations: this harness requires an unlocked visible
Windows desktop, uses the foreground focus helper, and captures from the
desktop DC (the window is moved by the focus helper to an uncovered area);
non-Windows/Linux/macOS real-input testing is not included here (WSLg X11/
Wayland/audio runs above remain the Linux validation).  Save-dialog typing in
`real_window_smoke.py` covers unshifted lowercase letters only; the real Win32
and SDL2 backends translate shifted/punctuation and host-layout text into
CP437 (verified with focused Shift+1/Shift+A/remap checks and helper tests, see
below), but a physical non-US keyboard layout remains unvalidated on hardware
here.  DPI-aware window sizing is implemented and validated on this
150%-scaled host (`SetProcessDPIAware`; per-monitor-v2 dynamic DPI switching
is not modelled).  No new dispatch misses were observed;
`analysis/lift_misses.txt` is unchanged.

### Interactive alternate display modes (2026-12-18)

`tools/mode_window_smoke.py` complements headless `tools/mode_test.py` by
launching visible Win32 GDI / SDL2 windows in temporary mode directories under
`work/mode_window/mode_<letter>/` (full copies of the game files; original
install manifest checked unchanged) and checking real keyboard/mouse input,
resizing and clean close for `E`, `V`, `e`, `M`, `m` and `H`:

```powershell
py -3.14 tools\mode_window_smoke.py
py -3.14 tools\mode_window_smoke.py --exe build\sdl\Lovelock.exe
py -3.14 tools\mode_window_smoke.py --only V,e,M,m,H --verbose
py -3.14 tools\mode_window_smoke.py --only T,2 --verbose   # opt-in new modes
```

- Client size tracks the active mode's native resolution at 2x integer scale
  when it fits the work area: `E`/`M` 1280x700, `V`/`m` 1280x960,
  `e`/`T`/`2` 640x400, `H` 1440x696.  Both Win32 and SDL builds pass the
  default 6 modes (~52-53 s each, 11 responsiveness probes per case): real
  Enter splash/Help/main transitions, resize to 480x300 with real File -> New
  Planet drag, resize during the copy-protection modal to 960x600, real
  Continue click reaching `[COPYPROT]` and setup, `WM_CLOSE` exit code 0,
  `0 missed this run`, no unhandled ports/INT/CRT errors/watchdog.  `V`/`E`
  render 16-colour frames; `e` with `--substitute-resources` renders 16-18
  captured colours (13-colour lores content); `M`/`m`/`H` are black/white only
  (>=0.9998 black/white sample fraction, 2 stray compositor-edge grey pixels).
  Current Win32 GDI re-runs after moving substitution to the runtime option
  pass all 6 default modes in 51.5 s and opt-in `--only T,2` in 19.6 s (`T` 18
  captured colours, `2` 20-25 with its linear palette; zero misses, clean exit
  0); SDL2 `T`/`2` were not re-run.  Post-Enter captures retry up to 4 times
  to accommodate the slower mode-09 redraw/input transition.
- Fixes found: both Windows backends were DPI-unaware (client 1920x1050 for a
  1280x700 window on the 150% host, with DWM bilinear colour contamination)
  and the window was permanently 1280x700 regardless of display mode.
  `src/main.c` now sets DPI awareness and auto-resizes the client to 2x/1x of
  `video_get_size()` on mode changes.
- Limits: the substitute interactive runs use runtime `--substitute-resources`
  fallback data for `e`/`M`/`m`/`H`/`T`/`2` because the reference install has
  no real `lcegaIA`/`monoIA`/`tdygaIA` resources (the earliest SDL2 recording
  used copied HCEGAIA bytes before the option moved into the runtime); this
  checks driver/UI/input/rendering paths, not authentic lores/mono/Tandy/
  mode-13h artwork or full gameplay.  Headless `mode_test.py --substitute`
  covers Tandy (`T`, 16-colour 320x200 mode 09h) and mode 13h (`2`, nonblank
  320x200 linear) with synthetic fallback fonts/blank tile/placeholder palette
  and 0 misses, while default unsubstituted T/2 remain the original
  font-loader abort (exit 0).  Windows interactive desktop only; Linux/macOS
  windows not run.

## Linux/WSL2 WSLg windowed and audio validation (2026-12-18)

Host: WSL2 Ubuntu 24.04.5 (gcc 13.3.0, CMake 3.28.3, Ninja, libsdl2-dev
2.30.0), WSLg active (`DISPLAY=:0`, `WAYLAND_DISPLAY=wayland-0`, X0 socket,
PulseAudio `RDP Sink`).  Sources were lifted on the Windows side into
`src/recomp/gen` (1,387 functions, 0 errors at this workstream baseline;
current lift totals are 1,566 functions/21 chunks/2 unresolved stubs in
`analysis/lift_report.txt`).

```bash
cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl-sdl -j 24
cmake -S . -B build/wsl-nosdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/wsl-nosdl -j 24
GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
python3 tools/smoke_test.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/Lovelock --game-dir "$GAME"
```

Results:

| Check | Result |
|---|---|
| SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), `work/timeout.bmp` 640x350, 13 colours, nonblack 5322, 0 misses |
| no-SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), `work/timeout.bmp` 640x350, 13 colours, nonblack 5240, 0 misses; `ldd` has no SDL2 dependency |
| SDL2 probe on WSLg | video `x11`, 2 displays (3840x2160 + 1920x1080), OpenGL renderer; audio `pulseaudio` (RDP Sink), 44100 Hz mono S16 opened |
| SDL2 windowed on WSLg X11 | window `Lovelock` 1280x700 found via XQueryTree; XGetImage sample 14 colours, 55353/56000 nonblack; `[AUDIO] backend=sdl2 driver=pulseaudio`; 0 misses; exit 3 |
| SDL2 windowed on WSLg Wayland (`SDL_VIDEODRIVER=wayland`) | runs windowed, 14-colour snapshot, `backend=sdl2 driver=pulseaudio`, 0 misses, exit 3; benign WSLg Mesa/libEGL/ZINK warnings on stderr |
| SDL2 dummy video + dummy audio | window + software renderer initialize, 14-colour snapshot, `[AUDIO] backend=sdl2 driver=dummy`, 0 misses, exit 3 |
| SDL2 headless + `SIMEARTH_AUDIO=1` + `SDL_AUDIODRIVER=dummy` | `backend=sdl2 driver=dummy`, 0 misses, exit 3 |
| SDL2 headless + `SIMEARTH_AUDIO=1` (WSLg PulseAudio) | `backend=sdl2 driver=pulseaudio`, 0 misses, exit 3 |
| SDL2 headless without `SIMEARTH_AUDIO` | `backend=silent`, 0 misses, exit 3 |
| no-SDL2 with `SIMEARTH_AUDIO=1` | `backend=silent` (stub), 0 misses, exit 3 |
| ALSA with no sound card | `[AUDIO] SDL_OpenAudioDevice failed: ALSA: Couldn't open audio device...`, falls back to `backend=silent`, keeps running, 0 misses, exit 3 |

Windowed commands used for the X11/scripted and audio checks (with
`SIMEARTH_TRACE=1`, `SIMEARTH_WATCHDOG`, `SIMEARTH_KEYS=1c0d`,
`SIMEARTH_KEY_PERIOD=400`, `SIMEARTH_MOUSE_SCRIPT` and `SIMEARTH_SNAP_MS` as
in `tools/smoke_test.py`, but with `SIMEARTH_HEADLESS` unset and the X display
available).  SDL2 opened `driver=pulseaudio freq=44100 channels=1` and the
watchdog report showed `[AUDIO] backend=sdl2 driver=pulseaudio speaker=off
freq=4660`, 14-colour `work/timeout.bmp`, 0 misses.

Interactive windowed path on WSLg X11: a rootless Xwayland session has no X
input focus (`XGetInputFocus` -> `0x0`), and XTEST key injection does not
reach clients (verified with a standalone SDL key probe; XTEST mouse
motion/button works).  Therefore the keyboard path was driven through SDL's
event queue with `XSendEvent` `KeyPress`/`KeyRelease` for Return, and the
mouse path with XTEST pointer motion + left click at window pixel (380,600)
= game pixel (190,300); the window was closed with a `WM_DELETE_WINDOW`
ClientMessage.  Results: standalone probe logged `KEYDOWN sym=13 Return` /
`KEYUP`; app logged `[IRQ09] make scan=1C ascii=0D vec=1692:071A` and break,
`[IRQ] ... kbd_events=2 make=1 break=1 to_bios=1`, `[MOUSE] INT33 funcs:
00=1 04=1 07=1 08=1 0C=1 0F=1 24=1`; before/after snapshots differ
(13 -> 14 colours, 288161 differing bytes), X11 window screenshots changed
(55327 -> 52823 nonblack samples of 56000); `WM_DELETE_WINDOW` exited with
code 0 and `lifted program terminated via DOS exit code 0`; `[AUDIO]
backend=sdl2 driver=pulseaudio speaker=off freq=4660`; 0 misses/unhandled
services/errors.  In one interactive run the PC speaker state moved to
`speaker=on freq=277`, confirming PIT/speaker writes reach the audio state.

Audio fix found during validation: `src/recomp/audio.c` previously reported
`backend=silent` in `runtime_report()` after a clean window close because
`audio_shutdown()` cleared the ready flag before reporting; it now keeps a
persistent "backend opened" flag and logs `[AUDIO] SDL audio opened
driver=<SDL driver> freq=<hz> channels=<n>`.  `audio_report()` prints
`backend=sdl2 driver=pulseaudio` (or `dummy`) even after shutdown; Windows
winmm builds report `backend=winmm` after a successful open.

Still unverified / limits on this host: the display and PulseAudio device are
WSLg's virtual RDP transport on a Windows desktop, not a physical Linux
desktop/GPU/audio card.  The follow-up section below adds a fuller scripted
interactive path and PCM monitor capture; WSLg XTEST keyboard injection still
cannot be delivered because rootless Xwayland has no X input focus, so the
keyboard path uses XSendEvent.  macOS is untested.

## Linux/WSL2 WSLg fuller interactive path and captured PC-speaker audio (2026-12-18)

Follow-up on the same WSL2 Ubuntu 24.04.5 WSLg host (gcc 13.3.0, CMake 3.28.3,
Ninja, libsdl2-dev 2.30.0, WSLg 1.0.79, PulseAudio 17.0-25 `RDPSink` /
`RDPSink.monitor`).  Worktree used for this run:
`/mnt/c/Users/steph/Documents/GitHub/Lovelock-wt-wslginput` (branch
`agent/wslg-input-audio-capture`, baseline `76b2bf7`).  Sources were lifted on
the Windows side (`py -3.14 tools/lift_simearth.py`; intermediate count 1,386
functions, 0 errors, 7 unresolved stubs; current is 1,564/4) and built in WSL:

```bash
# One-time on this WSLg image: none of pactl/parec/paplay/ffmpeg/sox/xdotool
# were preinstalled.  pulseaudio-utils supplies pactl/parec/paplay (libpulse
# and libXtst were already present as runtime libraries).
sudo apt-get update && sudo apt-get install -y pulseaudio-utils
pactl info
# Default Sink: RDPSink; Default Source: RDPSource
# pactl list short sources -> 1 RDPSink.monitor module-rdp-sink.c s16le 2ch 44100Hz

cd /mnt/c/Users/steph/Documents/GitHub/Lovelock-wt-wslginput
cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl-sdl -j 24
cmake -S . -B build/wsl-nosdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/wsl-nosdl -j 24

GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
python3 tools/smoke_test.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/Lovelock --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only flow --capture-audio --verbose
```

`tools/linux_window_smoke.py` is the Linux counterpart to
`tools/real_window_smoke.py`.  It uses ctypes bindings to libX11/libXtst (no
python-xlib/xdotool needed) and drives the SDL2 `SDL_VIDEODRIVER=x11` window
under WSLg:

- window discovery/title `Lovelock`, 1280x700 depth-24 window at root
  origin `(3206,757)` (queried after map via XTranslateCoordinates), sampled
  `XGetImage` screenshots saved as PNG under
  `work/linux_smoke/<scenario>/screenshots/`, plus full `run.log` and
  `work/exit.bmp`/`work/dispatch_misses.txt` from the runtime;
- keyboard through `XSendEvent` `KeyPress`/`KeyRelease` on the SDL window
  (rootless WSLg Xwayland has no X input focus so XTEST keys are not
  delivered); pointer motion/left button through XTEST;
- scenarios: `flow`, `modal_close`, `audio` (default all three); exit 0/1/2
  for pass/fail/skip; `--capture-audio` also records `parec` PCM during
  `flow`/`modal_close`.

Results on 2026-12-18:

| Check | Result |
|---|---|
| SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), 640x350, 13 colours, nonblack 5322, 0 misses |
| no-SDL2 smoke | `SMOKE OK`, exit 3, 640x350, 13 colours, nonblack 5322, 0 misses |
| full script (`--only flow,modal_close,audio`) | `PASS flow (12 checks)`, `PASS modal_close (4 checks)`, `PASS audio`, `summary: 3/3 scenarios passed`; 0 misses, no unhandled INT/DOS/port/CRT/watchdog errors |
| `flow` | real XSendEvent Enter x2 logged `[IRQ09] make scan=1C ascii=0D` x2 + breaks; splash -> Help sampled diff ~2260; Help -> main ~2808; File header drag -> New Planet copy-protection dialog diff ~1203; `[COPYPROT] ... -> auto-answer`; Continue -> setup diff ~4867; Easy/Random/Geologic selection diffs ~15/3397/7; Begin -> name/time dialog ~3768; intro dismiss -> simulation ~4664; simulation advance diff ~3883; File header drag -> Quit confirmation ~1180; Discard -> guest exit code 0, `[disp] 0 missed this run, 0 on the list -> work/dispatch_misses.txt`, `lifted program terminated via DOS exit code 0`; 14-colour frames, 12 checks |
| `modal_close` | Enter splash/Help then File -> New Planet copy-protection dialog diff ~1211; `WM_DELETE_WINDOW` ClientMessage closed during the modal loop with exit code 0, no `[COPYPROT]`, 0 misses, audio backend report `sdl2 driver=pulseaudio`; 4 checks |
| `audio` (windowed boot, `parec` monitor) | `[AUDIO] SDL audio opened driver=pulseaudio freq=44100 channels=1`; log showed `[PIT] port61=23`, `[PIT] ch2 divisor=4096`, `[PIT] ch2 divisor=5752`; captured `frames=280458 duration=6.360s peak=4500 rms=2419.03 active_rms=4500.0 nonzero=81045 active=1.838s stereo_equal=True`; tone clusters measured from square-wave transitions included ~207 Hz, ~269/277 Hz, ~174 Hz and 16000 Hz (PIT divisor 4 clamped in `audio.c`); non-silent assertion peak>=4000, active>=0.08s passed; WAV `work/linux_smoke/audio/audio_capture.wav` |
| `flow --capture-audio` | captured the whole 19.5 s interaction including boot/title and UI/simulation sounds: `frames=858744 duration=19.473s peak=4500 rms=3005.15 active_rms=4500.0 nonzero=382976 active=8.684s stereo_equal=True`; 9 active tone runs (2.566s boot/title + 2.116s + 1.000s + shorter menu/click tones ~277, 310, 174, 207, 138, 291, 298 Hz etc; 16000 Hz clamped percussion); WAV `work/linux_smoke/flow/audio_capture.wav` |

Audio evidence details:

- Tool availability checked first: `pactl`, `parec`, `paplay`, `ffmpeg`,
  `sox`, `xdotool`, `xwininfo`, `scrot` were absent; `libpulse-simple.so.0`,
  `libX11.so.6` and `libXtst.so.6` runtime libraries plus gcc/pkg-config were
  present.  `pulseaudio-utils` installed cleanly with apt (candidate
  `1:16.1+dfsg1-2ubuntu10.1`) and provided `pactl`/`parec`/`paplay`; the
  script uses `parec` for capture and requires it only for `audio` /
  `--capture-audio` (clear failure message otherwise).
- `pactl info` reported `Default Sink: RDPSink`, `Default Source: RDPSource`;
  `pactl list short sources` lists `RDPSink.monitor` (`Monitor of RDP Sink`,
  s16le 2ch 44100 Hz).  WSLg's `pulseaudio.log` shows `module-rdp-sink`
  retrying `RDP Sink - Trying to connect to /mnt/wslg/PulseAudioRDPSink` /
  `Connected failed` (the RDP audio transport connection fails on this host),
  yet `RDPSink.monitor` still receives the PCM mixed into the sink: a
  reference 440 Hz `paplay` tone was captured exactly (`peak=11999`, 44080 of
  44100 frames non-zero in its 1 s duration), and the game capture is a
  full-scale ±4500 square wave matching `AUDIO_AMPLITUDE=4500` in `audio.c`
  (stereo channels identical because the SDL device is mono 44100 Hz and
  PulseAudio upmixes to the 2ch monitor).  This proves the SDL2 PC-speaker
  callback actually emits non-silent PCM into PulseAudio, quantified by
  peak/RMS/active duration/transition-estimated frequencies; it was not
  listened to on physical speakers (and the RDP sink transport itself still
  logs connection failures, so Windows-host playback is not claimed).
- `parec` is stopped after a 2.5 s drain; WAVs are written beside the raw
  capture (`audio_capture.wav`).  The script's transition estimator ignores
  1-3 transition note-change fragments when listing stable tones.

Runtime bug found and fixed during this validation: when the executable ran
from a fresh directory without an existing `work/`, exit-time outputs
(`work/exit.bmp`, `work/dispatch_misses.txt` and the
`[disp] 0 missed this run` report) were silently skipped because
`recomp_dump_misses()` / `video_snapshot()` could not create files under a
missing `work/` directory.  `src/main.c` now has `ensure_work_dir()` (called
before runtime init) which creates `work/` on both Windows (`_mkdir`) and
POSIX (`mkdir`).  Verified from a fresh `/tmp/simearth_fresh` cwd: the
headless no-SDL run created `work/timeout.bmp`, `work/dgroup.bin`,
`work/dispatch_misses.txt` and logged `[disp] 0 missed this run`; the
interactive flow scenario in a freshly wiped run directory also produced
`work/exit.bmp` and `[disp] 0 missed this run, 0 on the list`.

Limits of this Linux/WSLg validation:

- Display/audio are WSLg's virtual Xwayland/OpenGL and PulseAudio RDP
  transport on a Windows desktop, not a physical Linux desktop, GPU or audio
  card; no physical Linux audio listening/hardware test, and macOS remains
  completely untested.
- `tools/linux_window_smoke.py` targets the SDL2 X11 driver under WSLg
  (`SDL_VIDEODRIVER=x11`); the native Wayland SDL video driver (`SDL_VIDEODRIVER=wayland`)
  was smoke-tested separately but has no X window, so XSendEvent/XTEST cannot
  drive it.  WSLg rootless Xwayland still has no X input focus, so XTEST
  keyboard injection does not reach clients; keyboard events use XSendEvent
  as before.  Physical keyboard focus / Windows-hosted click into WSLg was
  not automated.
- The original interactive scenarios cover splash/Help dismissal, File -> New
  Planet copy-protection Continue, setup choices (Easy/Random/Geologic),
  Begin/intro, running simulation advancement, File -> Quit -> Discard exit
  0 and WM_DELETE_WINDOW close during copy-protection.  The follow-up section
  below ports Save-with-typing, Load Planet, window resizing and the host
  QOL/keymap/enhancement windows to X11; title-bar close-button click remains
  covered by the Windows `tools/real_window_smoke.py` (rootless WSLg Xwayland
  has no window-manager decorations to click).

## Linux/WSL2 WSLg QOL/keymap/enhancement, Save/Load and resize validation (2026-12-18)

Follow-up on the same WSL2 Ubuntu 24.04.5 WSLg host (gcc 13.3.0, CMake 3.28.3,
Ninja, libsdl2-dev 2.30.0, WSLg 1.0.79, PulseAudio 17.0-25 `RDPSink` /
`RDPSink.monitor`).  Worktree used for this run:
`/mnt/c/Users/steph/Documents/GitHub/Lovelock-wt-wslgqol` (branch
`agent/wslg-qol-validation`, baseline `53850a7`).  Sources were lifted on the
Windows side with `py -3.14 tools/lift_simearth.py` (1,564 functions, 0 lift
errors, 3 unresolved dynamic far stubs, 78 overlay thunks) and built in WSL:

```bash
cd /mnt/c/Users/steph/Documents/GitHub/Lovelock-wt-wslgqol
cmake -S . -B build/wsl-sdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=ON
cmake --build build/wsl-sdl -j 24
cmake -S . -B build/wsl-nosdl -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/wsl-nosdl -j 24

GAME=/mnt/c/Users/steph/Documents/emulators/emulators/DOS/roms/SimEarth
python3 tools/smoke_test.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/smoke_test.py --exe build/wsl-nosdl/Lovelock --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock --game-dir "$GAME"
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only host --verbose
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only save,load,resize --verbose
python3 tools/linux_window_smoke.py --exe build/wsl-sdl/Lovelock \
  --game-dir "$GAME" --only qol --verbose
```

`tools/linux_window_smoke.py` now adds five Linux scenarios while preserving
`flow`, `modal_close`, `audio` and the existing CLI (`--only`, `--verbose`,
`--capture-audio`, `--time-scale`, `--watchdog`, `--game-dir`, `--exe`,
`--no-images`; default runs all eight scenarios in order
`flow,modal_close,audio,host,save,load,resize,qol`):

| Check | Result |
|---|---|
| SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), 640x350, 13 colours, nonblack 5413, 0 misses |
| no-SDL2 smoke | `SMOKE OK`, exit 3 (watchdog), 640x350, 13 colours, nonblack 5409, 0 misses |
| default full interactive script | `PASS flow (12 checks)`, `PASS modal_close (4 checks)`, `PASS audio`, `PASS host (23 checks)`, `PASS save (18 checks)`, `PASS load (9 checks)`, `PASS resize (14 checks)`, `PASS qol (7 checks)`, `summary: 8/8 scenarios passed`; 0 misses, no unhandled INT/DOS/port/CRT/watchdog errors |
| `host` (headless Linux CLI/prefs/keymap/enhance checks) | 23 checks: `--help` lists `--prefs`/`--keymap`/`--enhance`/`--scale`/`--volume` and `--version` prints `Lovelock ...`, both exit 0 without game files; invalid `--scale 9`, missing `--keymap` file and prefs `enhance = bogus` exit 2 with the expected diagnostics before boot; default boot logs `[HOST] prefs=- scale=auto fullscreen=0 volume=unset mute=unset save_backups=unset`, `[HOST] keymap=- entries=0`, no `[ENH]`, 0 misses; prefs-only (`scale=1 volume=33 mute=on save_backups=on enhance=guest-trace`) logs the prefs path/values and `[ENH] enabled features=guest-trace`; environment `SIMEARTH_VOLUME=44 SIMEARTH_MUTE=0 SIMEARTH_SAVE_BACKUPS=0 SIMEARTH_KEYMAP=<1-entry map> SIMEARTH_ENHANCE=mute-focus` overrides prefs; CLI `--scale 2 --volume 70 --mute --save-backups --keymap <2-entry map> --enhance guest-trace,mute-focus` overrides env/prefs; `--no-enhance` beats `SIMEARTH_ENHANCE=guest-trace` with no `[ENH]`; prefs `game_dir` fallback boots without `--game-dir`/`SIMEARTH_DIR` |
| `save` | Real X11 flow on fresh cwd: File -> Save Planet dialog diff 2872; click name field + XSendEvent typed `test` (`[IRQ09] make scan=14 ascii=74` x2, `scan=12 ascii=65`, `scan=1F ascii=73`; typed capture diff 14) -> Save creates complete `test.pla` 40,987 bytes in process cwd (`[DOS] create 'C:\\test.pla' -> ok`), absent from game dir; `Saved correctly` modal diff 2570 -> Continue -> simulation diff 806; File -> Quit confirmation diff 2221 -> Discard clean guest exit 0, `[COPYPROT] auto-answer`, 0 misses |
| `load` | Copies the save scenario's `test.pla` into a fresh cwd, File -> Load Planet copy-protection dialog diff 1189 -> Continue -> file list diff 2754 -> row + Load opens `TEST.pla` (`[COPYPROT] auto-answer`, `mode=0 -> ok`), loaded planet screen diff 4551; restored early-time "Creation of the oceans..." event popup dismissed by click (diff 1610) then loaded simulation advances (diff 3369), `WM_DELETE_WINDOW` clean exit 0, 0 misses; game dir unchanged |
| `resize` | X11 window `XResizeWindow` sizes verified by XGetGeometry/capture dims: 1280x700 -> 480x263 (File -> New Planet via mapped XTEST drag, dialog diff 167) -> 960x525 during copy-protection modal loop (dialog capture 14 colours/4995 nonblack; zero-delay press+release Continue click diff 2733) -> 520x285 (Easy/Random/Geologic diffs 3/580/1, Begin dialog diff 636, simulation diff 800), `WM_DELETE_WINDOW` clean exit 0, 0 misses |
| `qol` | Real X11 `--prefs` (`scale=1 volume=27 mute=off save_backups=off`) window is 640x350 and logs the prefs path/values; F12 writes `work/screenshot_001.bmp` (640x350 valid BMP, 5 colours/3199 nonblack at splash, `[VIDEO] snapshot ...`), no guest scan 58 leakage, no `[ENH]`; `--keymap` (`Z=1E61 X=1F53`) logs `[HOST] keymap=... entries=2`, real Z tap logs `[HOST] keymap host=2C ax=1E61` + guest `[IRQ09] make scan=1E ascii=61`/break and no guest scan 2C; unmapped real `t` delivers `make scan=14 ascii=74`; holding remapped Z + XTEST mouse button then synthetic FocusOut logs `[HOST] focus-lost release mouse buttons=0x1` with exactly one focus-loss guest break (SDL2 may synthesize key-up before FOCUS_LOST so `[HOST] focus-lost release keys=1` is not required) and 2 makes/2 breaks total after late key-up; `--enhance mute-focus` logs exactly one `focus=lost muted=1 saved=0` + `focus=gained muted=0` unmuted and `saved=1`/`gained muted=1` with prior `--mute`, summary `features=mute-focus`, no `[ENH] guest`; `--enhance guest-trace` logs `enabled features=guest-trace`, `[ENH] guest id=mz_entry`/`overlay_manager_init`, `fire hook=guest-trace:mz_entry`, real X11 Enter IRQ09, summary `features=guest-trace` + `[ENH] events` counters on clean `WM_DELETE_WINDOW` exit 0 |

Notes and limits from this Linux/WSLg follow-up:

- No `src/main.c`/platform runtime bug was found or needed changing for this
  validation; default behavior is unchanged.  The harness itself gained two
  WSLg robustness measures: it moves a window with a negative root origin to a
  positive coordinate and sends a warm-up XTEST pointer motion pair because the
  first synthetic motion after a cold WSLg/Xwayland start can be dropped.
  `linux_window_smoke.py` now also supports `XResizeWindow`, synthetic X
  `FocusIn`/`FocusOut`, split key make/break, and text typing through
  `XSendEvent` (`SDL2` resolves the printable key through its pending-key
  fallback, and typed filename capture changes visibly).
- Focus-loss behavior is driven with synthetic X `FocusIn`/`FocusOut` because
  rootless WSLg Xwayland has no window manager/X input focus; this exercises the
  SDL2 event path and guest/audio state (as on Windows there is no real OS focus
  switch).  In the keymap focus-loss run SDL2 synthesized the held key's key-up
  before `SDL_WINDOWEVENT_FOCUS_LOST`, so the guest still received the expected
  single break while the host-level `release keys=1` trace was not emitted; the
  scenario asserts the guest break count and the mouse-button release trace.
- **Fullscreen/F11/Alt+Enter is not validated under WSLg X11**: a probe with
  `--fullscreen` or synthetic F11 logs `[HOST] fullscreen=1` and then drops the
  X connection (`X connection to :0 broken (explicit kill or server shutdown)`);
  WSLg restarts Xwayland at 640x480 root geometry and windows can get negative
  root origins until `wsl --shutdown`.  This is a rootless-WSLg-Xwayland/SDL2
  desktop-fullscreen limitation (SDL's no-WM fullscreen path), not a guest logic
  bug; fullscreen style/size and Alt+Enter/F11/F12 behavior remain covered by
  the Windows `host_options_test.py --window` checks on Win32 GDI and SDL2.
- Physical Linux desktop/GPU/audio hardware, native Wayland input and macOS
  remain unvalidated; WSLg display/audio are virtual Xwayland/RDP/PulseAudio
  transports on a Windows host.  Save/Load/resize are now exercised on WSLg
  X11, while Windows remains the only real-OS title-bar close-button check.

## Host-only QOL options (2026-12-18)

`tools/host_options_test.py` verifies the host CLI/prefs layer described in
`docs/QOL.md` without changing guest code or `SIMEARTH.CFG`:

- Headless/CLI (62 cases, no desktop needed): `--help`/`-h` and
  `--version`/`-V` exit 0 without game files or booting; invalid
  `--scale`/`--volume`/`--keymap`/unknown/missing values and malformed host
  prefs exit 2 with a clear message before boot; existing
  `--game-dir`/`--exe` errors are preserved.  Boot cases check the default
  `[HOST] ... scale=auto fullscreen=0 volume=unset mute=unset
  save_backups=unset` trace line, headless boot to EGA mode 10h with 0
  dispatch misses, CLI `--volume/--mute/--save-backups` forwarding to
  `SIMEARTH_VOLUME`/`SIMEARTH_MUTE`/`SIMEARTH_SAVE_BACKUPS`, prefs parsing,
  CLI > environment > prefs precedence, `--prefs` overriding `SIMEARTH_PREFS`,
  and prefs `game_dir` fallback; a missing resolved prefs file is generated
  with a default commented template (nested parent folders created, valid
  prefs syntax, existing content preserved).  Keymap cases cover valid map
  loading/comments/mixed scan names, `[HOST] keymap=... entries=N` trace,
  default `- entries=0`, prefs/env/CLI precedence, missing file and invalid
  line diagnostics exiting 2 before boot, and scripted hex-AX delivery
  (`1c0d,1e61`) staying unchanged even when host A is remapped to Enter.
- `--window` (58 real-window cases total on the Windows interactive desktop;
  run Win32 and SDL2 builds sequentially to avoid shared-work/focus
  contention; the original 10 cases covered): startup `--scale 1` (640x350),
  `--scale 3` (1920x1050),
  `--scale fit` (3200x1750 on the 3840x2088 physical work area), default
  2x 1280x700, `--fullscreen` borderless/desktop style and work-area size;
  Alt+Enter enters fullscreen and F11 restores windowed client/style with no
  `[IRQ09]` Enter/Alt/F11/F12 leakage; F12 writes `work/screenshot_001.bmp`
  (640x350, 13 colours) via `video_snapshot`; real OS focus switch to a
  temporary Tk window produces `[HOST] focus-lost release keys=1`/
  `mouse buttons=0x1` and the guest receives the synthetic `[IRQ09] break
  scan=1E` (SDL2 also synthesizes its own key-up, accepted as long as the
  guest gets exactly one break).  All window cases close via `WM_CLOSE` with
  DOS exit 0, 0 misses, no unhandled services/CRT errors/watchdog.
- Added focused real-window cases for the merged keyboard-remap and
  enhancement features (both builds): `--keymap` real OS key Z (physical scan
  2C) -> guest A `[IRQ09] make scan=1E ascii=61` + mapped matching break
  `scan=1E ascii=00` and no physical `scan=2C` leak; held remapped key + real
  focus loss produces exactly one guest break and a later key-up is ignored;
  Alt+Enter/F11/F12 remain swallowed with the keymap loaded (no `[HOST] keymap
  host=1C` or guest `scan=1C`/`scan=2E` shortcut leak, F12 still writes
  `screenshot_001.bmp`); host prefs `keymap = ...` maps real X -> guest S
  with matching break; `--enhance mute-focus` real focus switch to the Tk
  dummy and back logs exactly one `[ENH] mute-focus focus=lost muted=1
  saved=0` and `focus=gained muted=0` (and with `--mute`, `saved=1` /
  `focus=gained muted=1`, preserving prior mute); `--enhance guest-trace` with
  `SIMEARTH_ENHANCE_TRACE=1` boots a real window, logs named guest entries and
  `[ENH] fire` telemetry, delivers real OS Enter make/break, and prints the
  summary/event counters on clean `WM_CLOSE` exit 0.  The default window case
  additionally asserts zero `[ENH]` lines.

Results in this worktree (MSVC Release Win32 GDI and MSYS2 gcc + Ninja SDL2):
`host_options_test.py` 53/53 headless and 58/58 with `--window` on both
builds; `enhancements_test.py` 17/17 on both builds; `real_mouse_smoke.py`
passes on both builds; `real_window_smoke.py` 5/5 on both builds (25.9 s GDI /
26.3 s SDL2, 0 failures/misses); `smoke_test.py` passes on both builds (0
misses, 13-colour 640x350 snapshot) in default mode with zero `[ENH]` lines
and with `SIMEARTH_ENHANCE=guest-trace` + `SIMEARTH_ENHANCE_TRACE=1` (19
`[ENH]` lines including guest/fire/summary); `runtime_selftest.py` passes 759
checks on gcc (keymap helpers + `audio.pcm` bridge checks included; 739 was
this intermediate worktree).  A full parallel `playtest.py` run in
this worktree showed a pre-existing `options_toggles` checkbox-arrow failure
(reproduced with the unmodified baseline `build/` executable) and two
load-flaky scenarios that passed on rerun.  Limits: prefs file is read-only (no
auto-save of window geometry/last dir), F12 wrote BMP only at that date,
mute-on-focus-loss is opt-in via `--enhance mute-focus` (default behavior
unchanged); the Linux WSLg follow-up section above later re-ran the
interactive window checks including the new host/prefs/keymap/enhancement
scenarios (8/8 `linux_window_smoke.py` scenarios), though WSLg F11/fullscreen
remains a rootless-Xwayland limitation and physical Linux/macOS are unverified.


## Keyboard layout and host key remap (2026-12-18)

- **Implementation:** `src/recomp/keymap.h` is a pure header shared by the
  Win32/SDL2 backends in `src/main.c` and `tools/runtime_selftest.c`:
  USB-HID usage -> PC set-1 scan table (layout-independent physical positions),
  UTF-8 first-code-point decode, Unicode -> CP437/guest ASCII table with
  typographic/Latin fallbacks, and remap file line/file parser/validator
  (max 128 entries).
- **Win32 real input:** keydown/keyup use the `lParam` set-1 scan + extended
  bit (MapVirtualKey fallback) and keep an explicit host-key identity for
  make/break; printable makes wait for `WM_CHAR`/`WM_SYSCHAR` (layout, Shift,
  Caps, AltGr text), `WM_DEADCHAR` cancels a dead key, and a pending make is
  resolved at end-of-poll so navigation/function keys are never delayed past
  the poll.  Shift/Ctrl/Alt/locks are forwarded as guest modifiers; Alt stays
  deferred for Alt+Enter/F11/F12 host shortcuts.
- **SDL2 real input:** `SDL_StartTextInput()` is enabled; physical scan comes
  from `SDL_Scancode`, printable makes wait for `SDL_TEXTINPUT` UTF-8 ->
  CP437, fixed keys/navigation/F1-F10/modifiers are immediate, Alt is deferred
  like Win32, and shortcut keyups are swallowed.  A fallback character from
  keysym/mod covers synthetic events without text input.
- **Make/break safety:** held table records host-key identity + guest AX so
  remapped keys and duplicate guest scans release correctly; focus loss
  cancels a pending make and emits one break per held make.
- **Remap config:** `--keymap FILE` > non-empty `SIMEARTH_KEYMAP` > prefs
  `keymap`; syntax/names/errors are documented in `docs/QOL.md`.
  `host_options_test.py` keymap checks cover precedence, default trace
  `keymap=- entries=0`, valid loading, line-numbered invalid/missing-file
  failures before boot, and scripted AX bypass.
- **Focused real-backend checks (MSVC Win32 and MSYS2 SDL2 windows):**
  injected Shift+1 delivered `[IRQ09] make scan=02 ascii=21` (`!`), Shift+A
  delivered `scan=1E ascii=41` (`A`), plain E delivered `scan=12 ascii=65`,
  and keymap `A = 1C0D` turned physical A into `scan=1C ascii=0D` with a
  matching `scan=1C` break; both builds passed `host_options_test.py
  --window` (Alt+Enter/F11/F12 no-leak, F12 screenshot, focus-loss release,
  and the added real-window `--keymap`/prefs keymap make+break/focus-loss/
  shortcut-swallow cases in `window_keymap_cli` and `window_keymap_prefs`).
- **Limits:** physical non-US hardware/layouts, dead-key composition across
  IMEs, and macOS/Linux native Wayland input were not validated in this
  worktree.  Unsupported Unicode code points outside CP437 map to `?` (or are
  ignored for combining marks); DOS CP437 is the guest character set.  E0
  extended prefixes are still represented by the existing single-byte scan
  convention.

## Opt-in enhancement/hook layer (Phase 6.1, 2026-12-18)

`src/recomp/enhancements.c/.h` implements the default-off hook/extension layer
described in `docs/ENHANCEMENTS.md`; it is compiled by `CMakeLists.txt`,
`scripts/build.ps1` and both gcc/MSVC `tools/run_runtime_selftest.py` builds.
No generated C is hand-edited; guest-function hooks resolve curated symbols
through generated `recomp_symbols.h/.c` and overrides use the `RECOMP_ENTER`
return-to-skip contract in `src/recomp/cpu.h`.  Host hook points cover DOS
INT 21h/file ops, BIOS INT 10h/mode/present, INT 16h/33h, keyboard/mouse/focus,
audio init/port/speaker + live `audio.pcm` mixed-PCM hook bridge, timer
ticks/state checkpoints, overlay loads and named guest function
entry/override.

Pilot off-by-default features:

- `guest-trace`: default curated entry list (`mz_entry`,
  `overlay_manager_init`, `crt_startup`, `config_file_parser`,
  `copyprotect_answer_compare`, `ui_quit_command`, `audio_play_start`,
  `audio_mode_init`, `audio_mode_reset`) or custom `SIMEARTH_ENHANCE_GUEST`
  ids/lifted names; logs `[ENH] guest id=... name=... lifted=... linear=...
  module=... overlay=... cs=... sp=...`.
- `mute-focus`: its own mute source on Win32/SDL2 focus loss, cleared on focus
  gain without touching the user's mute; tested with audio stubs in
  `runtime_selftest.c` (including a pre-muted user preserving mute) and
  configured cleanly in `enhancements_test.py`.

Results in this worktree (MSVC Release build + MSYS2 gcc runtime selftest):

- `py -3.14 tools\run_runtime_selftest.py`: `ok, 759 checks` at the current
  suite total (this workstream first reported `ok, 660 checks`; both gcc and
  `--compiler msvc` pass; includes 10 `audio.pcm` bridge/buffer checks).
- `py -3.14 tools\enhancements_test.py`: 17/17 cases pass, including default
  off (no `[ENH]`, valid 640x350 snapshot), env-enabled `guest-trace` with
  named entries + `[ENH] fire hook=... event=guest.function` + summary,
  `mute-focus` clean enable, CLI > env > prefs precedence, `--no-enhance`,
  custom symbol selection and bad-symbol exit 2 before boot.
- `py -3.14 tools\smoke_test.py`: default pass `SMOKE OK` (0 misses, 13
  colours) with zero `[ENH]` lines; with `SIMEARTH_ENHANCE=guest-trace` +
  `SIMEARTH_ENHANCE_TRACE=1` also `SMOKE OK` with `[ENH] guest`/`[ENH] fire`
  lines and no errors.
- `py -3.14 tools\host_options_test.py`: 53/53 headless and 58/58 with
  `--window` pass on both builds (default-off focus/key/mouse release path
  plus real-window `--keymap`/prefs remap, `mute-focus` and `guest-trace`
  cases).
  `enhancements_test.py` additionally covers invalid `--enhance` specs
  (missing/empty/unknown/mixed none), bad prefs `enhance = ...` and bad
  `SIMEARTH_ENHANCE` exiting 2 before boot.
- `py -3.14 tools\check_symbols.py` and `--selftest`: pass (current: 114/114
  functions, 193 emitted metadata symbols, 225 save-contract and 204 docs
  checks, 24/24 selftest cases; this workstream's intermediate snapshot was
  10/10 selftest cases and 120 metadata symbols).  Semantic chunk
  classification work additionally validates all nine concrete saves against
  chunks 63..83 mirror transforms, the chunk39 sea-level formula,
  `chunk40 == chunk39`, chunk55 land-count range and chunk98 history-count
  range using `tools/save_format.py` derived-relation warnings.
- MSYS2 gcc + CMake/Ninja SDL2 build (`build/sdl`) compiled cleanly with
  `enhancements.c` and passed default headless `smoke_test.py` plus
  `enhancements_test.py` 17/17.
- `py -3.14 tools\playtest.py --jobs 8`: 27/28 scenarios passed in this
  historical workstream (the `options_toggles` arrow-count check was
  reproduced on unmodified `e0c1eca` and later fixed to count the dark-blue
  arrow glyph; current suite is 33/34 scenarios passing).
- Note: `mute-focus` and `guest-trace` now have real-window coverage in
  `host_options_test.py --window` (real OS focus switch to a temporary Tk
  window and back traces one `focus=lost muted=1 saved=0`/`focus=gained
  muted=0` pair, or `saved=1`/`focus=gained muted=1` with prior `--mute`;
  `--enhance guest-trace` with real Enter and summary on close; default window
  emits no `[ENH]`) in addition to the runtime_selftest audio-stub tests; the
  Linux WSLg follow-up section above also re-executed real X11 `mute-focus`
  (synthetic FocusIn/Out) and `guest-trace` window checks via
  `linux_window_smoke.py --only qol`, with default-off runs emitting no
  `[ENH]`.  `audio.pcm` is wired into `audio_fill` through
  `audio_set_pcm_hook` (opt-in bridge registered only when an
  `ENH_EVENT_AUDIO_PCM` hook exists; default off is a null check and
  byte-identical output; `audio.c` stays standalone-linkable for
  `tools/audio_test.py`).  `runtime_selftest` checks bridge sync, writable
  buffer mutation, audio-thread `cpu == NULL` and legacy `pcm == NULL`;
  `audio_unit.c` checks no-op hash invariance, gain/mute payload, in-place
  processing, reentrancy and cleared-path hashes.

## pcrecomp upstream findings

- `computed_ret` handling for `push continuation; ...; ret` lifted function
  returns is upstream in pcrecomp (`ac52170` with tests); `tools/lift_simearth.py`
  passes `computed_ret=True` and has no local post-pass.
- `difftest16` `_CODE_SEG` handling for `mov ax, cs` fixed upstream
  (`cecbac4`); entry slice now reports 146/146 agreement.
- Local pcrecomp main has these two commits; push upstream when publishing.

## Asynchronous INT 09h / loop-back polling verification (2026-12-18)

- `RECOMP_IRQ` is enabled in `CMakeLists.txt` and `scripts/build.ps1`, and
  `runtime16.c` implements `g_recomp_tick_budget`/`recomp_tick` plus the
  shared `runtime_service_polls` (UI pump, timer IRQ, mouse callback, keyboard
  IRQ) with a reentrancy guard while an IRQ handler runs.
- `tools/smoke_test.py` now also asserts the guest INT 09h hook line
  `[IRQ09] make scan=1C ascii=0D vec=1692:071A` and the IRQ summary
  consistency fields (`unbalanced=0`, `eoi_auto=0`).  Observed summary:
  `timer_dispatches=72 kbd_events=2 make=1 break=1 to_bios=1 consumed=0
  kbd_from_tick=0 tick_polls=1542 pic_eoi=74 eoi_auto=0 unbalanced=0`,
  `SMOKE OK`, 0 misses/unhandled services/ports.
- Full `py -3.14 tools\playtest.py --jobs 8`: at this intermediate point all
  19 scenarios passed in ~55.9 s (current suite is 34 scenarios in ~100 s).
  `keyboard_events` logs 20 `[IRQ09] ... vec=1692:071A` events
  (10 make/10 break; `to_bios=8 consumed=2`; `pic_eoi=201`; `unbalanced=0`).
  New `int09_async` (`SIMEARTH_TICK_BUDGET=1`, Enter x2 + 20 non-command
  keys) logs 44 events with 12-14 delivered via `src=tick`
  (`kbd_from_tick=12-14`, `tick_polls` ~43-44M), `to_bios=16 consumed=6`,
  `pic_eoi=188` (44 keyboard + 144 timer), `eoi_auto=0`, `unbalanced=0`,
  0 misses/unhandled, map diff ~183 px.
- `audit_repo.py .` is clean; no lift seeds changed.

## Uncapped long-run guest stack fix (issue #1, 2026-12-21)

See [DEBUGGING.md](DEBUGGING.md) for the reusable guest-stack model, headless
long-run diagnosis recipe, override pattern and pitfalls.

- **Reproduction (headless, pre-fix):** new random world -> Speed -> Uncapped
  with Enter notice dismissals reached the failure at ~40-47 s wall time
  (`timer_dispatches` ~1,300-1,500): trace tail repeated
  `fn_24706`/`ovl27_2FE6E`, then CRT handler `fn_24531` -> `fn_246DE` ->
  `fn_249C7` -> `fn_2499C` -> `fn_24622` -> `fn_2463C` -> `fn_246CB` ->
  `fn_2472A` -> `fn_2469E`; log had `run-time error R6000 - stack overflow`,
  `[DOS] terminate (4C) code=255`, final SP `D31E`/`D32E` below the `_chkstk`
  limit `DGROUP:B652=0xD340`.  The failing path is periodic
  `ovl27_2F5D0 -> ovl27_2FA98 -> recursive ovl27_2FE6E` scanning the
  `3B2D:76E1` cell-word grid and merging chunk-1 low-5-bit elevation values;
  at late states a chain reaches ~133 cells (each frame ~36-40 bytes) versus
  the ~4.8 KB guest stack.
- **Fix:** `src/recomp/runtime16.c` `stack_safe_fe6e_enter()` intercepts
  `ovl27_2FE6E` in `recomp_enter()` for its exact synthetic call frame and
  performs the identical entry traversal and LIFO post-order elevation updates
  iteratively with a fixed 8192-frame host array; generated C is unchanged and
  caller `SI/DI/BP`/argument cleanup are preserved.  `runtime_report()` reports
  `[STACK] main_ss_min_sp=... limit=... headroom=...` (main-stack samples only;
  guest sound/timer/mouse alternate stacks below `0xC000` excluded).
- **Verification:** new `tools/playtest.py` scenario `uncapped_long_run`
  (90 s Uncapped random world, Enter dismissals, OCR >= 5,000,000,000 years)
  passes fixed: rc=3 watchdog, `[STACK] main_ss_min_sp=E0ED limit=D340
  headroom=3501` (>=256 asserted), late OCR `5663509596.0`, no R6000/R6001,
  `unbalanced=0`, 0 dispatch misses; with the override temporarily disabled
  the same scenario fails at 47.2 s with rc=255, min SP `D31E`, headroom -1,
  R6000/R6001, abnormal termination and missing late snapshot (6 failures).
  `smoke_test.py` `SMOKE OK`; `run_runtime_selftest.py` `ok, 759 checks`;
  `playtest.py --only uncapped_long_run,long_simulation,speed_dates,
  save_load_attempts,menu_titles --jobs 5` all 5 pass.  At Ultra Fast
  (`SIMEARTH_TIME_SCALE=8` acceleration) the same scan path ran at ~3.95B
  years pre-fix with main-stack headroom falling to 1,044 bytes (`SP=D754`),
  confirming the latent overflow is not Uncapped-specific (the host override
  keeps it bounded); normal speeds are unaffected and Uncapped pacing is
  unchanged.

## Known limitations / intentional differences

- Unresolved dynamic far stubs: 4 remain in `recomp_dispatch.c` (3 far + 1
  near per `analysis/lift_report.txt`); none are hit on boot/UI/new-game/save/
  load/quit/snapshot/map-paint/Air Sample paths.  Default missing-resource
  mono/Hercules placeholder runs still log bogus non-code misses (warnings).
- Display Mode E (EGA mode 10h) is the fully validated interactive path.  The
  alternate-mode HAL, lifted drivers, window sizing and real resized-input
  behavior are interactively smoke-tested for E/V/e/M/m/H via
  `tools/mode_window_smoke.py` (Win32 GDI and SDL2), and opt-in Tandy `T` /
  mode 13h `2` passed on Win32 GDI with `--substitute-resources` fallback data
  (SDL2 T/2 not re-run).  Headless `mode_test.py --substitute` also gives clean
  0-miss/0-port fallback frames for all E/V/e/M/m/H/T/2 modes (explicit
  synthetic BIOS-font/blank-tile/placeholder-palette fallback for tdygaIA).
  The reference install lacks `lcegaIA`/`monoIA`/`tdygaIA`, so no alternate
  mode is full-playtested with authentic artwork/fonts.
- Audio: Sound Mode I internal PC speaker plus lightweight synthesis for
  AdLib/SB OPL2 (A/B), Covox AY PSG (C) and Tandy SN76489 (T) through the same
  winmm/SDL2/silent-stub output stream; offline buffer/WAV checks pass, but
  synthesis fidelity is approximate and live hardware/conformance listening is
  not yet done.  No volume/mixer UI.
- Guest INT 08h timer ISR is dispatched at 18.2 Hz and INT 09h keyboard hook
  `1692:071A` is invoked as a hardware IRQ on key events from function
  entries, blocking waits and loop back-edges (`recomp_tick`, default every
  8192 loop iterations; `SIMEARTH_TICK_BUDGET` is a test override).  Dispatch
  remains cooperative on the main thread rather than a separate preemptive
  CPU thread, so instruction-level interrupt latency differs from DOSBox.
- Conformance whole-frame exact match is below 85% on the clean no-game map
  scenarios (`main_map`, `tab_click`) because the no-game terrain map is
  randomized per process; scanline-aligned static UI chrome is 99.85-99.95% on
  all five scenarios (raw exact 97.59-98.33%) with cursor/year-digit overlays
  and the dosbox-automation/Staging font baseline, gated at 98%.  A future
  deterministic seed/new-planet scenario can tighten whole-frame comparison.
- Game data is user-supplied and never tracked; `audit_repo.py` is clean.
