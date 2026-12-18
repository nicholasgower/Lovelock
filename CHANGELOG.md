# Changelog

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
- 11 unresolved dynamic far stubs remain in the dispatch table (not hit on
  tested paths).
