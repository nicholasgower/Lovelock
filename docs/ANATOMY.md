# SimEarth DOS release — anatomy notes

Derived from the original files at
`C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` and from the
lifted boot trace (`tools/lift_simearth.py`, `src/recomp/runtime16.c`).  This
file supersedes the open questions in `docs/RECON.md` where they overlap.

## 1. MZ image and runtime memory model

| Item | Value |
|------|-------|
| File | `SIMEARTH.EXE`, 406,346 bytes |
| MZ header paragraphs (`e_cparhdr`) | 0x520 (0x5200 bytes) |
| Relocation entries (`e_crlc`) | 5,115 (validated in `sim_load_image`; load segment is 0, so adding it is a no-op) |
| Entry | `29D9:035F`, linear `0x2A0EF` |
| Initial stack | `SS:SP = 5E8D:1400` |
| Initial DS/ES | PSP segment (`0xFFF0` in this host) |
| Image size after header | 0x5E14A bytes (385,354) |
| Compiler | Microsoft C 1990, segmented/large-model far calls; `_chkstk` probe at `2444:02C6` |

The recompiled image is loaded flat at linear offset 0 (segment 0) with a
1 MB guest memory space.  Because the MZ load segment is 0, the 5,115 MZ
relocation words need no adjustment.

Host memory conventions:

- `PSP_SEG = 0xFFF0` so that DOS's usual `PSP + 0x10` wrapping to the load
  segment gives linear 0.
- `ENV_SEG = 0xF000`: a small crafted environment block (`COMSPEC`, `PATH`,
  `PROMPT`, and the `SIMEARTH.EXE` path).
- `TOP_SEG = 0xA000`: reported at `PSP+0x02` as the usual first segment past
  conventional memory (640 KB).
- DOS far-heap bump allocator state observed after startup: allocation starts
  at segment `0x5FD0` and the next allocation is around `0x9FFF`; far CRT BSS
  variables are reached at segment `0x4B2D` (e.g. `4B2D:63A2` holds the heap
  start).

Observed linear image layout (zero runs measured from the image):

- `0x00000..0x2AD20`: resident MZ module (code, data, strings; includes the
  low segment-0 helpers and the CRT/overlay-manager segments).
- `0x2AD20..0x321C0`: overlay load window, zero-filled in the EXE image.  The
  survival of resident code up to the thunk area (`0x2AD16`) is why the lift
  driver sets its resident ceiling at `0x2AD20`.
- `0x321C0..0x3B2A1`: non-zero resident data/structures.
- `0x33A50..0x3B2A1` and `0x3B2C9..0x51698`: large zero gaps / BSS.
- `DGROUP = 0x5169` (64 KB), with `0x51690..` holding initialized data and BSS.
- `SS = 0x5E8D` starts near the top of the image; the game switches stack in
  its own startup if the alternate-stack word at `29D9:0894` is nonzero (it is
  zero in this config, so startup keeps the MZ stack).

## 2. Overlay files and load scheme

The four non-MZ files are **code + relocation-record overlays**, not data
files: `GR.OVL` (graphics/UI), `GLOBE.OVL` (globe), `MAP.OVL` (map) and
`SIM.OVL` (simulation).  They are described by a table in segment `0x29D9`:

- descriptor count: word at `29D9:089E` (= 30 entries, 29 active/populated)
- table base: `29D9:08A2`, stride 16 bytes
- observed descriptor fields:
  - `+0` base load segment (`0x2AD2` GR, `0x2C6A` GLOBE, `0x2D49` MAP,
    `0x2D9C`/`0x2E55`/`0x2F5D` SIM/MAP sections)
  - `+2` offset in segment `0x29D9` of the filename string minus one
    (`GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL`; the game's own manager may
    later rewrite the name buffer with a drive/root prefix)
  - `+4` file offset in paragraphs
  - `+6` flag/word (`0x400` in observed entries)
  - `+8` loaded code size in paragraphs
  - `+10` relocation-record count
  - `+12` `0xFFFF`
  - `+14` menu/priority-like value
- each section's file layout is `[4-byte (offset, segment) relocation records]
  [code]`, with code starting after the records rounded up to a paragraph
  (`file_off + ((relcnt + 3) / 4) * 16`).  A few final sections are a few bytes
  shorter than the declared paragraph size and are zero-padded (`ovl3`, `ovl9`,
  `ovl27`).
- resident far-call thunks at `0x2AA14..0x2AD16` (78 ten-byte thunks) encode an
  overlay index and target offset.  The lift driver turns each thunk into
  `overlay_load(cpu, idx); <lifted overlay target>(cpu);`; the runtime tracks
  which overlay index is loaded in each base segment and `recomp_dispatch`
  searches that overlay's lifted table.

Loaded overlays observed on the boot path: 0 (`GR.OVL` at `2AD2`), 27/23
(`SIM.OVL` at `2F5D`/`2E55`) and 11 (`MAP.OVL` at `2D49`).  The host runtime
loads each section's raw bytes at `base_seg * 16`; because load segment is 0,
relocation records do not change the loaded words, so they are validated for
sanity only.

## 3. Startup trace

`fn_2A0EF` is the MZ entry at `29D9:035F`:

1. Far-calls `2991:040F` (`fn_29D1F`), which stores a far pointer
   `2991:042C` into a small table (overlay manager callback/cleanup slot).
2. Pushes its registers and near-calls `29D9:0043` (`fn_2A132`), the
   overlay-manager initialization.  That routine probes DOS memory, parses
   the `29D9:089E/08A2` table, builds paths such as `C:\GR.OVL`, and opens
   `GR.OVL`.  The recomp bypasses the live manager: the 78 thunks call
   `overlay_load`, and the overlay-manager code still runs for table setup.
   A `push 0x9D; ...; ret` computed jump inside `fn_29976` lands at
   `2991:009D` (`fn_299AD`); see `docs/LIFT.md`.
3. Restores registers/stack and far-jumps to `2444:0016` (linear `0x24456`),
   the Microsoft C CRT startup.
4. The CRT startup:
   - calls `_chkstk` (`2444:02C6`, `fn_24706`) for frame probes;
   - parses the PSP/environment (`fn_248FC`, `fn_2474E`; the latter pops its
     own far return address to `DS:B654:B656` and far-jumps through it);
   - initializes the far/near heap (`fn_22B0A`, `fn_22B50`, `fn_214AE`,
     `fn_260BE`, ...);
   - reads `simearth.cfg`, opens `shared.dat`/`shared.ndx`,
     `hcegaIA.dat`/`hcegaIA.ndx` (EGA graphics data), and later
     `simearth.win`;
   - sets EGA mode 10h (640x350, 16-colour planar) through INT 10h and calls
     INT 10h AH=11h AL=30h (load 8x8 font pointers);
   - installs INT 24h vector `2444:229B`, INT 08h vector `1692:05F0`, INT 09h
     vector `1692:071A`, and initializes the mouse via INT 33h (AX=0,4,7,8,
     0Ch with user handler `1692:0483` and mask `0x7F`, 0Fh, 24h);
   - loads/executes overlay 0 during graphics init, then SIM/MAP overlays
     during setup.
5. The game reaches the animated title/splash screen.  Pressing Enter leaves
   the splash and reaches the main SimEarth map/planet interface (world map
   window, category tabs Geosphere/Hydrosphere/Atmosphere/Bio/Civ, tool panel
   and status panel).  Scripted mouse clicks on the bottom category tabs are
   delivered through the INT 33h function 0Ch user callback and change the
   map view.

## 4. Interrupt and port surface observed

All observed paths run without unhandled DOS/BIOS/mouse calls after the
dispatch misses listed in `analysis/lift_report.txt` are promoted.

### INT 21h (DOS)

Used functions on observed paths: console I/O (`00/01/02/07/08/09/0A/0B/0E`),
`25/35` vector get/set, `2A/2C` date/time, `2F` get DTA, `30` DOS version,
`33` Ctrl-Break check, file create/open/close/read/write/delete/attrs/seek/ioctl
(`3C/3D/3E/3F/40/41/42/43/44`), `47` get current directory, `48/49/4A`
memory allocate/free/resize, `4E/4F` directory search, `62` get PSP, and
`00/4C` terminate.

The host maps open game files to a small fixed handle table, resolves
game-relative names against `SIMEARTH_DIR` (with basename fallback), returns
DOS-style carry/error flags and fills the DTA for `4E/4F` as needed by the
game's resource lookup.

### INT 10h (video BIOS)

Observed: set mode (`AH=00` -> mode 10h), `AH=11h AL=30h` chargen pointer,
cursor/teletype/mode queries and palette hooks used by the EGA driver.

### INT 16h (keyboard)

Observed: `AH=00/10` blocking read and `AH=01/11` peek, plus `02/12` shift
state queries.  Scripted input comes from `SIMEARTH_KEYS` /
`SIMEARTH_KEY_PERIOD`; a peeked key stays pending until consumed.

### INT 33h (mouse)

Observed initialization calls `AX=0000`, `0004`, `0007` (x range 0..636),
`0008` (y range 0..346), `000C` (user event handler `1692:0483`, mask
`0x7F`), `000F`, and `0024`.  The runtime calls the registered far handler
from `recomp_enter` when scripted mouse movement/buttons generate events
(AX=event mask, BX=buttons, CX/DX=guest coordinates), with a C-unwind sentinel
return address.  `SIMEARTH_MOUSE_SCRIPT` supplies timed
`ms:x:y:buttons;...` events for tests.

### INT 1Ah / timer

`INT 1Ah` reads the host-derived BIOS tick count; the watchdog/tick thread
also updates the BDA tick counter at `0000:046C`.  The game's INT 08h hook
(installed at `1692:05F0` = `fn_16F10` via `INT 21h/AH=25h`) is dispatched at
the BIOS 18.2 Hz tick rate by `timer_irq_poll` from `runtime_service_polls`
(lifted-function entry via `recomp_enter`, loop back-edges via `recomp_tick`
with `RECOMP_IRQ`, and blocking input waits): it keeps `CS:0127/0129` and the
per-tick animation/simulation state moving, and chains to the saved old
vector.  With this in place successive idle snapshots differ
(animation/simulation advances).  The guest's INT 09h keyboard hook
(`1692:071A`) is likewise invoked as a hardware IRQ on key events with a real
IRET frame, PIC EOI accounting and a chain to built-in `F000:E009` (BDA shift
flags/ring, hotkey flush; see `docs/IRQ.md`).  With `RECOMP_IRQ` enabled,
`recomp_tick` also pumps `platform_ui_poll` during guest spin-wait loops.

### Port I/O

- EGA/VGA: attribute controller `0x3C0/3C1`, sequencer `0x3C4/3C5` (map mask,
  chain4), graphics controller `0x3CE/3CF` (set/reset `GC0`, enable set/reset
  `GC1`, rotate/logical op `GC3`, read plane `GC4`, write mode `GC5`, bit mask
  `GC8`), CRTC `0x3D4/3D5` (start address, offset), status `0x3DA`, DAC
  `0x3C7/3C8/3C9`.
- PIT/keyboard/speaker: `0x40`/`0x43` timer counter/control, `0x60/0x61/0x64`
  keyboard/speaker ports.  Sound Mode I programs PIT channel 2 (`0x42`/`0x43`)
  and the speaker gate (`0x61`); `audio.c` synthesizes that square wave.
- Sound-card ports: AdLib/Sound Blaster OPL2 `0x388`/`0x389` (modes A/B),
  Covox Sound Master AY `0x220`/`0x240`/`0x280`/`0x2C0` (`+0`/`+1`, mode C)
  and Tandy SN76489 `0xC0`/`0xC1` (mode T).  Port models accept these
  writes/readbacks so the lifted drivers initialize without unhandled-port
  logs, and `audio.c` synthesizes Mode I PC speaker plus lightweight
  OPL2/AY/SN76489 output for A/B/C/T (approximate fidelity; winmm/SDL2 output
  with a silent stub only when SDL2 is not compiled in).  Details and mode
  table are in `docs/AUDIO.md`.
- The trace showed PIT `0x40` writes and `[PORT]` passthrough on the shutdown
  path; after accepting channel-0 writes, no unhandled ports remain on the
  scripted boot path.

## 5. Configuration and known limitations

- `SIMEARTH.CFG` (`Display Mode: E`, `Sound Mode: I`) is parsed by the lifted
  game.  Display mode E selects EGA 640x350 16-colour planar mode 10h, which
  the video HAL implements (four bitplanes, latches, write modes 0/1/2,
  set/reset, logical ops, bit mask, map mask, CRTC start/offset, attribute
  palette and BMP snapshot).
- Alternate display modes (VGA color `V`, Lores EGA `e`, Mono EGA/MCGA-mono
  `M`/`m`, Hercules `H`, Tandy `T`, MCGA 13h `2`; `C`/`L` rejected by the
  parser) are implemented in the video HAL and smoke-tested headlessly by
  `tools/mode_test.py`; `tools/mode_test.py --substitute` uses the runtime
  `--substitute-resources` private-temp fallback (HCEGAIA copies plus a
  synthetic tdygaIA with embedded BIOS 8x8 font, blank 16 KiB tile fallback
  and placeholder palette) for the missing `lcegaIA`/`monoIA`/`tdygaIA`
  resources, letting Tandy `T` and MCGA mode 13h `2` render clean 320x200
  frames with 0 dispatch misses while default behavior remains the original
  font-loader abort/blank placeholder path.  `tools/mode_window_smoke.py` adds
  interactive Windows window/input/resize checks for the default E/V/e/M/m/H
  modes (using `--substitute-resources` fallback data where needed) and opt-in
  `T`/`2` on Win32 GDI (SDL2 T/2 not re-run), and no mode is a full playthrough
  with authentic alternate-mode artwork/fonts.
- `Sound Mode` accepts `I`, `N`, `A`, `B`, `C` and `T` (upper or lower case);
  mode I drives the PC speaker and A/B/C/T have port models, lifted timer
  ISRs and lightweight approximate OPL2/AY/SN76489 synthesis in `audio.c`
  (see `docs/AUDIO.md`).  Covox/Maxis sound library strings are present in
  the EXE.
- The host frontend provides interactive Win32 GDI and SDL2 windows (scaling,
  fullscreen, host QOL/prefs/keymap and opt-in enhancement hooks), a headless
  console/BMP+scripted-input path for tests, and Linux/WSL2 SDL2/no-SDL2
  builds; physical Linux desktop/audio hardware and macOS remain unvalidated.
- `analysis/symbols.toml` and `analysis/report.txt` are the initial first-pass
  analyzer output; `analysis/lift_report.txt` is the authoritative list of
  lifted entries, promoted misses and unresolved stubs.
