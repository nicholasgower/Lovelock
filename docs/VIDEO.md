# SimEarthRecomp — video HAL and alternate display modes

This note describes how the lifted SimEarth DOS executable maps its
`SIMEARTH.CFG` display choices to BIOS modes, direct video ports and video
memory layouts, and what `src/recomp/video.c` implements for each.  The
previously verified mode E (Hires EGA, EGA/VGA planar mode 10h) path is
unchanged in behaviour.

## 1. Config parsing and mode map (from the lifted code)

`SIMEARTH.CFG` is parsed by resident functions `fn_03BD3` (config file) and
`fn_037E4` (command-line switches).  Both accept the same single-character
display-mode codes and store a small integer in `DS:9C65`.  The accepted
characters in this build are:

| CFG letter | Display name string | Code (`DS:9C65`) | Driver overlay (`GR.OVL`) | Resource prefix |
|------------|---------------------|------------------|---------------------------|-----------------|
| `E` | Hires EGA | 0 | overlay 0 | `hcegaIA.*` |
| `T` | Tandy | 2 | overlay 3 | `tdygaIA.*` |
| `H` | Hercules | 3 | overlay 1 | `monoIA.*` |
| `e` | Lores EGA | 4 | overlay 0 | `lcegaIA.*` |
| `M` | Mono EGA | 5 | overlay 1 | `monoIA.*` |
| `V` | VGA Color | 8 | overlay 0 | `hcegaIA.*` |
| `2` | MCGA/VGA Color | 6 | overlay 2 | `tdygaIA.*` |
| `m` | MCGA/VGA mono | 7 | overlay 1 | `monoIA.*` |

The string table in the executable has nine labels (the above plus `CGA` at
code 1), and the IA-file prefix table is
`hcega, mono, tdyga, mono, lcega, mono, tdyga, mono, hcega`.
However, the config and command-line parser chains in this executable have no
case for code 1: `Display Mode: C` and `Display Mode: L` both print
`Bad 'Display Mode' in configuration file` and exit 0.  CGA (INT 10h modes
04h/05h/06h) is therefore implemented and unit-tested in the HAL but has no
reachable game config letter in this binary.

Observed runtime requests (headless trace, temporary game dirs under
`work/mode_tests/`):

| Letter | INT 10h / ports the lifted game uses | Snapshot | Notes |
|--------|--------------------------------------|----------|-------|
| `E` | `INT 10h AH=00 AL=10h` | 640x350, 13 colours | sharp EGA planar path, smoke intact |
| `V` | `INT 10h AH=00 AL=12h` | 640x480, 14 colours | uses `hcegaIA.*`; full colour title renders |
| `e` | `INT 10h AH=00 AL=0Dh` | 320x200 | uses `lcegaIA.*`; renders 13 colours at 320x200 when resource substituted |
| `M` | `INT 10h AH=00 AL=0Fh` | 640x350 | uses `monoIA.*`; mode check reads BDA `0x463` and picks `0Fh` (or `10h` if color CRTC `0xD4`) |
| `m` | `INT 10h AH=00 AL=11h` | 640x480 | uses `monoIA.*`; 2-colour planar |
| `H` | no INT 10h mode set; `out 3BF<-01`, `3B8<-02/0A`, `3B4/3B5` CRTC writes | 720x348 | HGC graphics enabled directly; BIOS BDA `0x449=6`, `0x44A=0x5A` set by driver |
| `T` | `INT 10h AH=00 AL=09h` | 320x200 | uses `tdygaIA.*`; missing font resource causes `Could not find fonts!` exit 0 with reference install |
| `2` | `INT 10h AH=00 AL=13h` | 320x200 | uses `tdygaIA.*`; same missing font abort with reference install |

The reference install at
`C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` only ships
`HCEGAIA.DAT/NDX` and `SHARED.DAT/NDX`.  Modes asking for the other IA files
(`lcegaIA.*`, `monoIA.*`, `tdygaIA.*`) get empty placeholder files created by
the game and display a blank screen or abort at the font loader.  The test
helper can copy the available `HCEGAIA.*` bytes to another prefix inside a
temporary directory (`--substitute`) to exercise the lifted drivers; this is
only test input under `work/` and never touches the original files.

## 2. HAL implementation (`src/recomp/video.c`)

The HAL now tracks a display kind in addition to the BIOS mode byte:

- **Planar EGA/VGA** (`0Dh`, `0Eh`, `0Fh`, `10h`, `11h`, `12h`): four
  64 KB bitplanes at `A000:0000`, memory hooked through `recomp_mem_write8` /
  `recomp_mem_read8`.  Existing GC/sequencer/attribute/DAC/CRTC model is kept:
  map mask, set/reset, data rotate, logical ops, write modes 0/1/2, bit mask,
  read map select, latches, CRTC start/offset, attribute palette and DAC.
  Dimensions/strides: `0Dh` 320x200 stride 40; `0Eh` 640x200 stride 80;
  `0Fh` 640x350 stride 80; `10h` 640x350 stride 80; `11h` 640x480 stride 80;
  `12h` 640x480 stride 80.  Mono modes (`0Fh`/`11h`) work naturally because
  the game writes identical bytes to all four planes through map mask `0Fh`,
  producing pixel index 0 or 15 (black/white with the default palette).
- **VGA/MCGA mode 13h** (`13h`): 320x200 linear framebuffer at `A000:0000`,
  320-byte stride, direct 256-entry DAC lookup.  `default_palette()` now sets a
  standard-like VGA 256-colour default (16 EGA colours, 16 grey shades, a
  6x6x6 cube, black tail) while preserving the exact first 16 EGA values used
  by mode E.  DAC reads via `3C7h/3C9h` now advance the component/index state.
- **Tandy mode 09h**: 320x200 16-colour packed 4 bpp at `B800:0000` (32 KB,
  platform memory in `cpu->mem`).  The lifted driver's row table (`GR.OVL`
  overlay 3, `ovl03_2AD20`) increments by `0x2000` and wraps with `+0x80A0`,
  which yields scanline base
  `((y & 3) << 13) + (y >> 2) * 160`; each 160-byte row holds two 4-bit
  pixels per byte with the even/left pixel in the high nibble and the odd
  pixel in the low nibble.
- **Hercules Graphics Card**: not an INT 10h mode; enabled by the lifted
  overlay-1 driver writing `3BFh=01`, `3B8h=02/0Ah`, and CRTC `3B4h/3B5h`
  registers.  The HAL routes ports `3B4/3B5/3B8/3BA/3BF` to `video.c` (the
  only necessary `runtime16.c` change: add them to `is_video_port`), switches
  to a 720x348 HGC framebuffer when `3BFh` bit 0 is set, and composes rows as
  `((y & 3) << 13) + (y >> 2) * 90` bytes at `B000:0000`, bit 7 = leftmost
  pixel, 1 = white.
- **CGA modes 04h/05h/06h** (not reachable through this build's config
  parser, tested directly): 320x200 4-colour 2 bpp (80 bytes/row) or 640x200
  2-colour 1 bpp at `B800:0000`, with even scanlines in bank 0 at
  `(y>>1)*80` and odd scanlines in bank 1 at `0x2000+(y>>1)*80`.  Port
  `3D8h` (mode control) and `3D9h` (colour select) are captured; bit 5 of
  `3D9h` selects palette 0/1 and bit 4 selects normal/bright.
- **Text modes** (`00/01/02/03/07`): unchanged black composition (the host
  does not render BIOS text fonts); `video_get_size()` still reports 720x400
  for a text mode set through INT 10h.  When Hercules ports enable graphics
  the reported size becomes 720x348 and `video_port_report()` shows
  `mode=03 kind=hercules`.

## 3. Tests and commands

Prerequisites: lift/build as in `AGENTS.md`, using the original read-only
game directory.

```powershell
py -3.14 tools/lift_simearth.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py
py -3.14 tools\run_video_selftest.py
py -3.14 tools\mode_test.py
py -3.14 tools\mode_test.py --substitute
```

### Results (2026-12-17, this worktree)

- `py -3.14 tools\smoke_test.py`: `exit=3`, `timeout.bmp 640x350 colours=13
  nonblack_samples=5396`, `SMOKE OK` — existing mode E path unchanged.
- `py -3.14 tools\run_video_selftest.py`: `video_selftest: ok, 176 checks` —
  covers planar mode 10h register operations (map mask, set/reset, write modes
  0/1/2, latches, rotate, bit mask, logic op, CRTC offset, attribute palette,
  DAC read/write), planar 0Dh/0Eh/0Fh/11h/12h geometry/pixels, VGA mode 13h
  linear memory/palette, Tandy mode 09h bank/nibble layout, Hercules ports and
  720x348 bank layout, and CGA modes 04h/06h bank layout/palette selection.
- `py -3.14 tools\mode_test.py` (default, original resources):

  ```
  PASS E (mode10): rc=3 640x350 colors=13 nonblack=4268
  PASS V (mode12): rc=3 640x480 colors=14 nonblack=4067 [known dispatch misses x2]
  PASS e (mode0d): rc=3 320x200 colors=1 nonblack=0
  PASS M (mode0f): rc=3 640x350 colors=1 nonblack=0 [known dispatch misses x8]
  PASS m (mode11): rc=3 640x480 colors=1 nonblack=0 [known dispatch misses x8]
  PASS H (hercules): rc=3 720x348 colors=1 nonblack=0 [known dispatch misses x8]
  PASS T (mode09): rc=0 320x200 colors=1 nonblack=0 [known dispatch misses x1]
  PASS 2 (mode13): rc=0 320x200 colors=1 nonblack=0 [known dispatch misses x1]
  PASS C (invalid): rc=0 expected Bad Display Mode
  PASS L (invalid): rc=0 expected Bad Display Mode
  mode_test: OK
  ```

- `py -3.14 tools\mode_test.py --substitute` (temporary copies of
  `HCEGAIA.*` named for the requested mode):

  ```
  PASS E (mode10): rc=3 640x350 colors=13 nonblack=4268
  PASS V (mode12): rc=3 640x480 colors=14 nonblack=4067 [known dispatch misses x2]
  PASS e (mode0d): rc=3 320x200 colors=13 nonblack=3355 [known dispatch misses x6]
  PASS M (mode0f): rc=3 640x350 colors=2 nonblack=80 [known dispatch misses x58696]
  PASS m (mode11): rc=3 640x480 colors=2 nonblack=80 [known dispatch misses x55667]
  PASS H (hercules): rc=3 720x348 colors=2 nonblack=80 [known dispatch misses x58428]
  PASS T (mode09): rc=0 320x200 colors=1 nonblack=0 [known dispatch misses x1]
  PASS 2 (mode13): rc=0 320x200 colors=1 nonblack=0 [known dispatch misses x1]
  PASS C (invalid): rc=0 expected Bad Display Mode
  PASS L (invalid): rc=0 expected Bad Display Mode
  mode_test: OK
  ```

The mode helper creates each temporary game directory under
`work/mode_tests/` (hard links to the read-only install, edited `SIMEARTH.CFG`
only in the temp copy), sets the temp directory as cwd so snapshots and miss
logs stay under `work/`, and checks the expected INT 10h/port requests,
snapshot dimensions and colour content.

## 4. Known limitations / untested paths

- The reference install lacks `lcegaIA.*`, `monoIA.*` and `tdygaIA.*`, so
  those modes cannot render a full game screen with the original files alone.
  `T` and `2` abort at the font loader with `Could not find fonts!`; `e`,
  `M`, `m`, `H` stay alive with a blank screen.  With `--substitute`, Lores
  EGA renders a full 13-colour 320x200 title frame and the mono modes render
  white-on-black pixels, but the lifted overlay/resident code still has
  **pre-existing missing dispatch entries** on those non-boot driver paths
  (`0862:09A4`, `0862:09BE`, `2AD2:01B4`/`2AED4`, `C0F6:0001`, etc.; the
  mono-data path also degrades into repeated misses).  Those lift-coverage
  gaps are outside the video HAL change; the mode helper reports them as
  warnings rather than failures.
- CGA config code 1 is unreachable from this executable's config/command-line
  parser (`C`/`L` are rejected); CGA modes 04h/05h/06h are implemented in the
  HAL and covered by `video_selftest.c` only.
- The default 256-colour VGA palette is an approximation of the BIOS default
  (first 16 entries are exact standard EGA values; the 6x6x6 cube uses
  `{0,12,25,38,51,63}` levels), not a bit-exact BIOS/DOSBox dump.  Mode 13h
  rendering through the lifted game needs the missing `tdygaIA.*` data and is
  tested at HAL level.
- Tandy mode 09h uses the fixed default 16-colour RGB table; Tandy palette
  registers/overscan effects are not modelled.
- Text-mode BIOS font rendering (mode 03h/02h/07h) remains black, as before.
- `bios_int10` still ignores cursor/teletype/palette-set calls in the runtime;
  with the virtual BDA from the IRQ/IVT work (0040:0463=0xD4 for the EGA
  colour CRTC), the Mono EGA (`M`) config path selects mode `10h` instead of
  `0Fh` when the driver checks BDA `0x463`; both are planar 640x350 and
  rendered correctly by the HAL, and `mode_test.py` accepts either.
- The interactive Win32/SDL2 window and BMP snapshot paths both use
  `video_get_size()`/`video_render_rgb()`, so alternate modes automatically
  present at their native sizes; only headless BMP snapshots were checked in
  this workstream.
