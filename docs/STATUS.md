# SimEarthRecomp — status snapshot

Date: 2026-12-18.  This supersedes the earlier post-merge investigation notes;
the old BDA shift-flag / click investigation is historical (DOSBox comparison
showed the "no-op" left controls are expected on the no-game screen).

## Delivered and verified

- **Lift:** 1,366 lifted functions (1,082 resident + 284 overlay), 19 chunks,
  78 overlay thunks overridden, 0 lift errors, 10 unresolved dynamic far stubs
  (never hit on tested paths).  Seed list in `analysis/lift_misses.txt`.
- **Runtime / boot:** lifted MSC CRT startup, overlay manager, config/resource
  loading, EGA mode 10h planar video, keyboard/mouse callbacks, timer IRQ,
  animated splash, help dialog, main map, menu dropdowns, tabs and panels.
  Overlay switch jump tables are lifted to internal `switch` arms (fixed
  `jump_tables` data-base/partial-bound/embedded-table handling), removing the
  Aquarium/Stag/Cambrian/Earth/Mars/Venus/Daisyworld initialization crashes.
- **Rendering/text:** implemented BIOS `INT 10h AH=11h AL=30h` ROM font info
  with embedded IBM VGA 8x8/8x14/8x16 glyph tables (`src/recomp/bios_font.h`);
  menu/title/status/help/diagram text renders correctly and matches DOSBox.
- **New game flow:** File -> New Planet -> copy-protection prompt ->
  Easy/Random -> Geologic -> Begin -> intro -> running simulation.
- **Copy protection:** `runtime16.c` embeds the public Appendix C planetary
  fact table and auto-fills the answer at the `fn_261CC` comparison, so empty
  Continue works on unmodified as well as pre-patched EXE copies.
- **Save/load/exit:** File -> Save Planet writes a complete 40,987-byte
  `test.pla` in the process cwd (unbuffered writes and DOS-handle close on
  termination); File -> Load Planet lists/opens it and resumes the simulation;
  File -> Quit exits through DOS with code 0.
- **DOS file services:** INT 21h create/open/read/write/seek/close/delete/
  chdir/find-first/find-next with DTA records; writes and deletes never touch
  the original game directory.
- **Playtest suite:** `tools/playtest.py` 12 scenarios pass, including New
  Planet, all 8 built-in scenario planets, Experimental/Average/Hard/Easy
  controls, Save/Load round-trip and clean Quit flows.
- **Conformance harness:** `tools/conformance.py` runs four DOSBox-reference
  scenarios; all recomp logs report no issues after promoting `27180`.
  Whole-frame exact match is 64–79% because the no-game terrain map is
  randomized per process; static UI chrome matches 80–99% (bottom 99%,
  left 92.7%).  Details in `docs/CONFORMANCE.md`.
- **Portability/audio:** Windows MSVC Release + Win32 window; MSYS2 gcc SDL2
  window; WSL2 Ubuntu 24.04 SDL2/no-SDL2 headless smoke plus live WSLg
  windowed X11/Wayland runs and SDL2 PC-speaker audio over PulseAudio
  (`[AUDIO] backend=sdl2 driver=pulseaudio`), dummy/headless audio, and
  silent stub; PIT/speaker model.  Details in `docs/TESTING.md`.
- **Selftests:** `video_selftest` 176 checks, `mode_test.py` all E/V/e/M/m/H/
  T/2/C/L cases pass (alternate modes may log known dispatch misses), smoke
  test passes with 0 misses, `audit_repo.py` clean, pcrecomp `cpu_selftest`
  217/217, difftest16 entry slice 146/146 agree after upstream fixes.
- **Upstream pcrecomp:** computed-ret opt-in and difftest16 `_CODE_SEG` fixes
  merged into local pcrecomp main and consumed by `tools/lift_simearth.py`
  (`computed_ret=True`, no local computed-ret post-pass).

## Still open / limitations

- Physical Linux desktop/GPU/audio hardware validation and macOS validation
  (WSLg virtual X11/Wayland display and PulseAudio RDP Sink verified; audible
  output and physical devices not validated).
- Sound modes other than internal PC speaker (AdLib/Sound Blaster/Covox).
- Alternate display modes are HAL-tested but not full playtests and some
  unsupported-mode code paths still log dispatch misses.
- Guest INT 09h keyboard ISR asynchronous dispatch (INT 08h timer is
  dispatched; observed keyboard paths poll INT 16h/33h).
- Broader manual QA across all gameplay tools/layers, Save As/Snapshot, error
  and edge-case dialogs, and interactive window input.
- Reproducible CI with user-supplied game files cannot run on public hosted
  runners without those files; see `CHANGELOG.md` / README for fresh-clone
  local verification.
