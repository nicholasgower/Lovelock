# Guest interrupt / vector model and INT 08h / INT 09h hooks

Derived from the lifted image at `1692:...` (linear base `0x16920`) and the
runtime in `src/recomp/runtime16.c`.  The guest installs real-mode interrupt
hooks at startup and later rewrites the IVT directly from its sound driver, so
the runtime models the real-mode low-memory interrupt/BIOS area instead of a
private vector array.

## 1. Virtual real-mode IVT and BDA

The MZ module is loaded flat at segment 0 in this host (relocations add 0), so
image bytes occupy linear `0x00000..`; the physical IVT (`0000:0000..03FF`) and
BDA (`0040:0000..04FF`) overlap the loaded image.  Guest data accesses through
`RECOMP_MEM_HOOK` (`recomp_mem_read8` / `recomp_mem_write8` in `video.c`) are
redirected to a 0x500-byte backing store (`g_low`) for `addr < 0x500`:

- `0x000..0x3FF`: a real 256-entry far-pointer IVT.  INT 21h/25h (set vector)
  and INT 21h/35h (get vector) read/write this table, and direct guest accesses
  such as the sound driver's `mov ds,0; mov [0x20],bx; mov [0x22],cs` are seen
  by the runtime.  Default vectors are built-in ROM stubs at segment `0xF000`,
  offset `0xE000 + vector` (e.g. `F000:E008` for INT 08h, `F000:E009` for
  INT 09h).
- `0x400..0x4FF`: BDA keyboard state and timer tick.  `bda_kbd.h` initializes
  the 16-word ring at `0040:001E` with head/tail `001A/001C` and bounds
  `0080/0082`; `0040:0417` holds shift flags, `0040:046C` the tick dword.
  The host tick thread updates ticks through `runtime_set_bda_ticks()` rather
  than overwriting image bytes directly.
- `runtime_dispatch_builtin(cpu, seg, off)` is called by the generated
  `recomp_dispatch()` before lifted-code lookup.  A guest far call/jmp chain
  to a saved `F000:E0xx` vector enters the matching built-in behavior.  For
  INT 09h the built-in old-BIOS handler updates modifier flags in `0040:0417`
  and pushes make codes into the BDA ring; for INT 08h it is a no-op (ticks are
  host-timed); other emulated vectors route to the normal built-in service.
  The built-in returns through an interrupt frame (`iret` semantics).

## 2. Interrupt frames, `iret`, and chaining

`tools/lift_simearth.py` now enables `lifter.iret_frame = True`, so lifted
`iret` instructions pop `IP, CS, FLAGS` (`cpu->ret_ip`, `sp += 2`, `popf`)
instead of being emitted as a bare C `return`.  Hardware IRQs are invoked with
a real frame pushed on the guest stack (`FLAGS`, `CS`, `0xFFFF` sentinel IP):

- `irq_invoke(cpu, vec)` saves the complete CPU state, pushes the frame, clears
  IF for handler entry, dispatches the vector (guest handler or built-in), and
  restores the saved CPU state afterward.  Register/memory side effects of the
  handler persist; CPU flags/registers are restored as an interrupt return
  would leave them.  The guest stack is balanced when the handler/chain ends in
  `iret` or consumes the frame through a built-in vector.
- A guest handler that ends in a far jump/call to its saved old vector still
  works: the old `F000:E0xx` entry is intercepted, performs its ROM action
  (e.g. BDA key insertion), and consumes the frame.  A chain of handlers
  (`sound timer handler -> game timer hook -> built-in old INT 08h`) returns
  cleanly through the generated C dispatch stack.
- Software `INT nn` execution (`int_handler`) looks up the virtual IVT.  A
  built-in vector runs the runtime service directly; a guest-installed vector
  gets a software interrupt frame and is dispatched to lifted code.  For
  example CRT sets vector 00 to `2444:00E1`, and INT 24h to `2444:229B`; they
  are stored in the IVT and visible through `AH=35h`/direct reads.  Direct
  software INT dispatch currently does not rewrite the guest's saved return
  IP/CS (a `0xFFFF` sentinel stands in for the return offset; handler IRET
  frames are consumed normally).

## 3. Game interrupt handlers

### INT 08h timer hook (`1692:05F0` = linear `0x16F10`)

Installed at startup via INT 21h/AH=25h.  It increments the game's timer words
`CS:0121/0127/0129`, services animation/simulation timers, and at the end
`jmp far cs:[0x11D]` to the old vector.  It is dispatched at the BIOS 18.2 Hz
rate from `timer_irq_poll()` on lifted-function entry (`recomp_enter`), guarded
by `g_timer_irq_busy`.

### Sound driver timer handler (`22C9:0473` = linear `0x23103`)

The game's sound/timer driver in `fn_22C80` writes IVT vector 8 directly
(`0000:0020/0022`) to its own handler and saves the previous `1692:05F0` in
`CS:000A/000C`.  With the virtual IVT this direct write is honored: the timer
IRQ now enters `22C9:0473`, which handles sound/PIT state and jumps through
`cs:[0x0A]` to the original `1692:05F0` hook, which in turn chains to the
built-in `F000:E008`.  `0x23103` and its shared branch arms are lifted/promoted
so the chain has no dispatch misses.

### INT 09h keyboard hook (`1692:071A` = linear `0x1703A`)

Installed at startup via INT 21h/AH=25h, saving the old vector in
`CS:0119/011B`.  The handler is enabled/disabled by the game's input screens
(`CS:0123`; `fn_17399` sets the per-scancode table at `DS:95C3..` to 0x80, and
`fn_1736D` disables it), with a reentrancy flag at `CS:012B`.  That table holds the
up (0x80) or down (0) state of each key and is used to ignore repeats; it does not
say which keys are hotkeys.

When enabled it reads the raw scancode from port `0x60` (`in al,0x60`, now fed
from the injected event), calls `fn_17089` to handle the scancode, then does
`pushf; lcall cs:[0x119]` to chain to the old BIOS vector.  If `fn_17089`
returns CF=0 (hotkey recognized: arrows, Home/End/PgUp/PgDn, Insert/Delete,
keypad 5, Space, F1, Ctrl+P, Ctrl+A, Ctrl+Z, keypad + and - via the 18 scancodes
at `DS:9643` and the jump table at `DS:9654`), the handler flushes the BDA ring (`0040:001C = 0040:001A`); if CF=1
(unhandled key) the BDA key pushed by the built-in old vector remains for
INT 16h.  This is exactly the PC behavior: hotkeys are consumed by the game
hook, normal characters/Enter pass through to INT 16h.

The runtime delivers keyboard events as hardware INT 09h IRQs through the
shared `runtime_service_polls()` path.  It is called at
lifted-function entry (`recomp_enter_site`: every 16 calls, and always for
functions with a host hook, which include the ones wait loops spin on;
`SIMEARTH_ENTER_POLL=<n>` is a test override), from `recomp_tick()` on lifted loop back-edges
(`RECOMP_TICK(cpu)` emitted by lift16; enabled by defining `RECOMP_IRQ` in both
Win32 and CMake builds, budget 8192 iterations, re-armed in `recomp_tick`;
`SIMEARTH_TICK_BUDGET=<n>` is a test override), and directly when a blocking
keyboard read, INT 16h peek or DOS AH=0Bh needs a key.  The poll order is
`platform_ui_poll` (window message pump), timer IRQ, mouse callback, keyboard
IRQ.  A reentrancy guard suppresses nested polling while an IRQ handler runs,
so guest handlers cannot recursively inject events into themselves.  The same
loop-back hook keeps the interactive window message pump alive during guest
spin-wait loops that stay inside one lifted function.

Idle CPU throttle (DOS-era spin-waits on the timer/input otherwise saturate
one host core — measured ~98% of one core, ~4% in Task Manager on a
24-thread host): two streak-gated 1 ms sleeps in `runtime16.c`, chunk from
`SIMEARTH_IDLE_SLEEP_MS` (default 1, `0` disables; compiled out of the
runtime selftest's fake-clock build). (1) `fn_1AF13` main-loop waits
(caller `SEG_0D85`): after 32 consecutive not-due polls for the same
saved/delay pair, sleep one chunk then service IRQs via `recomp_tick`.
(2) INT 16h `AH=01/11` key checks: after 128 consecutive empty (`ZF=1`)
checks (reset on key-found or any `fn_1AF13` due, i.e. a sim-step boundary),
sleep out to 1 ms spacing and service via `recomp_tick`. The gates keep
sim-step-internal polls/waits (dozens per step) from sleeping, so pacing is
untouched (`speed_dates`/`long_simulation` guard this); deliberately no
sleep in `recomp_tick` itself, which would cap the guest back-edge rate and
slow compute paths (planet generation, sound init under
`SIMEARTH_TICK_BUDGET=1`). Measured headless after: title ~2.9% of one
core, main-map idle ~3.4%.  Uncapped speed mode (`DGROUP:0D32=5`, see
MENU_SPEED.md) bypasses both sleeps entirely and pins one core by design.

- `irq_invoke()` pushes a real-mode interrupt frame (`FLAGS`, `CS`, sentinel
  `IP=0xFFFF`), clears IF, dispatches the guest IVT vector or built-in
  handler, and restores the caller's CPU state.  It checks the guest SP after
  the handler consumes the frame (`unbalanced=0` in the report; a warning is
  traced if not).  The guest hook's `iret` or its far-call/jump chain to the
  saved built-in `F000:E009` consumes the frame exactly once.
- Master-PIC EOI is modeled for the IRQ0/IRQ1 handlers: a guest `out 0x20`
  OCW2 EOI (the sound timer handler writes `0x20`) or the built-in old BIOS
  vector acknowledges the current dispatch once (`pic_eoi`); if a handler
  omits EOI the runtime auto-acknowledges after return (`eoi_auto`) so later
  IRQs cannot wedge.  Both are reported in the final `[IRQ]` line.
- Host input is normalized to BIOS AX form `scan<<8 | ascii`; releases are
  encoded as `(scan | 0x80) << 8`.  Scripted `SIMEARTH_KEYS` events become a
  make followed by a synthetic break after `SIMEARTH_KEY_HOLD` ms (default 50,
  clamped to half the period for short periods).  SDL2/Win32 key-up events
  produce real break events.  Real Win32/SDL2 input pairs the physical PC
  set-1 scan code with the host layout/Shift/Caps/AltGr translated text
  converted to CP437 (`src/recomp/keymap.h`); an optional read-only host
  keymap (`--keymap`/`SIMEARTH_KEYMAP`/prefs) can replace the whole guest AX
  word per physical host key, while scripted AX words bypass it.  See
  `docs/QOL.md` for the syntax and trace lines.
- `port_in8(0x60)` returns the current injected scancode so the guest handler
  sees the same byte a real 8042 would present.
- Built-in BDA insertion gives INT 16h and DOS console reads one consistent
  keyboard ring; INT 16h AH=00/01/10/11 pop/peek the ring, AH=02/12 return BDA
  shift state.  `SIMEARTH_KEY_PERIOD` still controls scripted key cadence.
- Trace lines include the poll origin, e.g.
  `[IRQ09] make scan=1C ascii=0D vec=1692:071A src=tick` (sources: `enter`,
  `tick`, `block`, `wait`, `int16`, `dos`), and the final summary is
  `[IRQ] timer_dispatches=... kbd_events=... make=... break=... to_bios=...
  consumed=... kbd_from_tick=... tick_polls=... pic_eoi=... eoi_auto=...
  unbalanced=...`.  `runtime_report()` also prints
  `[STACK] main_ss_min_sp=<hex> limit=<hex> headroom=<bytes>` tracking the
  lowest main-stack SP (`SS=0x5169`, `SP >= 0xC000`, excluding the guest's
  separate sound/timer/mouse alternate stacks at `5169:B272`/`95B2`/`92B2`)
  relative to the `_chkstk` limit word `DGROUP:B652` (`0xD340`).

## 4. Lift changes and counts

Historical counts from this IRQ workstream (current totals are in
`analysis/lift_report.txt` / `AGENTS.md`): `analysis/lift_misses.txt` includes
the INT 09h hook `0x1703A`, the sound timer handler `0x23103`, the INT 09h
hotkey jump-table arms `0x1712E` .. `0x172EF` (and shared branch blocks
`0x1719C`, `0x17204`).  Result after a clean lift at that time:

- 1,118 resident entries, 263 overlay entries; lifted resident 1,040 +
  overlay 263 = **1,303 functions** (was 1,281), 18 chunks (was 17), 0 lift
  errors, same 13 unresolved far stubs.
- `analysis/lift_report.txt` is regenerated and lists the promoted entries.

## 5. Verification

Commands run in this worktree (Windows, MSVC Release):

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
```

Results:

- Smoke test passes (`SMOKE OK`, 640x350, 13 colours, 5,397 non-black
  samples), 0 dispatch misses, 0 unhandled DOS/BIOS/mouse/vector services,
  no stack overflow; Sound Mode I speaker init still visible in trace
  (`[PIT] port61=23`, `ch2 divisor=4096`) and the sound timer handler now also
  programs PIT channel 2 during music/animation.
- Idle 5 s run: 89 timer dispatches, no keyboard events, 4 distinct snapshots
  across seconds (animation/timer state advancing), 0 misses/unhandled.
- Scripted 5 s run with `1c0d` (Enter), arrow/Home/End/PgUp/PgDn/Insert/Space/
  F1/nav/letter keys (`SIMEARTH_KEYS`, period 300 ms, hold 60 ms) and the tab
  mouse click: 31 keyboard IRQ events (16 make, 15 break), 11 consumed by the
  game hotkey hook, 5 passed to the BIOS buffer (Enter etc.), mouse callback
  `1692:0483` invoked twice, 4 distinct snapshots, 0 misses/unhandled.
  Trace shows `[IRQ09] ... vec=1692:071A`, `22C9:0473 -> (resident)`,
  `1692:05F0 -> (resident)`, `1692:0483 -> (resident)` and the hotkey arm
  dispatches (`1692:08B2`, `1692:08C9`, `1692:0906`, ...).
- `py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .` remains
  clean.

### Loop back-edge asynchronous dispatch verification (2026-12-18)

`RECOMP_IRQ` is now defined by `CMakeLists.txt` and `scripts/build.ps1` so
lifted loop back-edges reach `recomp_tick()`; `runtime_service_polls()` also
runs `platform_ui_poll()` from there.  Current results (Windows MSVC Release):

- `tools/smoke_test.py`: `SMOKE OK`; scripted Enter logs
  `[IRQ09] make scan=1C ascii=0D vec=1692:071A src=enter` plus its break;
  summary `timer_dispatches=72 kbd_events=2 make=1 break=1 to_bios=1
  consumed=0 kbd_from_tick=0 tick_polls=1542 pic_eoi=74 eoi_auto=0
  unbalanced=0`, 0 dispatch misses/unhandled services/ports.
- `tools/playtest.py --jobs 8`: 18/18 scenarios passed at that intermediate point (~56 s; current suite is 33 scenarios in ~100 s).
  `keyboard_events` (10 keys, 20 IRQ09 events) reports `make=10` with
  `to_bios=8 consumed=2`, `pic_eoi=201`, `unbalanced=0`, all events
  dispatched to guest hook `1692:071A`.
- New `int09_async` scenario runs with `SIMEARTH_TICK_BUDGET=1` and keys timed
  during idle guest loops (Enter x2 + 20 non-command keys): 44 IRQ09 events,
  12-14 delivered through `src=tick` (`kbd_from_tick` matches, `tick_polls`
  ~43-44M), `to_bios=16 consumed=6`, `pic_eoi=188` (= 44 keyboard + 144 timer
  IRQs), `eoi_auto=0`, `unbalanced=0`, 0 misses/unhandled; map unchanged by
  non-command keys (diff ~183 px).
- EOI accounting matches every IRQ dispatch (sound timer handler writes
  `out 0x20,0x20`; keyboard handler chains to built-in `F000:E009` which
  acknowledges), with no auto-EOI needed on normal paths.

## 6. Remaining limits / intentional differences

- Hardware interrupts are dispatched cooperatively on the main thread at
  lifted-function boundaries (`recomp_enter_site`, every 16 calls), every 8192 loop back-edges
  (`recomp_tick`, overridable with `SIMEARTH_TICK_BUDGET` for tests), and
  blocking input waits; this is not a separate preemptive CPU thread, so
  instruction-level latency still differs from DOSBox.  Nested IRQ polling is
  suppressed while a handler runs.  This matches the existing timer/mouse
  model.
- Keys enter through host normalization to `scan<<8|ascii`; scripted keys use
  their explicit AX word (bare scans get ASCII 0), typematic repeat, and `E0`
  extended prefixes are not synthesized (SDL/Win32 arrow/function keys use
  their single-byte scan codes).  Scripted presses are always followed by a
  synthetic break after the hold interval; real window keys use their physical
  set-1 scan plus layout-translated CP437 text and a matching release, with an
  optional host keymap (docs/QOL.md).
- BDA/IVT are virtualized up to linear `0x4FF`; there is no full guest BIOS
  ROM.  Built-in vectors only implement the services this game uses/chains.
- Non-Windows builds now have the same SDL2 audio callback (PC speaker plus
  OPL2/AY/SN76489 synthesis) and a silent stub only without SDL2; WSLg
  X11/Wayland and PulseAudio monitor capture were validated separately
  (`docs/TESTING.md`).  The loop back-edge IRQ workstream results above were
  verified on the Windows MSVC build.
