# Lovelock — sound modes and audio findings

This note documents `SIMEARTH.CFG` sound-mode parsing, the Maxis/Covox sound
library's mode dispatch and hardware ports in the DOS executable, what
`src/recomp/audio.c` currently implements, and the remaining audio gaps.
By default (`--sound auto`) the host treats the original installer's
**Sound Mode I** as a legacy default and serves the guest `Sound Mode: A`
(AdLib/OPL2, the highest-fidelity option this build produces) instead, without
modifying `SIMEARTH.CFG`.  Use `--sound config` / `SIMEARTH_SOUND=config` to
honor an explicit `I`, or `--sound pc` for the PC-speaker path directly.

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

After re-lifting (current totals in `analysis/lift_report.txt`): **1,564
functions** (1,254 resident + 310 overlay), 21 chunks, 0 lift errors, 78
thunks, 3 unresolved dynamic stubs.  All four sound
game timer ISRs (`22C9:0473`, `22C9:0596`, `22C9:06F8`, `22C9:0840`) now
dispatch to lifted code with zero dispatch misses in the sound-mode tests.
(Their generated extents from `flow_end` extend to `0x23625` because of
`iret`/branch layout in the ISR block; dispatch is exact-entry and the
generated bodies stop at each iret.)

### Port models and synthesis (`src/recomp/audio.c`, `runtime16.c`)

`audio_sound_port_in8()` / `audio_sound_port_out8()` are checked from
`port_in8`/`port_out8` before the generic `[PORT]` logger.  Each sound-card
port write is also queued in a 4096-entry single-producer/single-consumer ring
(an ordered event stream, not a shared register snapshot) so the real-time
audio thread or offline renderer applies register changes without blocking the
guest.  The synthesis engines are mixed additively into the existing 44.1 kHz
mono int16 mix and clamped (section 7 turns it into stereo); each mode's scale keeps a single active
engine below full scale (the existing speaker square stays at amplitude 4500).

- **AdLib/OPL2 (`0x388`/`0x389`)**: the status-port probe model now models
  timer A/B as read-driven countdowns (register `0x02`/`0x03` counts, register
  `0x04` load/mask/reset bits, timer A flag `0x40`, timer B flag `0x20`, IRQ
  `0x80` when unmasked and `0x80` writes IRQ reset).  Status reads advance a
  deterministic synthetic 80 us poll tick, so `fn_24272`'s initial status check
  is clear, the first poll after loading timer A with `0x02=0xFF`/`0x04=0x21`
  takes four reads to report `0xC0`, and a reset clears it; this is a probe
  model, not wall-clock timer playback (see limitations).  Every `0x389` write
  feeds a deterministic OPL2 FM engine: nine two-operator channels with the
  standard slot map (`0x00/0x03`, ..., `0x12/0x15`), key-on/off from
  `0xB0..0xB8`, F-number/block frequency using the 49716 Hz OPL2 reference,
  the OPL2 multiple table (0 = 0.5x, quirks at 11/13/14), feedback and FM vs
  additive connection, four waveforms at `0xE0..0xF5` gated by register `0x01`
  bit 5 (WSE), and log-domain 10-bit ADSR envelopes (0.09375 dB attenuation
  units, 64-entry attenuation increment table, rate>>2 stepping, KSR keycode
  adjustment, KSL selector table, sustain level bits, EG-type bit 5:
  `1`=sustained hold, `0`=percussive decay through release; RR release on
  key-off), total-level attenuation, and basic AM/VIB LFO depth from `0xBD`.
  Observed SimEarth traffic initialises all nine channels, plays melodic
  channels 0-2 (including `0x4F` KSL/TL, `0x11` KSR patches, AR13/15, DR1/2/5,
  SL bits, RR3/4/8/15, feedback 3/5, FM connection), keeps `0xBD = 0` and
  `0x08 = 0`, and writes only waveform 0 in the captured trace.  **Remaining
  limits:** no rhythm mode, CSM, 9-channel DAC bit-depth/log-sin quantisation,
  or exact die envelope tables; AM/VIB depth is an approximation (unused by
  SimEarth's observed patches); timer expiry is tied to status reads rather
  than a separate wall clock; not a bit-exact YM3812 core.
- **Covox Sound Master (`0x220..0x225`, `0x240..0x245`, `0x280..0x285`,
  `0x2C0..0x2C5`)**: the readback file now mirrors the full AY8930 32-register
  banked map (mode/bank via register `0x0D` high nibble; entering/leaving the
  `101x` expanded region clears registers 0x00-0x0C and 0x10-0x1C per
  datasheet, preserving the new `0x0D` byte).  Observed SimEarth traffic
  programs `0x0D=A0` (expanded Bank A), `0x0D=B0` Bank B duty cycles 6-8 = 4
  (50%), 5-bit volumes `0x1F`, mixes `0xF8/F9/FA/FC`, and plays shared-table
  16-bit periods such as `0x02CF`.  The synth implements 12-bit compat and
  16-bit expanded tone periods, the AY8930 rule that the same numeric period
  is one octave above compat (inferred from the game, see section 6;
  `f = clk/(8*period16)`, so `2*period` matches
  compat pitch and Tandy's halved shared table), nine duty-cycle fractions
  (`3.125%..96.875%`), 5-bit log volume at 1.5 dB/step, the exact mixer rule
  `(tone | tone_disabled) & (noise | noise_disabled)` (both disabled = DC,
  treated as silent), a 17-bit LFSR noise source with AY8930 taps bit0^bit2
  and 8-bit expanded period (compat 5-bit, expanded rate `clk/(8*NP)` vs
  compat `clk/(16*NP)`), and three 32-step AY8930 envelope generators (per
  channel in expanded mode, channel A shared in compat, shape/period registers
  in Bank A/B, `clk/(8*EP)` step rate, hold/alternate/attack/decay shapes,
  amplitude bit 5 envelope enable).  **Limitations:** noise AND/OR masks and
  I/O port behaviour are stored/readable but not applied to audio; volume
  table is a smooth 1.5 dB approximation rather than measured AY8930 resistor
  curves; no output DAC/filter model.
- **Tandy (`0xC0`/`0xC1`)**: both bytes of `out 0xC0, ax` (`0xC0` = AL then
  `0xC1` = AH) enter the SN76489 latch/data state machine with three 10-bit
  tone channels (`f = clk/(32*period)`, period 0 treated as 1024), four 4-bit
  attenuation latches with the 2 dB/step curve (levels 0-14, 15 off), and the
  noise channel.  Noise uses the SN76489 15-bit LFSR (taps bit0 ^ bit1,
  feedback into bit14, white/periodic bit2 control), with the MAME-compatible
  shift periods 32/64/128 ticks at `clk/16` (`f = clk/512`, `clk/1024`,
  `clk/2048`) and control 3 linked to channel 2's period doubled.  Reset keeps
  volumes at 15 so Sound Mode N (no port writes) remains silent.  **Remaining
  limits:** NCR8496/PSSJ-3 noise variants, exact Tandy analog output/amplifier
  response, and hardware reset volume (loud on cold reset) are not modelled.
  The game does not use the PC-speaker path in mode T.
- **Mode I internal PC speaker**: unchanged gated 50% square wave from the
  runtime's PIT ch2 divisor/port-61 gate (`AUDIO_AMPLITUDE = 4500`).  PIT
  frequencies above 20 kHz are treated as ultrasonic silence in `audio_fill()`
  rather than clamped down to 16 kHz: the driver's rest/percussion events use
  divisor 4 (~298 kHz), which previously aliased/clamped into an audible
  high-pitched whine that DOSBox does not produce.  Divider/port-61 timing
  remains guest-driven.

### Opt-in `audio.pcm` mixed-PCM hook

`src/recomp/runtime16.h` / `audio.c` expose `audio_set_pcm_hook(fn, user)`
(`AudioPcmHookFn(void *user, int16_t *pcm, unsigned samples, int muted,
float gain)`).  `audio_fill()` calls the installed hook once per rendered
block at the final mixed PCM boundary, after speaker + OPL2 + AY8930 + Tandy
mixing, host master gain/mute, int16 clamping/rounding, and before the
backend consumes the buffer.  The callback may observe or mutate
`pcm[0..samples-1]` in place.  With no hook installed the path is a single
null check per block and output is byte-identical.

The active hook pointer is swapped atomically between two static slots so the
audio thread cannot see a torn `fn`/`user` pair.  Recursive filling from
inside a callback skips the hook, and installing/clearing the hook while a
callback is executing returns `-1`.  `enhancements.c` registers its bridge
via `audio_set_pcm_hook()` only while at least one `ENH_EVENT_AUDIO_PCM`
hook is registered, so default-off runs never install one; the bridge
dispatches `ENH_EVENT_AUDIO_PCM` with `cpu == NULL` (audio thread) and the
writable `EnhAudioEvent.pcm` field.  Shared enhancement counters use atomic
increments, so a PCM hook can run alongside main-thread dispatches.  Register
`audio.pcm` hooks before audio starts (or while no callback is executing);
`audio.c` remains standalone-linkable for `tools/audio_test.py` without
generated metadata.

### Default sound system and host sound selection

`--sound MODE` / `SIMEARTH_SOUND` / host prefs `sound` select the guest sound
mode (CLI > env > prefs > `auto`).  Values: `auto` (default), `config`
(honor `SIMEARTH.CFG` verbatim), `adlib`/`a`, `sb`/`b`, `pc`/`i`,
`covox`/`c`, `tandy`/`t`, `none`/`n`.  In the default `auto` mode the host
intercepts only the guest's read-only `SIMEARTH.CFG` open and serves a
temporary in-memory copy with `Sound Mode: I` changed to `A` (AdLib/OPL2; the
original game's highest-fidelity hardware path), leaving the file on disk and
all other letters (`A/B/C/T/N`) unchanged.  `--sound config` disables the
override, and `--sound pc` forces the PC-speaker path regardless of the file.
The substitution is logged with tracing as `[CFG] sound mode I -> A ...`.
Host default prefs, CLI and env validation reject invalid sound values before
booting (exit 2).

### Host master volume and mute

`src/recomp/audio.c` exposes `audio_set_master_volume(float)` (0..1, clamped)
and `audio_set_master_mute(int)` (declared in `runtime16.h`).  The gain/mute
is applied once per sample at the very end of `audio_fill()`, after the
speaker + OPL2 + AY + Tandy mix and before the limiter and int16
clamping/rounding, so it
affects every backend (winmm waveOut, SDL2 callback, silent stub) and every
sound mode uniformly.  Guest PIT/port/event timing and internal synth
amplitudes are unchanged.  The default (gain 1.0, unmuted) is a bit-exact
pass-through.  A change while sound plays fades over 10 ms, so muting reaches
exact zeros after that fade (section 7).

At `audio_init()` the host parses two environment variables:
- `SIMEARTH_VOLUME`: integer 0..100, clamped to that range; unset/invalid
  text defaults to 100.
- `SIMEARTH_MUTE`: integer `0`/`1` (non-zero mutes); unset/invalid text
  defaults to off.  Mute overrides any volume.
The resolved settings are logged as `[AUDIO] master volume=<v>% mute=<m>`
when tracing is enabled.  The `audio_offline_reset()` helper restores the
default gain/mute so deterministic offline tests start from baseline.

#### Mute sources

The output is silent while any of these is set (`audio_mixer.h`):

| Source | Set while | Turned on by |
|---|---|---|
| `AUDIO_MUTE_USER` | the user has muted the game | Mute in the settings, `--mute`, `SIMEARTH_MUTE`, prefs `mute` |
| `AUDIO_MUTE_FOCUS` | the window is not active | `--enhance mute-focus` |
| `AUDIO_MUTE_MINIMIZED` | the window is minimized | Mute minimized in the settings, `--mute-minimized`, `SIMEARTH_MUTE_MINIMIZED`, prefs `mute_minimized` |

- Each source has one owner, so events may arrive in any order or twice.  Turning a
  feature off clears its source.
- Only the user's mute is saved or shown as the Mute setting.  When another source
  is the reason for silence, the Mute row and its description say so, and the test
  tones refuse to play with that reason.
- Window sources are never saved, so a crash cannot leave the game muted.
- A window that opens without focus gets no event for it, so the game checks once:
  at once on Windows, after 500 ms with SDL2 elsewhere.  Runs without a window count
  as focused.
- `audio_set_master_mute()` and `audio_get_master_mute()` are the user source only.
  `audio_mute_sources()` tells whether anything mutes the output.
- **Limits:** the game knows only what the desktop reports.  Some Wayland desktops
  may not tell a program that it was minimized; then `mute_minimized` does nothing.
  Some X11 window managers report windows on another workspace as minimized, so the
  game is silent there too.  Hiding the app with Cmd+H on macOS is probably not
  reported as minimizing (not tested); `mute-focus` should cover it.  On Wii U the
  setting may do nothing.  A window hidden behind others is not minimized.
- Volume is the same for every output device; see issue #69.

`audio_report()` keeps the existing
`[AUDIO] backend=... speaker=... freq=...` line and adds the port summary and
a synth-queue line when sound-card ports were touched:

```
[AUDIO] ports: adlib=576/23818(cA0) covox=0/0@0000 tandy=0(last=00)
[AUDIO] synth: events=576 dropped=0
```

Representative 2-second runs at normal speed (see `tools/audio_test.py`)
show: mode `I`: PIT `port61=23`, `ch2 divisor=4096`, PIT0 `divisor=18432`
(64.73 Hz), timer dispatches to `22C9:0473` (~127 dispatches; 14 ch2
note/divisor writes); mode `N`: no sound ports/ISR and BIOS PIT0 rate
(36 dispatches); `A`/`B`: AdLib writes/reads > 0, timer dispatches to
`22C9:0596` (576 writes, 23,818 reads); `C`: Covox writes/reads 236/236 at
base `0220`, timer dispatches to `22C9:06F8`; `T`: Tandy writes 141, timer
dispatches to `22C9:0840`; no queue events dropped.

### PIT channel 0 / music timer scheduling fix (normal speed vs `TIME_SCALE`)

Root cause of the normal-speed music tempo bug: all four sound drivers
reprogram PIT channel 0 to divisor `0x4800` (`1193182 / 18432 = 64.73 Hz`)
and only chain to the previous 18.2 Hz game timer hook (`1692:05F0`) when
their `cs:[0x26]` accumulator (incremented by `0x4800` each ISR tick)
carries (about every 3.555 ticks = 18.2 Hz).  `runtime16.c` previously
ignored the channel 0 divisor and always dispatched INT 08h from the fixed
18.2 Hz `vga_ticks()` clock, so at normal speed the sound/music ISR ran
3.55x too slowly (notes stretched/missing, and the game timer hook slowed
the same way).  Setting the test accelerator `SIMEARTH_TIME_SCALE=4`
multiplied 18.2 Hz by 4 (~72.8 Hz, close to 64.73 Hz), which accidentally
made music sound nearly right while speeding everything up.

Fix (`src/recomp/pit_timer.h`, `src/recomp/runtime16.c`): model PIT channel
0 divisor programming (`0x43` control words and `0x40` lobyte/hibyte count
writes) with a monotonic-microsecond fractional phase accumulator
(`PitTimer`).  Default divisor 0/65536 gives the BIOS 18.2065 Hz; after the
sound driver writes `0x36`, `0x40=0x00`, `0x40=0x48` INT 08h is dispatched
at 64.73 Hz, so the in-guest `0x4800` carry restores the 18.2 Hz game hook.
The debug trace logs `[PIT] ch0 divisor=... rate=... Hz`.  Restoring divisor
0/65536 (sound reset) returns to 18.2065 Hz.  `SIMEARTH_TIME_SCALE=N` now
scales the whole PIT0 clock consistently (`N=1` normal tempo, `N=4` clean
4x fast-forward for tests).  Timer catch-up remains bounded (~4 BIOS ticks
/ 220 ms at normal speed) and queue event draining/audio synthesis are
unchanged.

### Test helper and deterministic offline checks

`tools/audio_test.py` creates hard-linked temporary copies of the reference
install under `work/audio_tests/`, writes `SIMEARTH.CFG` `Display Mode: E` +
`Sound Mode: <letter>` (never modifying the original files), and runs the
recompiled executable headlessly.  Sound Mode I cases pass `--sound pc` to
exercise the PC-speaker path explicitly; a separate default-auto case runs the
same `Sound Mode: I` config without `--sound` and checks the `I -> A`
substitution, AdLib ports and `22C9:0596` ISR (no PC-speaker init).  It covers
upper- and lower-case accepted letters and invalid letters, asserts that Sound
Modes I/A/B/C/T program PIT
channel 0 to divisor `18432` while mode N keeps the 18.2 Hz BIOS rate, and
checks the live `[IRQ] timer_dispatches` count against the expected
64.73 Hz (sound) / 18.21 Hz (silent) rate.  A focused `TIME_SCALE=4`
case checks that scale 4 remains a consistent fast-forward of the sound
timer.  The suite additionally compiles `tools/audio_unit.c` against
`src/recomp/audio.c` and `src/recomp/pit_timer.h` with `AUDIO_OFFLINE_TEST`
(MSVC via the same `vcvars64.bat` discovery as `scripts/build.ps1`, or gcc
fallback) and runs it.  The offline harness calls
`audio_sound_port_out8()`/`audio_set_speaker()` and `audio_offline_render()`
directly, checks sample buffers, and writes WAVs under
`work/audio_tests/synth_*.wav` (`synth_speaker_i.wav`, `synth_opl2_ab.wav`,
`synth_opl2_pure.wav`, `synth_ay_covox.wav`, `synth_ay_noise.wav`,
`synth_tandy_t.wav`, `synth_tandy_noise.wav`).  It verifies **91 checks**:
the original 44 checks (25 core synthesis/scheduler checks for speaker I tone
pitch/non-silence and off silence; mode N all-zero output; OPL2 non-silent FM
tone/no clipping/key-off release/pure-carrier ~440 Hz pitch and deterministic
replay; AY register readback, tone ~440 Hz, noise, amplitude mute; Tandy tone
~440 Hz, noise, volume-15 mute; pairwise mode-distinct buffer hashes; five
deterministic PIT0 scheduler checks for default 18.2 Hz, 0x4800 64.73 Hz,
0x4800 carry chaining ~18.2 Hz, divisor-change continuity and scale-4 = 4x
scale-1 ticks, plus 19 host master volume/mute checks covering byte-identical
default output, half peak/RMS at 50% for speaker/OPL2/AY/Tandy, silent volume
0 and mute, mute overriding volume, and env parsing via `audio_init()`) plus
**44 deterministic fidelity/hook checks**: speaker I 50% square duty, 1 kHz
frequency scaling and ultrasonic divisor-4 rest silence; OPL2 pure-carrier
sine waveform shape vs square,
distinct non-silent waveforms 0-3 plus positive mean for abs-sine, 24-step TL
~18 dB attenuation, multiple 0 half frequency, FM vs additive/feedback
differences, KSL high-note attenuation, EGT=1 sustain hold vs EGT=0
percussive auto-release, RR3 slow vs RR15 fast release, timer A delayed
expiry/clear and timer B 16-tick IRQ expiry; AY8930 mode-switch register
clearing, Bank A/B independent readback, expanded 16-bit period 508 ~440 Hz,
same-period octave rule, 3.125% vs 50% duty shapes, 5-bit volume 24 dB step,
shape-9 decay hold and period scaling, Bank B channel-B envelope decay, LFSR
white-noise rate ratio (~4x for period 4 vs 16) and balance; Tandy 2 dB/step
volume curve, period-0 = 1024 (~109 Hz), white-noise rate ratio and periodic
vs white noise distinction; and 10 `audio.pcm` hook checks (install/clear,
no-op hook byte-identical output, gain/mute payload and mute zeroing, in-place
negation/zeroing, reentrant render skip + hook swap rejected, cleared-path
byte-identical output, and mixed speaker+AY+Tandy no-op hash identity).  The
live suite also adds three 1-second Sound Mode I env cases validating the
clamped `[AUDIO] master volume=...% mute=...` log line (250 -> 100, -5 -> 0,
50+mute=1).  Use `--no-unit` to skip the offline harness or `--verbose` to
show every offline PASS line.

The live cases use the [virtual clock](TESTING.md#virtual-clock), except modes `I`
and `N`, or all of them with `--real-time`.  On the wall clock the set time starts
when the sound driver programs PIT channel 0 (in mode N, when the graphics mode is
set), so a slow boot cannot cut it short, and only later timer calls count.  A game
that is not ready after 15 s fails as `boot stalled`, with the last line it logged.
Logs of failed cases are kept in `work/audio_tests/failed/`.  These runs open no audio device.

Scale 1 vs 4 trace evidence (1 s headless Sound Mode I runs, `[disp]`
counts): scale 1 sound ISR `22C9:0473` ~62 ticks and chained game hook
`1692:05F0` ~17 ticks (`[PIT] ch0 divisor=18432, rate=64.73 Hz`);
scale 4 sound ISR ~251 ticks and chained game hook ~73 ticks (~4x).
Before the fix, Sound Mode I dispatched only ~18 ticks/s at scale 1 and
the game hook only ~5 ticks/s (sound ISR ~3.55x slow); scale 4 accidentally
ran ~73 ticks/s.  Mode N stays at BIOS 18.2 Hz (36 ticks in 2 s) at scale 1.

## 4. Test commands and results (2026-12-18, this worktree)

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\audio_test.py
py -3.14 tools\smoke_test.py
py -3.14 tools/test_lift_tables.py
```

Results:

- `tools/lift_simearth.py` (current totals; audio workstream intermediate
  count was 1,386): 1,564 functions (1,254 resident + 310 overlay), 21 chunks,
  0 lift errors, 78 thunks, 3 unresolved stubs.
- `scripts\build.ps1 -Release`: succeeds (`built build\Lovelock.exe`).
- `tools/audio_test.py`: **19 live cases, 0 failures** - `I/i`, `N/n`, `A/a`,
  `B/b`, `C/c`, `T/t` accepted and initialized (I cases via explicit `--sound
  pc`), the default-auto `I -> A` AdLib/OPL2 case, `D`/`x` rejected with
  `Bad sound mode in configuration file`, plus the `TIME_SCALE=4`
  fast-forward PIT0/INT08 rate case; no dispatch misses, unhandled
  INT/port logs, guest runtime errors or stack overflows in any case; sound
  modes log `[PIT] ch0 divisor=18432`, mode N keeps BIOS 18.2 Hz, and
  `[IRQ] timer_dispatches` matches the expected 64.73 Hz (or 18.21 Hz silent)
  rate (scale 1: ~127 dispatches/2 s, scale 4: ~4x), plus three
  `SIMEARTH_VOLUME`/`SIMEARTH_MUTE` env clamp/mute cases.  Also **91 offline
  synthesis/scheduler checks, 0 failures** (compiled `tools/audio_unit.c`
  against `audio.c` + `pit_timer.h` with `AUDIO_OFFLINE_TEST`); see section 3.
- `py -3.14 tools/run_runtime_selftest.py` (gcc and `--compiler msvc`): `ok,
  759 checks`; 10 new checks cover `audio.pcm` bridge install/unregister via
  `audio_set_pcm_hook`, callback invocation with `cpu == NULL`, writable
  in-place PCM mutation, legacy payload `pcm == NULL`, and per-event counter
  accounting (plus 4 dynamic stack INT thunk checks from alternate-mode work).
- `tools/smoke_test.py` (default sound config `I`, upgraded to AdLib/OPL2):
  `SMOKE OK`, exit 3 watchdog, 640x350 BMP, 13 colours, 0 misses.
- `tools/test_lift_tables.py`: `ok: 3 overlay switch arms discovered with
  data_base`.

## 5. Remaining gaps and fidelity notes

- **AdLib / Sound Blaster (A/B)**: mode `B` shares the OPL2 path and does not
  touch Sound Blaster DSP/DAC ports.  The engine now models log-domain
  envelopes with KSR/KSL/EG-type, OPL2 multiple quirks, feedback/connection,
  waveform select and read-driven timer A/B status; **remaining gaps** are
  exact YM3812 die log-sin/exp tables and DAC quantisation, LFO AM/VIB exact
  depth/waveforms (approximate and unused by observed SimEarth patches),
  rhythm mode and CSM (SimEarth keeps `0xBD=0` and writes no rhythm/waveform
  select values in captured traces), and wall-clock timer playback (timer
  status advances on status reads for the `fn_24272` probe).  Section 6
  compares both synths with DOSBox; real hardware is still untested.
- **Covox Sound Master (C)**: the AY8930 engine now implements banked Bank A/B
  registers, datasheet mode-switch clearing, expanded 16-bit periods (with
  the same-period octave rule inferred from SimEarth's shared note table vs
  Tandy; not confirmed on hardware, see section 6), 9 duty cycles, 5-bit volumes, mixer rule, AY8930 LFSR
  noise and three 32-step envelopes.  **Remaining gaps**: noise AND/OR masks
  and I/O ports are readable but not applied to synthesis, volume/envelope
  curves are smooth approximations rather than measured resistor tables, and
  the Covox board's clock divider/analog filter response remains unverified.
- **Tandy (T)**: SN76489 tone + noise synthesis now uses the 15-bit SN76489
  LFSR taps, white/periodic control, MAME-compatible noise rate tables
  (including channel-2 period link) and 2 dB/step volume curve.  **Remaining
  gaps**: NCR8496/PSSJ-3 variants, exact analog output response, and cold-reset
  volume state (reset keeps channels muted so mode N is silent).  The game
  does not use the PC-speaker beeper for mode T.
- **Mode I PC speaker**: preserved as an ideal gated 50% square wave; PIT
  divider/port-61 timing remains the guest-driven runtime path.  Frequencies
  above the 20 kHz audible limit (e.g. the driver's divisor-4 rest event at
  ~298 kHz) are rendered as silence rather than clamped to 16 kHz.
- **Verification limits**: offline `audio_unit.c` checks and live headless
  `audio_test.py` validate port/ISR behaviour and deterministic buffers/WAVs;
  `tools/audio_fidelity.py` compares synthetic traces with DOSBox (section 6).
  Nobody has listened to the result and no hardware was recorded.  A live Windows/Linux interactive listening pass with
  modes A/B/C/T is still recommended.  Synthesis corrections changed default
  PCM samples (e.g. OPL2 envelopes now use log-domain rates/EG-type, AY
  expanded banking and Tandy noise LFSR/timing); with the `audio.pcm` hook
  absent the output is still byte-identical to the no-hook path (hash-tested).
- **Silent alternatives**: `Sound Mode: N` remains silent.  The default host
  sound policy is `auto` (original `Sound Mode: I` -> AdLib/OPL2 `A`); use
  `--sound config`/`SIMEARTH_SOUND=config` or `--sound pc` to enable the PC
  speaker explicitly.
  Sound Mode I behavior (PIT ch2/port 61 -> speaker square through
  winmm/SDL2/silent stub) is preserved when enabled.
- The host does not currently forward guest command-line `/s` switches; only
  `SIMEARTH.CFG` mode selection is tested.

## 6. Measured comparison and the `reference-audio` option

`tools/audio_fidelity.py` plays synthetic register traces through the host
synth and measures the result against a reference.  The traces are written in
that file; no game audio or captured game traffic is used.

```powershell
py -3.14 tools\audio_fidelity.py --selftest            # the metrics themselves
py -3.14 tools\audio_fidelity.py --check               # both synths vs references
py -3.14 tools\audio_fidelity.py --baseline origin/main # default output unchanged
py -3.14 tools\audio_fidelity.py --capture             # re-record from DOSBox (--only NAMES)
```

`--check` needs only a C compiler and runs in hosted CI.  It leaves WAV files
for both synths in `work/audio_fidelity/`.

### References

- **OPL2 and SN76489: DOSBox.**  `--capture` replays each trace with a small DOS
  program in headless dosbox-automation 0.85.1 (SDL dummy drivers) and records
  the mixer through its HTTP API (`capture/audio/start`, which its OpenAPI file
  does not list).  OPL2 uses `oplmode=opl2`; SN76489 uses `machine=pcjr`.  Filters
  and the compressor are off.  Only the measured pitch, spectrum and envelope
  numbers are stored, in `tools/audio_fidelity_ref.json`.
- **AY8930: chip documentation only.**  DOSBox does not emulate this chip.  The
  reference is `ay_model()`, written from the documented register equations.  It
  can catch coding errors but cannot confirm the equations themselves.

When DOSBox falls behind real time, its mixer stretches the recording.  Each
capture therefore ends with a marker tone that checks the time base, and is
stored only after a second capture agrees with it.

### Results

Pitch is within 0.2 cents in both synths on every tone fixture.  The other errors
are mean absolute differences in dB, so 0 is a perfect match.  Spectrum covers up
to 12 harmonics, or half-octave bands for noise; envelope is the level every
10 ms.

| Mode | Fixture | Metric | Default | `reference-audio` |
|---|---|---|---|---|
| A/B | `opl_sine` | spectrum | 2.92 | 0.22 |
| A/B | `opl_fm_light` | spectrum | 12.21 | 0.09 |
| A/B | `opl_fm_strong` | spectrum | 15.26 | 0.12 |
| A/B | `opl_feedback3` | spectrum | 3.29 | 0.23 |
| A/B | `opl_feedback5` | spectrum | 3.38 | 0.25 |
| A/B | `opl_wave1` / `2` / `3` | spectrum | 0.85 / 0.05 / 14.10 | 0.06 / 0.20 / 0.58 |
| A/B | `opl_env_ar13` | envelope | 32.21 | 0.11 |
| A/B | `opl_env_ar8` | envelope | 9.04 | 0.27 |
| A/B | `opl_retrigger` | envelope | 0.79 | 0.19 |
| A/B | `opl_tremolo` | envelope | 0.08 | 0.05 |
| A/B | `opl_additive` (level against FM) | envelope | 2.90 | 0.06 |
| A/B | `opl_ksl` | envelope | 0.16 | 0.15 |
| T | `sn_tone` / `sn_tone_high` | spectrum | 0.01 / 0.07 | 0.06 / 0.52 |
| T | `sn_volume` | envelope | 0.28 | 0.27 |
| T | `sn_noise_white` / `periodic` | spectrum | 0.28 / 0.02 | 0.30 / 0.07 |
| T | `sn_noise_restart` | spectrum | 3.73 | 0.32 |
| C | `ay_tone` / `ay_tone_high` | spectrum | 0.05 / 0.47 | 0.01 / 0.12 |
| C | `ay_volume` / `ay_envelope` | envelope | 0.02 / 0.02 | 0.02 / 0.02 |
| C | `ay_compat_volume` | envelope | 9.34 | 0.01 |

**Listening notes: pending.**  Nobody has listened to either synth for this
comparison.  Compare the WAV pairs, then the game with and without the option in
modes A, C and T, before considering a new default.

### What `reference-audio` changes

The default synth is unchanged.  Turn the option on with
`--enhance reference-audio`, `SIMEARTH_ENHANCE=reference-audio`, prefs
`enhance = reference-audio` or the Enhancements row of the settings; it takes effect at the
next start.  It selects the synth only: the game's sound driver, events and
timing are the same.

- **OPL2 attack:** the default truncates the last attack steps, so a voice with
  attack rate 14 or lower can stop just short of full level and never start to
  decay.  Section 3 lists AR13 among the game's patches, so this is audible in
  the default AdLib path.
- **OPL2 modulation:** full modulator output shifts the carrier by four cycles
  instead of two, and each feedback step doubles the amount.  This changes the
  timbre of every FM voice.
- **OPL2 details:** log-sine and exponent tables, chip-rate (49,716 Hz) operation,
  correct quarter-sine waveform, 7/14-cent vibrato, stepped tremolo, re-keying from
  the current level, and full-level additive voices.
- **SN76489:** writing the noise register restarts the shift register.
- **AY8930:** compatibility mode uses 4-bit volumes with the envelope flag in
  bit 4.  SimEarth uses expanded mode, so this does not affect the game.
- **Both PSGs:** 8x averaging lowers false tones from folded harmonics by about
  12 dB, and the highest harmonics by up to about 2 dB.

### Remaining approximations and untested paths

- **DOSBox is an emulator.**  No Sound Blaster, AdLib, Covox or Tandy hardware was
  recorded.  DOSBox also gives SN76489 volume steps 0 and 1 the same level, so
  `sn_volume` starts at step 2 and the two loudest steps follow the 2 dB datasheet
  curve.
- **OPL2:** rhythm mode, CSM and timer-driven effects are missing, as is the DAC's
  output rounding.  Vibrato and envelope rate
  scaling (KSR) have no DOSBox fixture yet.
- **AY8930:** the noise AND/OR masks are not applied.  The expanded-mode pitch
  factor is an inference: it makes SimEarth's note table agree with Tandy mode at an
  assumed 1.79 MHz clock.  MAME's AY8930 model has no such octave step, so the
  Covox board may instead run the chip at twice that clock.  Tone pitch is the
  same either way, but envelope and noise rates would double.
- **SN76489:** only the SN76489 noise generator (as in DOSBox's PCjr) is modelled,
  not the NCR8496 or PSSJ variants in later Tandy machines.
- **Analog output:** board filters, amplifiers and the relative loudness of the
  chips are not modelled or compared.
- **Live playback** through winmm, SDL2 or a real device is not part of these
  measurements.

## 7. Mixer

`src/recomp/audio_mixer.h` lists the controls and `audio.c` implements them.
The defaults leave every sample unchanged, and all controls work while the game
plays.  They are rows on the Audio tab of the settings (Ctrl+F9), where bars show the
live levels ([OVERLAY.md](OVERLAY.md#settings)), and have command line options and
prefs keys ([QOL.md](QOL.md)).

```
speaker --tone filter--gain--+
OPL2 ------------------gain--+
AY8930 ----------------gain--+-- sum --> master volume --> limiter --> int16 --> audio.pcm --> balance --> left
SN76489 ---------------gain--+           and mute                      (mono)    hook          or mono --> right
test tone -------------------+
```

| Control | Range (default) | Environment variable |
|---|---|---|
| Speaker, AdLib, Covox, Tandy gain | 0..200% (100) | `SIMEARTH_GAIN_SPEAKER`, `_ADLIB`, `_COVOX`, `_TANDY` |
| Balance | -100 left .. 100 right (0) | `SIMEARTH_BALANCE` |
| Mono | off/on (off) | `SIMEARTH_MONO` |
| Limiter | off/on (off) | `SIMEARTH_LIMITER` |

- **Gain changes** fade in a straight line over 10 ms, so they do not click.
  Values set before audio starts apply from the first sample.
- **Balance** turns one side down and never turns the other up.  Centre is full
  level on both sides.
- **Mono** sends the full mix to both sides and ignores balance.  Every synth is
  mono already, so it only makes a difference when balance is off centre.
- **Limiter** keeps peaks at or below -1 dBFS (29,204).  It turns down at once,
  holds for 20 ms and then recovers with a time constant of 0.2 s, so it is about
  95% back after 0.6 s.  It does not look ahead, so it
  adds no delay; the first peak of a sudden loud sound is flattened instead.
  Without it, a mix raised above full scale clips.
- **Meters** (`audio_get_meters()`) report each source's peak, both output peaks,
  the limiter's gain and a count of clipped samples.  The audio thread stores
  them after each block; reading them cannot delay audio.
- **Test tone** (`audio_play_test_tone()`) adds a one-second 440 Hz tone to the
  mix, so it follows master volume, mute, limiter and balance.
- **Speaker tone** is a filter on the PC speaker only; see [section 8](#8-pc-speaker-tone).
- **Shortcuts** must change volume and mute with `host_ui_step_setting()`
  (`src/recomp/host_ui.h`), which does what Left and Right do on the settings row: it
  saves and applies the value and respects command line and environment locks.
  No keys are assigned yet.

### What can be separated

Each synth has its own gain.  Music and sound effects do not: the game plays both
through the synth of the current sound mode, and the port writes that reach the
host carry no such label.  Whether the driver keeps them on fixed channels has not
been traced.  The game's own Options menu can turn Music or Sound
Effects off.  Only one sound mode runs at a time, so usually one of the four gains
matters; the others keep modes with different loudness balanced when you switch.

### `audio.pcm` hooks stay mono

Hooks receive the same mono int16 block as before, once per block of up to 512
samples, and whatever they write reaches both sides.  Because every source is
mono, a stereo version would hand hooks the same samples twice, so the interface
was not changed.  Two details follow:

- The limiter runs before the hook, so a hook can exceed its ceiling.
- `muted` and `gain` are the new settings, not the current point of the 10 ms
  fade.  Right after a change the hook sees them while the block is still fading.

If a stereo source is ever added, give stereo hooks a new event instead of
changing this one.

### Threads

The main thread writes each control as a separate aligned `int` and the audio
thread reads it once per block; meters go the other way.  No value depends on
another, so these need no fences on ARM64.  The event ring and hook pointer keep
the fences described in [ARM64.md](ARM64.md).

### Tests

```powershell
py -3.14 tools\audio_mixer_test.py                    # mixer and both backends, silent
py -3.14 tools\audio_fidelity.py --baseline origin/main # unchanged default samples
```

`audio_mixer_test.py` renders the mixer to memory, runs the winmm backend on a
fake device and the SDL2 backend on SDL's `dummy` driver, and fails on clicks or
underruns.  `--baseline` compares the default and `reference-audio` synths, on the
mono path and on both stereo channels.

**Manual checks, not done yet.**  These need a person listening on Windows and
Linux:

1. Press Ctrl+F9, open Audio and choose Play test tone: it is clean, starts and stops without a click, and comes
   from both sides.
2. Move balance fully left and right while the tone plays; then turn mono on.
3. Drag volume and a source gain during music: no clicks or crackle.
4. Set the active source to 200% with the limiter off and on, and judge whether
   the limiter pumps.
5. Watch the bars during music: they move with the sound and do not disturb it.
6. Mute, unmute, and switch windows with `mute-focus` enabled.
7. Turn on Mute minimized and play music.  Minimize and restore with the title bar,
   the taskbar and Win+D: silent while minimized, back after restoring.  Repeat
   maximized, in fullscreen and with `mute-focus` on.
8. With `mute-focus` on and the settings open on the Audio tab, click another window: the
   Mute row says the game is silent because it is not active.
9. With `mute-focus` on, start the game from a terminal with a delay and click
   another window first: if the game opens behind it, it is silent until clicked.

## 8. PC speaker tone

The PC speaker is a bare square wave, which is harsh on headphones.  An optional
low-pass filter softens it.  It is off by default, and it only affects **PC speaker
mode**: `--sound pc`, or `--sound config` with `Sound Mode: I`.  The default
`--sound auto` plays AdLib instead, where the filter changes nothing.

| Control | Values (default) | Environment variable |
|---|---|---|
| Speaker tone | `authentic`, `softened`, `low-pass` (`authentic`) | `SIMEARTH_SPEAKER_TONE` |
| Speaker cutoff | 500..8000 Hz (2000), used by `low-pass` | `SIMEARTH_SPEAKER_CUTOFF` |

| Tone | Filter | At 4 kHz | At 16 kHz | Power above 4 kHz |
|---|---|---|---|---|
| `authentic` | none; every sample is unchanged | 0 dB | 0 dB | same |
| `softened` | one-pole, 3 dB down at 2 kHz | -6.9 dB | -16.2 dB | 10.6 to 11.5 dB lower |
| `low-pass` at 500 Hz | two-pole, 3 dB down at the cutoff | -28.6 dB | -48.6 dB | 34.9 to 37.6 dB lower |
| `low-pass` at 2000 Hz | as above | -8.4 dB | -25.1 dB | 13.6 to 15.5 dB lower |
| `low-pass` at 8000 Hz | as above | -0.9 dB | -6.7 dB | 2.9 to 3.2 dB lower |

The dB columns are calculated from the filter's equations.  At 44.1 kHz it falls
less steeply towards 22 kHz than the analog filter of the same kind.
The last column is the range over square waves of 220, 440, 1000 and 2000 Hz,
measured by `audio_mixer_test.py`.  Only `authentic` is what the original played.

- **Source:** `audio_set_speaker()`, the square wave, PIT and port handling and event
  timing are untouched.  The filter works on the finished wave, before the speaker
  gain, and the other synths never pass through it.
- **Shape:** one or two one-pole stages.  Each moves part of the way towards its
  input, so the filter cannot ring, overshoot or clip more than the raw wave.
  Edges are rounded; notes start and stop when they did before.
- **Trim:** there is no separate one.  Speaker level already sets the volume after the
  filter.
- **Live changes** fade over 10 ms, both between tones and when the cutoff moves.
- **Silence:** a rest decays to exact zero, so no denormal numbers are left behind.
  Each start clears the filter.
- **Preview:** **Play speaker tone** on the Audio tab plays a one-second 440 Hz square
  wave through the filter and the speaker level in any sound mode.  It follows the
  rules of the test tone: nothing plays headless or in scripted runs.
- **Limits:** the square wave is made at 44.1 kHz without oversampling, so high notes
  contain some false tones.  The filter only lowers those above its cutoff.  A low
  cutoff also makes high notes quieter.

`audio_mixer_test.py` covers the filter offline and writes
`work/audio_mixer/speaker_<tone>.wav` for listening.

**Manual checks, not done yet.**  These need a person listening:

1. Compare the `speaker_*.wav` files: softened and low-pass are less harsh, and the
   notes keep their pitch.
2. Start with `--sound pc`, press Ctrl+F9, open Audio and change Speaker tone and Speaker
   cutoff during music: no clicks, and each step is audible.
3. Choose Play speaker tone with each tone, in PC speaker and in AdLib mode.
4. Judge whether 2000 Hz is a good default cutoff.

## 9. Output device and latency

`src/recomp/audio_output.h` has the functions, at the end of `audio.c`.  They only
close and open the output stream.  The synthesizers, mixer, volume and mute are left
alone, so a held note goes on after a switch.  `audio_init()` resets all of those;
never call it to change the device.

| Control | Values (default) | Command line | Environment | Prefs |
|---|---|---|---|---|
| Output device | a device (system default) | `--audio-device NAME` | `SIMEARTH_AUDIO_DEVICE` | `audio_device` |
| Latency | `low`, `normal`, `high`, `very-high` (`normal`) | `--audio-latency` | `SIMEARTH_AUDIO_LATENCY` | `audio_latency` |

**Output device** on the Audio tab opens a page with the devices, what plays now
(backend, driver, rate and buffer), a test tone and **Look again**.  The same facts go
to the log as `[AUDIO] output ...` whenever they change.

| Latency | Windows: blocks | Together | SDL: block |
|---|---:|---:|---:|
| `low` | 4 of 256 frames | 23 ms | 256 frames |
| `normal` | 4 of 512 | 46 ms | 512 |
| `high` | 8 of 512 | 93 ms | 1024 |
| `very-high` | 16 of 512 | 186 ms | 2048 |

The system adds its own delay.  With SDL the block is a request, and the driver
decides how many it queues.

What the game does is sampled once per 512 frames (12 ms) at most, whatever the
latency; a PC speaker note that is shorter can be lost, as before.  Windows gets more
latency from more blocks for that reason.  SDL can only use larger ones, so register
writes and speaker changes carry their time, and each 512-frame part of a large block
gets what was done up to its place in it.

- **Sample rate:** there is no setting.  The synths, fades and filters work at 44,100
  Hz, and Windows and SDL convert that to what the device uses.  Another rate would
  add a resampler and no quality.
- **Backends:** Windows plays through waveOut in both window builds, other systems
  through SDL2.
- **Saved text:** Windows saves the endpoint id and the name, and only the id counts,
  so two equal devices stay apart.  A reinstalled driver can change the id; choose the
  device again then.  SDL has names only, and may call a device
  that was plugged in again `X (2)`: if no name is equal, the only device that is equal
  without the number is used.  A name typed by hand must be complete;
  `Name (#2)` is the second of two equal ones, as the page shows it.
  Windows cuts names after 31 characters.
- **Missing device:** the choice is kept, a warning is logged, and the system default
  plays.  While a device is chosen, Lovelock looks every 2 s whether it is there.
  One that cannot be opened is tried again after 1 s, then after twice as long each
  time, up to 10 s.  One that opens and then fails is tried ever more rarely, up to
  every 60 s, because each attempt interrupts the default.
- **Lost stream:** four failed blocks in a row on Windows, 2 s without progress there (time
  asleep does not count), or SDL reporting the device as stopped.  This also covers the system default.
- **No stream:** `audio_output_service()` renders and discards the sound on the main
  thread, so registers stay current and no events are lost.  It also keeps looking for
  a device, up to every 10 s, even if there was none at the start.  With SDL these
  attempts run on a thread of their own, because a driver may wait for a sound server.
- **Headless runs** open and list no device, unless `SIMEARTH_AUDIO` is set.

Only one reader may render at a time: the running stream, or the service while there
is none.  If an old Windows audio thread does not end within 1 s, nothing new starts
until it has.

### Tests

`audio_mixer_test.py` also runs `audio_output_test.c`: choosing, equal names, missing,
unplugged, broken and returning devices, drivers that play one stream at a time, a
hanging thread, and a switch in the middle of notes that must match an uninterrupted
render sample by sample.  The winmm variant pulls a fake device while it plays; the
SDL variant switches on the `dummy` driver.  `page_audio_test.c` covers the page.

**Manual checks, not done yet.**  These need real devices on Windows and Linux:

1. Choose each device during music: it moves there without a restart, the music goes
   on, and Play test tone comes from the new device.
2. Unplug the chosen USB or Bluetooth device: the default takes over within about
   3 s.  Plug it in again: it is used again within about 3 s.
3. The same with the page open: the list and "Now playing on" follow.
4. With System default chosen, change the default in the system's sound settings: the
   sound follows as it did before.
5. Try each latency during music: `low` is clean on an idle PC, `very-high` is clean
   on a busy one.
6. Start with the chosen device unplugged, then plug it in.  The same with System
   default and no device at all.
7. Let the PC sleep and wake up: the sound returns.

## 10. Volume of each output device

A device that was chosen under Output device can have a volume of its own.  It gets one
when Volume is changed while that device plays, in the settings or with a shortcut.  Until then,
and with the system default, the main volume (`volume`) counts.

What is heard, in this order:

1. `--volume` or `SIMEARTH_VOLUME`: for every device in this run.  Volume is then locked
   in the settings, and nothing is saved.
2. The volume of the device that plays, if it was chosen and has one.
3. Prefs `volume`, else 100.

If the chosen device is unplugged, the system default plays with the main volume, and
the device gets its own back when it returns.  `audio_output_on_open()` sets the volume
before the new stream plays, so no block is heard at the wrong one.  The settings row always
shows the volume that is heard.

They are saved as one hidden prefs line, only when a volume is changed:

    device_volumes = 80 {0.0.0.00000000}.{2c1d...} | 45 USB Headset

- **Key:** the endpoint id on Windows; with SDL the name that was chosen, even if SDL
  calls the device `X (2)` now.  For a name without an entry, the only one that is equal
  without such a number counts.  `%`, `|` and control characters are written as `%XX`.
- **Damaged entries** are ignored and go when the line is written again.  The line stays
  below 880 bytes, about 14 devices on Windows; the one changed longest ago goes first.
- **Reset** of the Audio tab or of everything also forgets these volumes.
- **Safe mode** neither uses nor changes them.
- **Mute is not kept per device.**  Unplugging muted headphones must not turn the
  speakers on.  [Mute sources](#mute-sources) do not depend on the device either, so none can
  stick when one is lost.
- **System default:** which device that is cannot be told, so all of them share the main
  volume.  Choose a device by name to give it its own.
- A reinstalled driver can change the endpoint id.  The main volume then counts again.

Tests: `device_volumes_test.c` (the line), `settings_tabs_test.c` (F9, prefs, precedence,
resets, safe mode) and `audio_output_test.c` (when it is set, with mute and unplugging).

**Manual check, not done yet:** choose two real devices, give each a volume, switch,
unplug one, and restart.
