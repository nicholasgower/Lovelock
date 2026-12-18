# SimEarthRecomp — sound modes and audio findings

This note documents `SIMEARTH.CFG` sound-mode parsing, the Maxis/Covox sound
library's mode dispatch and hardware ports in the DOS executable, what
`src/recomp/audio.c` currently implements, and the remaining audio gaps.
The default **Sound Mode I** PC-speaker path is unchanged.

## 1. Config parsing and accepted letters

`SIMEARTH.CFG` is parsed by resident function `fn_03BD3` (the same routine
that parses `Display Mode`; see `docs/VIDEO.md`).  The sound-mode character is
read into a stack byte, then `fn_03BD3` loads `ES = word DS:[0xC416]` and
stores a small word at `ES:0008`.  In the loaded image the global at
`DS:0xC416` holds segment `0x22C9`, so the sound-mode selector lives at
`22C9:0008` (linear `0x22C98`) inside the sound-library segment.

Command-line parser `fn_037E4` implements the same `/s<letter>` mapping.  Its
usage string in the EXE (file offset `0x5770C`, image linear `0x5250C`) is:

```
USAGE: SimEarth [/d{EeTHMm2V}] [/s{NABCI}]
```

The parser accepts **upper and lower case** letters.  The complete accepted
set and the stored mode word are:

| CFG letter | Mode word (`22C9:0008`) | Selected hardware / path |
|------------|--------------------------|--------------------------|
| `I` / `i` | `0` | Internal PC speaker (`IBM internal`) |
| `A` / `a` | `1` | AdLib OPL2 at `0x388`/`0x389` |
| `B` / `b` | `1` | Sound Blaster: same OPL2 path as `A` in this build |
| `C` / `c` | `2` | Covox Sound Master AY PSG at `0x220`/`0x240`/`0x280`/`0x2C0` |
| `T` / `t` | `3` | Tandy SN76489 at port `0xC0` |
| `N` / `n` | `0xFFFF` (`-1`) | No sound / silent |
| anything else | rejected | prints `Bad sound mode in configuration file` and exits |

Notes from the code:

- `T`/`t` is accepted by both parsers even though the `USAGE:` string only
  lists `{NABCI}`; the archived SimEarth README also lists `/st Tandy` and
  `/sb Soundblaster`.
- `A` and `B` store the **same** mode word `1`, so this executable has one
  AdLib/Sound Blaster driver path.  The sound library never touches Sound
  Blaster DSP/DAC reset ports (`0x226`, `0x22A`, `0x22C`, `0x22E`); mode `B`
  is FM-only OPL2 in this build.
- The invalid-mode message string is at file offset `0x5783A` (image linear
  `0x5263A`).  The Covox copyright string
  `Covox Sound Libraries, Copyright 1989 Covox Inc.` is at file offset
  `0x2E554` (image linear `0x29354`).
- The host currently initializes the guest PSP command tail to empty, so the
  `/s` command-line parser is not exercised in normal runs; config files are
  the tested input path.

## 2. Sound library dispatch and hardware behavior

The Maxis/Covox sound library is resident code/data in segment `0x22C9`
(linear `0x22C90`).  High-level entry `fn_23780` (a `22C9:0AF0` play/start
wrapper) calls mode-reset helper `fn_23015` (`22C9:0385`) and, on first use,
initializer `fn_23650` (`22C9:09C0`).  `fn_23650` reads the mode word at
`CS:0008`, sets up the selected hardware and installs its own INT 08h handler
directly into the IVT at `0000:0020/0022` (saving the old vector in
`CS:000A/000C`).  It also reprograms PIT channel 0 (`0x43 <- 0x36`,
`0x40 <- 0x00`, `0x40 <- 0x48`, divisor `0x4800`) before each driver's timer
ISR runs.

| Mode | Init path in `fn_23650` | Timer ISR (vector 8) | Hardware ports observed |
|------|-------------------------|----------------------|-------------------------|
| `I` (0) | `fn_23015` PIT ch0/ch2 setup; `fn_23650` sets speaker gate and PIT ch2 divisor `0x1000` (4096 -> ~291 Hz); installs `22C9:0473` (`fn_23103`) | `22C9:0473` linear `0x23103` | PIT `0x43`/`0x42` ch2 divisor writes, port `0x61` speaker bits (reads/writes), PIT ch0 |
| `A`/`B` (1) | `fn_2391A(0x388)` detects/initializes OPL2; only if detection returns nonzero does `fn_23650` install the timer hook | `22C9:0596` linear `0x23226` | `0x388` address/status (write/read), `0x389` data (write) |
| `C` (2) | Probes Covox bases and initializes AY channels (`fn_2941C`, `fn_2944D`, `fn_2947C`, `fn_294E4`), then installs timer hook | `22C9:06F8` linear `0x23388` | candidate `0x220`/`0x240`/`0x280`/`0x2C0` `+0` index, `+1` data/readback |
| `T` (3) | No hardware probe; installs timer hook | `22C9:0840` linear `0x234D0` | `0xC0` and `0xC1` (8-bit and 16-bit `out 0xC0, ax` writes) |
| `N` (-1) | `fn_23650` / `fn_23780` return early for mode `0xFFFF` | none | none |

### Mode I (internal PC speaker)

- `fn_23015` programs PIT channel 0 (`0x43=0x36`, `0x40` count 0), and for mode
  0 programs PIT channel 2 (`0x43=0xB6`, divisor `0x0001`).
- `fn_23650` enables the speaker gate (`in/out 0x61`, bits 0 and 1) and
  programs PIT channel 2 divisor `0x1000` (4096, 1193182/4096 = 291.4 Hz).
- The INT 08h ISR `fn_23103` walks the event stream at `CS:001A`, looks up
  frequency values in the library's tables, and programs PIT channel 2
  (`0x43=0xB6`, `0x42` low/high) and the speaker gate.  The runtime's
  `audio.c` turns the lifted PIT/port-61 writes into a square wave through
  winmm (Windows) or an SDL2 audio callback (non-Windows SDL2 builds), with a
  silent stub otherwise.  This path is unchanged.

### Modes A/B (AdLib / Sound Blaster OPL2)

- `fn_2391A` stores the base port in `DS:D038` (`0x388`), calls detection
  `fn_24272`, then runs OPL register initialization (`fn_2393C` writes
  registers `1..0xF5` to zero, writes global/rhythm registers `0xBD`/`0x08`,
  etc.).
- `fn_24272` is the classic OPL2 timer/status probe: write register `0x04` =
  `0x60`, `0x04` = `0x80`, read status port `0x388` (top bits must be 0),
  write register `0x02` = `0xFF`, `0x04` = `0x21`, poll status 200 times via
  helper `fn_26172` (top 3 status bits must become `0xC0`), then write
  `0x04` = `0x60`/`0x80` again.  The probe returns 1 only if both checks
  pass.
- `fn_24404` (`SEG_2440` offset 4) performs AdLib register writes: output the
  register number to `DS:D038` (`0x388`), delay by reading `0x388` several
  times, output data to `0x388+1` (`0x389`), then read `0x388` again.
  `fn_24334` maps channel/pitch/volume data into OPL2 operator/F-number
  registers (`0xA0+ch`, `0xB0+ch`, etc.).
- Sound Blaster (`B`) reaches exactly the same code and emits the same port
  traffic as `A`; no SB DSP or DAC port is touched on tested paths.

### Mode C (Covox Sound Master AY PSG)

- The support code sits in segments `0x293B`/`0x294E` (linear
  `0x29392`..`0x29915`), using `DS = 0x3B2A` (linear `0x3B2A0`) as workspace.
- The candidate base-port table at `DS:3B2A + 0x21` is four words:
  `0x0220`, `0x0240`, `0x0280`, `0x02C0`.  `fn_298E6` copies the candidate
  and its five following byte ports into `DS:[4..0xE]` and probes each base.
- `fn_298A5` writes a register index to `base+0` and a byte to `base+1`, then
  reads `base+1` and compares it with the written byte (retrying up to 10
  times).  `fn_29818`/`fn_297FE` use this to probe spots such as register
  `0x0D <- 0xA0`, `0x07 <- 0xC0`, `0x0E <- 0x00`, and registers `0..0x0E <- 0`.
  `fn_2941C`/`fn_2944D`/`fn_2947C`/`fn_294E4` initialize the three voices and
  volume/envelope settings.
- This is the Covox Sound Master's AY-3-8910/AY-8930 PSG interface at
  `base+0` (index) / `base+1` (data, with register readback).  The game does
  **not** use the parallel-port Covox Speech Thing DAC (no `0x378`/`0x278`
  accesses on this path).

### Mode T (Tandy SN76489)

- The timer ISR `22C9:0840` (`fn_234D0`) drives a Tandy SN76489-style PSG at
  port `0xC0`.  It writes single bytes with `out 0xC0, al` (volume latch) and
  16-bit writes with `out 0xC0, ax` (frequency latch byte in `AL` plus high
  frequency data byte in `AH`).  The runtime splits `out 0xC0, ax` into port
  `0xC0` (`AL`) then port `0xC1` (`AH`) byte writes.
- The reset helper `fn_23015` also emits `out 0xC0, ax` with `AL` =
  `0x83`, `0xA3`, `0xC3` (and `AH=0`) as observed in traces.

## 3. Current implementation changes

### Lift seeds and timer ISRs

The mode-0 timer ISR `0x23103` was already lifted, but the other three sound
library ISRs were only reachable through the IVT vector installed by the
library, not through a static call.  They are now permanent promoted entries
in `analysis/lift_misses.txt`:

```
-1 23226    ; 22C9:0596  AdLib/Sound Blaster timer ISR
-1 23388    ; 22C9:06F8  Covox timer ISR
-1 234D0    ; 22C9:0840  Tandy timer ISR
```

After re-lifting: **1,369 functions** (1,085 resident + 284 overlay), 19
chunks, 0 lift errors, 78 thunks, 10 unresolved dynamic stubs.  All four sound
game timer ISRs (`22C9:0473`, `22C9:0596`, `22C9:06F8`, `22C9:0840`) now
dispatch to lifted code with zero dispatch misses in the sound-mode tests.
(Their generated extents from `flow_end` extend to `0x23625` because of
`iret`/branch layout in the ISR block; dispatch is exact-entry and the
generated bodies stop at each iret.)

### Port-level stubs (`src/recomp/audio.c`, `runtime16.c`)

`audio_sound_port_in8()` / `audio_sound_port_out8()` are checked from
`port_in8`/`port_out8` before the generic `[PORT]` logger:

- **AdLib OPL2 (`0x388`/`0x389`)**: stores register writes in a 256-byte
  register array and implements the minimal status-bit behavior needed by the
  lifted probe: writing register 4 bit 7 clears status; bit 0 sets timer-1
  status bits (`0xC0`); bit 1 sets timer-2 bits (`0xA0`).  Reads of `0x388`
  return that status.  This makes `fn_24272` report success and lets the
  AdLib/Sound Blaster driver install its timer ISR and run; **no FM
  synthesis is produced yet**.
- **Covox Sound Master (`0x220..0x225`, `0x240..0x245`, `0x280..0x285`,
  `0x2C0..0x2C5`)**: keeps a 16-byte register file and index latch per
  candidate base; writes go to `base+0` index / `base+1` data and reads of
  `base+1` return the selected register.  This lets the auto-detect succeed
  at `0x220` and the AY driver initialize; **no PSG synthesis is produced
  yet**.
- **Tandy (`0xC0`/`0xC1`)**: accepts both bytes of the driver's 8-bit and
  16-bit writes and records a counter/last byte; **no SN76489 synthesis is
  produced yet**.

`audio_report()` keeps the existing
`[AUDIO] backend=... speaker=... freq=...` line and adds a second trace line
when sound-card ports were touched:

```
[AUDIO] ports: adlib=496/20538(cA0) covox=0/0@0000 tandy=0(last=00)
```

Representative 2-second runs (see `tools/audio_test.py`) show:
mode `I`: PIT `port61=23`, `ch2 divisor=4096`, timer dispatches to
`22C9:0473`; mode `N`: no sound ports and no sound ISR; `A`/`B`: AdLib
writes/reads > 0, timer dispatches to `22C9:0596`; `C`: Covox writes/reads
> 0 at base `0220`, timer dispatches to `22C9:06F8`; `T`: Tandy writes > 0,
timer dispatches to `22C9:0840`.

### Test helper

`tools/audio_test.py` creates hard-linked temporary copies of the reference
install under `work/audio_tests/`, writes `SIMEARTH.CFG` `Display Mode: E` +
`Sound Mode: <letter>` (never modifying the original files), and runs the
recompiled executable headlessly.  It covers upper- and lower-case accepted
letters and invalid letters.

## 4. Test commands and results (2026-12-18, this worktree)

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\audio_test.py
py -3.14 tools\smoke_test.py
py -3.14 tools/test_lift_tables.py
```

Results:

- `tools/lift_simearth.py`: 1,369 functions (1,085 resident + 284 overlay),
  19 chunks, 0 lift errors, 78 thunks, 10 unresolved stubs.
- `scripts\build.ps1 -Release`: succeeds (`built build\simearth_recomp.exe`).
- `tools/audio_test.py`: **14 cases, 0 failures** — `I/i`, `N/n`, `A/a`,
  `B/b`, `C/c`, `T/t` accepted and initialized, `D`/`x` rejected with
  `Bad sound mode in configuration file`; no dispatch misses, unhandled
  INT/port logs, guest runtime errors or stack overflows in any case.
- `tools/smoke_test.py` (default Sound Mode `I`): `SMOKE OK`, exit 3
  watchdog, 640x350 BMP, 13 colours, 5,265 nonblack samples, 0 misses.
- `tools/test_lift_tables.py`: `ok: 3 overlay switch arms discovered with
  data_base`.

## 5. Feasibility and remaining gaps

- **AdLib / Sound Blaster (A/B)**: the driver is text-book OPL2 (YM3812)
  register programming over `0x388`/`0x389`; `B` does not use the Sound
  Blaster DSP/DAC.  Adding audible output requires an OPL2 FM synthesizer
  (operators, envelopes, feedback/connection, rhythm mode, timers), which is
  substantially larger than the existing square-wave backend and was not
  added here.  The port/status model already lets detection, register
  initialization and the PIT-driven timer ISR run cleanly.
- **Covox Sound Master (C)**: the register-file/readback model matches the
  lifted probe and AY register programming; the driver writes AY registers
  `0x00..0x0E` including envelope/control register `0x0D` values such as
  `0xA0`/`0xB0` and requests 5-bit volume (`0x1F`) in `fn_294E4`, consistent
  with AY8930 extended features.  A simple 3-channel square-wave backend is
  feasible, but exact AY8930 extended-mode and clock behavior should be
  validated against a reference before claiming fidelity; only the port
  model is implemented.
- **Tandy (T)**: the SN76489 stream is captured as raw writes; a simple
  3-tone + noise backend is feasible, including feeding both bytes of
  `out 0xC0, ax` in order, but is not implemented.  The game does not use
  the PC-speaker beeper for mode T.
- **Silent alternatives**: `Sound Mode: N` already works silently; no extra
  fallback/mixing UI or volume control exists.  Sound Mode I remains the
  only synthesized output path and its behavior is preserved.
- The host does not currently forward guest command-line `/s` switches; only
  `SIMEARTH.CFG` mode selection is tested.  Real-hardware/DOSBox audio
  conformance for modes A/B/C/T is still follow-up work.
