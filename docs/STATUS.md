# SimEarthRecomp — status snapshot

Date: 2026-12-18.  Supersedes the earlier post-merge investigation notes; the
old BDA shift-flag / click investigation is historical (DOSBox comparison
showed the "no-op" left controls are expected on the no-game screen).

## Delivered and verified

- **Lift:** 1,551 lifted functions (1,252 resident + 299 overlay), 21 chunks,
  78 overlay thunks overridden, 0 lift errors, 5 unresolved dynamic far stubs
  (never hit on tested paths).  Seed list in `analysis/lift_misses.txt`
  (includes `26212`/`2444:1DD2` from Save As OVERWRITE No and
  `2812B`/`27DA7`/`0E086` from Windows -> Globe).
  Overlay switch jump tables lift to internal `switch` arms
  (`tools/test_lift_tables.py` covers the driver fix).
- **Runtime / boot:** lifted MSC CRT startup, overlay manager, config/resource
  validation/loading, EGA mode 10h planar video, keyboard/mouse callbacks,
  timer IRQ, animated splash, Help, menus, tabs and panels.
- **Rendering/text:** BIOS `INT 10h AH=11h AL=30h` font info with embedded IBM
  VGA 8x8/8x14/8x16 ROM glyphs (`src/recomp/bios_font.h`); menu/title/status/
  help/dialog/diagram text renders correctly and matches DOSBox layout.
- **UI / gameplay flows (18-scenario parallel playtest suite, all passing in
  ~56 s with 8 workers):**
  New Planet setup + copy-protection auto-answer, all 8 built-in scenario
  planets, Experimental/Average/Hard/Easy toggles, Simulation start, Save
  Planet, Save As (`alt.pla`), Save As Cancel/OVERWRITE No/Yes (`save_as_edges`),
  Load Planet, PCX Snapshot one/four plus Cancel/auto-number/collision-delete
  (`snapshot_edges`), in-game left-panel/tool control sweep, and clean
  File -> Quit exit 0.
- **Copy protection:** public Appendix C Venus/Earth/Mars fact table embedded
  in `runtime16.c`; auto-fills the guest answer at the `fn_261CC` comparison,
  so empty Continue works on pre-patched and unmodified EXE copies.
- **DOS file I/O + error handling:** create/open/read/write/seek/close/delete/
  chdir/find-first/find-next; unbuffered writes and close-all-on-exit so saves
  keep their tail bytes; writes/deletes stay in cwd and never touch the
  original game directory; write-intent `AH=3Dh` opens never fall back into
  the game dir (read-only fallback only for plain `O_RDWR` resource opens);
  pre-boot validation rejects missing/truncated EXE/OVL/DAT/NDX with clear
  errors and overlong/oversized `SIMEARTH.CFG` tokens/files with `[CFG] ERROR`
  instead of a guest spin; guest DOS exit codes propagate to host status.
  `tools/error_config_test.py` covers 72 config/resource/read-only-save/
  guest-delete-isolation edge cases.
- **Real interactive windows (Win32 GDI + MSYS2 SDL2):**
  - message pump runs from `recomp_enter` so guest modal menu/header loops no
    longer freeze real mouse input (`tools/real_mouse_smoke.py`);
  - raw mouse edge snapshots preserve zero-delay press/release clicks
    (`src/main.c`), SDL streaming texture is recreated on size changes;
  - `tools/real_window_smoke.py` drives real OS keyboard/mouse through save
    typing, Quit/Discard, Load, resize/remap, modal WM_CLOSE and close button
    on both builds (4/4 scenarios, 0 misses, clean exit 0; default 4x guest
    timer clock cuts each build from ~42 s to ~23 s).
- **Display modes:** default `E` validates; promoted misses make `V` (mode 12)
  and Lores `e` clean; with temporary `--substitute` resources, mono/Hercules
  `M`/`m`/`H` run with 0 misses.  The original install lacks `lcegaIA`,
  `monoIA` and `tdygaIA`; missing-resource mono paths log expected warnings.
  Details in `docs/VIDEO.md`.
- **Audio:** Sound Mode I internal PC speaker is synthesized (winmm on Windows,
  SDL2 callback on non-Windows SDL2 builds, silent stub otherwise).  Sound
  modes `I/N/A/B/C/T` are accepted; AdLib/SB, Covox and Tandy timer ISRs and
  probe/register port stubs run cleanly (`tools/audio_test.py`, 14/14 pass),
  but only Mode I is synthesized.  Details in `docs/AUDIO.md`.
- **Portability / Linux/WSL2:** WSL2 Ubuntu 24.04 SDL2 and no-SDL smoke pass;
  live WSLg X11/Wayland windowed runs and PulseAudio/dummy/ALSA-fallback audio
  paths verified; audio backend reporting persists through clean shutdown.
- **INT 09h keyboard IRQs / loop-back polling:** virtual IVT/BDA own the real
  low-memory vectors and keyboard ring; key events invoke the guest-installed
  hook `1692:071A` with a real FLAGS/CS/IP frame, PIC EOI accounting and the
  handler's chain to built-in `F000:E009` (shift flags + BDA key insertion,
  hotkey flush).  `RECOMP_IRQ` enables `recomp_tick()` on lifted loop
  back-edges (default 8192 iterations, test override
  `SIMEARTH_TICK_BUDGET`) so timer/keyboard IRQs and `platform_ui_poll` keep
  running inside guest spin-waits, in addition to function-entry/blocking-wait
  polling.  `keyboard_events` and `int09_async` verify guest-hook IRQ09
  events (20 and 44), loop-tick delivery (`src=tick`/`kbd_from_tick`), consistent BDA
  accounting, exact EOI coverage (`pic_eoi`, `eoi_auto=0`), `unbalanced=0`,
  and 0 misses.
- **Semantic docs prep (Phase 6.1 partial):** `analysis/semantic_symbols.toml`
  curated catalog (88 functions = 60 resident + 28 overlay, 32 data/global
  entries, 22 host hook points, 10 modules) covering startup/CRT, overlay
  manager/thunks/descriptors, config/CLI, DOS/CRT helpers, virtual IVT/BDA/timer
  state, display drivers and video HAL, keyboard/mouse/cursor, all four sound
  timer ISRs plus init/probe helpers, copy protection/New Planet/UI, documented
  save/load/snapshot anchors, and simulation timer/scenario arms;
  `docs/MODULES.md` feature map with calling conventions, safe hook points vs
  internal helpers and open questions; `tools/check_symbols.py` validates all
  catalog entries against generated dispatch/prototypes and lift report
  (88/88 functions, 78/78 thunks, 41 lift-extent sizes, 22/22 host symbols)
  and now also validates the emitted generated metadata (`recomp_symbols.h/.c`)
  plus runtime-referenced symbol constants, with game-free negative/positive
  `--selftest` drift cases.  `tools/lift_simearth.py` emits deterministic
  `recomp_symbols.h/.c` (120 symbols in 10 modules: stable `SIMEARTH_SYM_*`/
  `RECOMP_SYM_*` constants, module/symbol metadata tables and linear/seg:off/
  overlay/id/module lookup helpers) and `runtime16.c` uses those constants for
  MZ entry state, overlay descriptors and copy-protection identities with
  identical behavior.  Remaining 6.1 items: opt-in hook layer, pilot
  enhancements, broader generated drift checks, and planet/UI/save-state
  catalog layout work.
- **Guest ABI and save contract:** `docs/GUEST_ABI.md` documents the lifted
  CPU/memory model, calling/return conventions, interrupt/port/video/audio
  boundaries, ownership and safe host hook points/limitations;
  `docs/SAVE_FORMAT.md` documents the `.pla` 128-byte header + table-directed
  body chunks (100 records, 40,987 bytes), `.pcx` snapshot numbering/format,
  and compatibility caveats.  `tools/save_format.py` is a read-only
  validator/inspector (`--exe`, `--pcx`, `--selftest`) verified against a
  scripted 40,987-byte `test.pla` and one/four-file snapshot PCX outputs.
- **Verification tools:** `smoke_test.py`, `playtest.py` (19 scenarios),
  `real_mouse_smoke.py`, `real_window_smoke.py`, `error_config_test.py`,
  `audio_test.py`, `mode_test.py`, `run_video_selftest.py`,
  `test_lift_tables.py`, `check_symbols.py` (after lift; `--selftest`
  game-free), `save_format.py`, `run_runtime_selftest.py` (531 game-free
  DOS/BIOS/mouse/video/timer/symbol-metadata runtime checks, MSVC + MSYS2
  gcc), `conformance.py` (5 DOSBox scenarios, issues none), `audit_repo.py`.
  pcrecomp `cpu_selftest` 217/217 and difftest16 146/146.
- **Upstream pcrecomp:** computed-ret opt-in and difftest16 `_CODE_SEG` fixes
  are in local pcrecomp main and consumed by `tools/lift_simearth.py`.

## Still open / limitations

- Physical Linux desktop/GPU/audio hardware validation and macOS runtime
  validation (WSLg virtual X11/Wayland/PulseAudio and dummy drivers only;
  audible output not listened to).
- Audio synthesis for AdLib/Sound Blaster/Covox/Tandy (drivers boot and run
  their ISRs on port stubs, but output is silent); no volume/mixer controls.
- Alternate display modes lack their resource files in the reference install
  (`lcegaIA`/`monoIA`/`tdygaIA`); HAL/driver paths are smoke-tested, not full
  playthroughs or interactive resolution tests.
- Deeper gameplay effects of every tool/toggle/palette choice, detailed
  climate/biology/civilization controls, Save As write-error dialogs,
  snapshot numbering beyond `snap2` write-error dialogs, non-US/shifted
  keyboard layouts, and DPI-aware window sizing.  (Save As Cancel/OVERWRITE
  No/Yes and Snapshot Cancel/auto-number/collision-delete are now scripted in
  `playtest.py`; guest-initiated delete isolation is scripted in
  `error_config_test.py`.)
- Interrupts are cooperative on the main thread (function entries and
  loop back-edges, not a separate preemptive CPU thread); instruction-level
  latency still differs from DOSBox.
- Deterministic save/state differential and whole-frame conformance threshold
  (no-game terrain is randomized; static chrome matches strongly).
- Phase 6.1 remaining work: semantic catalog is a curated high-value subset
  (~88 of 1,387 lifted functions) and still lacks planet/UI/save in-memory state
  layouts and the 99-chunk `.pla` serializer/field mapping; emitted symbol
  metadata is in place (`recomp_symbols.h/.c`), but the opt-in
  `enhancements.c/.h` hook layer, pilot off-by-default enhancements and
  remaining generated drift checks are unimplemented.
- Public CI cannot lift/build/smoke without user-supplied game files.  Hosted
  `repo-hygiene.yml` runs game-free syntax, lift-table/video selftests, audit
  and packaging dry run; `scripts/verify_release.ps1`,
  `scripts/package_release.ps1`, `docs/RELEASE.md` and the manual self-hosted
  `release-verify-selfhosted.yml` document/implement local or self-hosted full
  verification with user-supplied game files (version 0.3.0, no public tag).
