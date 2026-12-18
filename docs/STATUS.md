# Post-merge integration status

Snapshot taken after merging the five workstream branches into `main`
(`6648d24` irq09, `f453c2c` display, `32226f5` playtest, `03d2ed6`
conformance).

## Completed in this integration step

- Fixed `tools/video_selftest.c` link failure after `video.c` began calling
  `lowmem_read8` / `lowmem_write8` from the IRQ09 virtual low-memory work.
  The standalone video selftest now supplies a 0x500-byte backing store.
- Accepted either Mono EGA mode `0Fh` or `10h` in `tools/mode_test.py`
  (`mode0f` case).  With the virtual BDA populated (`0040:0463=0xD4`) the
  driver picks `10h`; previously an unpopulated BDA produced `0Fh`.  Updated
  the note in `docs/VIDEO.md` accordingly.
- Promoted 16 observed playtest dispatch misses into
  `analysis/lift_misses.txt` (now 86 seeds), re-ran `tools/lift_simearth.py`
  and rebuilt.  Current lift report: 1,326 functions total (1,063 resident +
  263 overlay), 18 chunks, 0 lift errors, 13 unresolved stubs.
- Verified:
  - `py -3.14 tools/run_video_selftest.py` -> 176 checks pass.
  - `py -3.14 tools/mode_test.py` -> all E/V/e/M/m/H/T/2/C/L cases pass.
  - `py -3.14 tools/smoke_test.py` -> passes, 0 misses.
  - `py -3.14 tools/audit_repo.py .` -> clean.

## Open integration issue

`tools/playtest.py` passes on the pre-merge playtest branch but several
click-driven scenarios lose roughly half their clicks after the timer/IRQ
merge:

- `left_controls`: first data-layer click (`data_oceans`) works; later
  clicks on `data_biomes`, `data_cities`, `data_life`, `data_events`, and
  `clim_seaflow` produce only small animation/hover diffs (no map redraw).
  Branch screenshots show the expected data changes.
- `view_icons`: many icon clicks likewise only change the hover/UI by a few
  hundred pixels instead of switching the view.
- Trace evidence: in the merged build a scripted press often ends with
  `[disp] 22C9:0473` (sound timer handler) firing inside the mouse callback
  before the UI handler reaches the later overlay functions (`2BFF9` etc.)
  and the 2048-call redraw burst (`0862:0F22`).  The branch build has no
  INT 08h timer dispatch during the same click and processes every click.
  Merged trace volume is ~30% lower over the same wall time, consistent
  with the timer ISR stealing emulation time under trace.
- Likely causes to investigate next: timer IRQ delivery / reentrancy while
  the mouse callback is executing (including nested `mouse_poll_callbacks`
  from `recomp_enter` inside timer handlers), or simply trace-slowed
  emulation dropping 109 ms synthetic clicks.  Check whether serializing
  IRQ dispatch outside mouse callbacks or lengthening/holding synthetic
  clicks fixes it; do not mask a real game-state bug.

`menu_titles` passes on merged, and the bootstrap/smoke path is healthy.
Right-click/right panel scenario also had one overlay dispatch miss
`[disp] ovl0 MISS 2AD2:109C lin=2BDBC` (62 hits) in `right_buttons`; did
not promote it yet because a zero/placeholder signature was suspected;
re-check before adding.

## Upstream pcrecomp

Branch `agent/lift16-computed-ret` in
`C:\Users\steph\Documents\GitHub\pcrecomp-wt-upstream` contains commits
`ac52170` (`lift16` computed-ret opt-in) and `cecbac4` (`difftest16` code
segment fix).  Not yet merged into active `C:\Users\steph\Documents\pcrecomp`
(`main` at `f7aa4db`).  After merging, update `tools/lift_simearth.py` to use
`Lifter(..., computed_ret=True)` and remove `fix_computed_rets`, then re-lift,
rebuild, and rerun tests.

## Investigation notes: playtest click regression (2026-12-17, uncommitted)

Investigation of the post-merge `tools/playtest.py` click failures.  No source
changes were kept; temporary runtime probes/experiments were reverted and the
clean Release binary rebuilt.

### Reproduction and baseline

- Current `main` (`afe52d2`): `py -3.14 tools/playtest.py --only
  left_controls,view_icons --verbose` reproduces 6 failures:
  `left_controls` fails `data_biomes`, `data_cities`, `data_life`,
  `data_events`, `clim_seaflow` (diffs 578-972 px = cursor movement only);
  `view_icons` fails `geosphere_globe` and several icons only partially redraw.
- Pre-merge baseline `20f676c` was lifted and built in a separate worktree
  (`py -3.14 tools/lift_simearth.py` + `scripts/build.ps1 -Release`): both
  scenarios pass fully (all click diffs ~53k-70k px).  The worktree was
  removed afterwards.

### Root cause found: BDA shift-flag collision at linear 0x417

- In the merged runtime, `lowmem_init()` zeroes `g_low` and virtualizes the
  real-mode BDA, so the BDA keyboard shift-flags word at `0040:0017` (linear
  `0x417`, two bytes `0x417/0x418`) starts as `0x0000`.
- Before the IRQ merge, linear `0x417/0x418` had no hook and read the loaded
  EXE image bytes (`0xFF 0x36`, word `0x36FF`).  The game's keyboard polling
  (`fn_1A26B` / `fn_1A28C`, linear ~`0x1A26B`) executes
  `and word es:[0x417], 0xFFDF` in its main loop (`es = 0` physical addressing),
  turning the leaked image value into `0x36DF` -> low byte `0xDF` (left/right
  Shift, Ctrl, Alt, Scroll, Caps, Insert set).  With virtualized BDA the same
  instruction leaves `0x0000`.
- Empirical temporary override of `g_low[0x417]` at startup (one clean build,
  env-selected value, reverted):
  - `0x00` -> second click fails (diff 578).
  - `0x01` (right Shift) or `0x02` (left Shift) -> passes (biomes diff 69935).
  - `0x04` (Ctrl), `0x08` (Alt), `0x10`, `0x40`, `0x80`, `0x0C`, `0x03` -> pass
    only `0x03`; `0x04/0x08/0x0C/...` fail; high byte `0x418` is not needed
    (`0xDF` with high byte 0 still passes).
- Where the game consumes it: mouse events are queued by `fn_16CC7`/`fn_16D23`
  into the global input event record at `4B2D:0C47`; `fn_16D23` copies the BDA
  word `0040:0017` into record offset +2 (`4B2D:0C49`).  The window/UI event
  handler `fn_1DBB2` (recomp_007.c around the `L_fn_1DBB2_0005F6` path) tests
  `byte es:[0xC49] & 0x03`:
  - nonzero (Shift held) -> `L_fn_1DBB2_0006FD`: handles object/window types
    `6/7/8` through `fn_1F1DE` / `fn_1EB61`;
  - zero -> `L_61C`: checks `byte es:[bx+3] & 0x8`, then record+6 bit `0x2`,
    then normal action path `L_635` (`fn_1A11D` -> `fn_1A02C`/`fn_1986E`,
    `fn_1985D`, toggle object flag `+3 ^= 4`, `fn_1C8BD`, `fn_1A126`).
- Failure pattern in the clean build (shift flags 0): the FIRST left-panel
  data-layer click works (`data_oceans`, `biomes_first` 62580 px, `cities_first`
  62579 px); a SECOND click on a different button does nothing
  (`oceans_biomes` [62582, 578], `biomes_first` then gap 5600 ms still 680 px);
  a second click on the SAME button works (`oceans_oceans` [62582, 78768]);
  `biomes_biomes` second click is 414 px (toggle back to prior view).  This is
  consistent with the plain-click branch not selecting/toggling other buttons
  while the pre-merge build (shift bit set via leaked image bytes) always took
  the Shift branch and happened to satisfy the old playtest expectations.

### Ruled out (all tests on clean builds, then reverted)

- Timer/IRQ reentrancy inside the mouse callback: skipping `timer_irq_poll`
  while `g_mouse_cb_busy` had no effect.
- Guest IF gating: returning from `timer_irq_poll` when `flags & FLAG_IF` is 0
  had no effect.
- Sound/custom timer handler `22C9:0473`: dispatching the timer directly to the
  old game hook `1692:05F0` had no effect.
- Click timing / missed press or release: press and release `[INPUT]` events
  are logged and delivered; extending hold to 300 ms or 600 ms still fails;
  untraced runs fail; snapshots delayed to 7.6 s still show no biomes redraw.
  No-trace and traced runs behave the same.
- Instrumentation overhead confusion: a heavy per-access diagnostic probe
  slowed the run enough that snapshots caught boot/splash animation between
  frames (99018 px diff), which is not a click fix; it was removed.
- Lift/driver dispatch misses: no `[disp] ... MISS` in the failing runs.

### Next steps (not yet implemented)

1. Verify in DOSBox 0.74-3 (reference harness / manual) what a plain left click
   on `(37,157)` (Biomes) does with no Shift held, and confirm the expected BDA
   shift-flags state; decide whether the real game uses plain click vs
   Shift+click semantics for these controls (the old playtest passed only with
   leaked shift bits set, so its expectations may need correction).
2. If plain click is expected to work, debug the normal-click path
   (`fn_1E2E9`/`fn_1DBB2` `L_635` and the `es:[bx+3] & 8` / record+6 bit `0x2`
   conditions) with BDA shift flags = 0: likely a mouse event field convention
   (event/button/state bits in `4B2D:0C47`, e.g. record +6 = CF60 =
   `(event_mask << 8) | buttons`, or release-event handling) differs from the
   real INT 33h callback contract.
3. Do not mask this by re-seeding `g_low[0x417]` with 0xDF/Shift bits unless
   DOSBox reference confirms the game expects those bits; that would preserve
   the leaked-image quirk rather than faithful BDA behavior.
4. After fixing, rerun `tools/playtest.py` (all scenarios) and
   `tools/conformance.py` on Windows, and update this file + `docs/PLAYTEST.md`.

## Remaining roadmap work

- Resolve the post-merge playtest click regression above.
- Re-run full `tools/playtest.py` (remaining scenarios) and Windows
  `tools/conformance.py` after the fix.
- Address the known conformance rendering findings documented in
  `docs/CONFORMANCE.md`: blank/garbled top menu/title/status text, blank
  Help dialog, Atmosphere tab white/garbled diagram, second Enter not closing
  Help in recomp.
- Re-verify MSVC Release, CMake, SDL2/MSYS2 builds and commit final docs
  integration.
