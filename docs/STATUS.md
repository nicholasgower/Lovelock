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
