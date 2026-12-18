# Changelog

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
- Guest INT 09h keyboard ISR is polled via INT 16h/33h rather than dispatched
  asynchronously; INT 08h timer IRQ is dispatched.
- Broader manual QA across all built-in scenario planets, Experimental mode,
  every tool and save-as/snapshot/edge cases remains.
- 10 unresolved dynamic far stubs remain in the dispatch table (not hit on
  tested paths).
