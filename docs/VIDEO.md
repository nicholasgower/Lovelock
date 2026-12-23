# Lovelock — video HAL and alternate display modes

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
`Bad 'Display Mode' in configuration file` and exit via DOS code 1 (the host
now returns that code as its process exit status).  CGA (INT 10h modes
04h/05h/06h) is therefore implemented and unit-tested in the HAL but has no
reachable game config letter in this binary.

Observed runtime requests (headless trace, temporary game dirs under
`work/mode_tests/`):

| Letter | INT 10h / ports the lifted game uses | Snapshot | Notes |
|--------|--------------------------------------|----------|-------|
| `E` | `INT 10h AH=00 AL=10h` | 640x350, 13 colours | sharp EGA planar path, smoke intact |
| `V` | `INT 10h AH=00 AL=12h` | 640x480, 14 colours | uses `hcegaIA.*`; full colour title renders |
| `e` | `INT 10h AH=00 AL=0Dh` | 320x200 | uses `lcegaIA.*`; blank with reference files, renders 13 colours at 320x200 with explicit fallback resources |
| `M` | `INT 10h AH=00 AL=0Fh` | 640x350 | uses `monoIA.*`; mode check reads BDA `0x463` and picks `0Fh` (or `10h` if color CRTC `0xD4`); 2-colour with fallback resources |
| `m` | `INT 10h AH=00 AL=11h` | 640x480 | uses `monoIA.*`; 2-colour planar with fallback resources |
| `H` | no INT 10h mode set; `out 3BF<-01`, `3B8<-02/0A`, `3B4/3B5` CRTC writes | 720x348 | HGC graphics enabled directly; BIOS BDA `0x449=6`, `0x44A=0x5A` set by driver; 2-colour with fallback resources |
| `T` | `INT 10h AH=00 AL=09h` | 320x200 | uses `tdygaIA.*`; default reference install aborts at font loader (`Could not find fonts!`, exit 0), with fallback resources lives until watchdog and renders a 16-colour 320x200 frame |
| `2` | `INT 10h AH=00 AL=13h` | 320x200 | uses `tdygaIA.*`; same default font abort, with fallback resources renders a 320x200 linear mode-13h frame |

The reference install at
`C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` only ships
`HCEGAIA.DAT/NDX` and `SHARED.DAT/NDX`.  Modes asking for the other IA files
(`lcegaIA.*`, `monoIA.*`, `tdygaIA.*`) get empty placeholder files created by
the game and display a blank screen or abort at the font loader.  Default
behavior (no option) is unchanged.

The explicit host option `--substitute-resources` (or
`SIMEARTH_SUBSTITUTE_RESOURCES=1`; `--no-substitute-resources` overrides an
inherited env setting) makes the runtime prepare fallback IA files in a private
temp directory — never the game directory — and serve them only when the real
cwd/game-dir file is missing or empty:

- `lcegaIA.DAT/.NDX` and `monoIA.DAT/.NDX`: byte copies of the installed
  `HCEGAIA.*` files (same convention the test helper previously copied by
  hand).  This exercises Lores EGA and mono/Hercules drivers, but the raster
  data is not authentic `lcegaIA`/`monoIA` art.
- `tdygaIA.DAT/.NDX`: a synthetic archive built from `HCEGAIA.NDX/DAT` using
  the lifted NDX/DAT layout (20-byte header with a sorted record table of
  `{u32 offset, u16 id, u8 type, u8 flags}`, 14-byte DAT prefix, block header
  `xV4\x12` + flags + length + payload).  It injects type-0xB font resource ids
  `0x13`/`0x14`/`0x15` pointing at raw 8 KiB embedded IBM BIOS 8x8 glyph data
  (`bios_font_8x8`), replaces type-9 tile id `0x3B6` with a blank 16 KiB raw
  block that fits the Tandy/mode-13 `0x4C2C` tile budget, and adds a 768-byte
  placeholder type-9 palette buffer for id `0x2710`.  The runtime logs each
  prepared fallback and the first served file with an explicit "not authentic
  artwork/fonts" disclaimer; the temp directory and files are removed on normal
  exit/watchdog cleanup.  All substitutions stay in that private temp dir and
  leave the original game directory untouched.

The lifted mode drivers call the generated C runtime through `fn_26024`, which
builds a tiny stack thunk `CD imm8 CB` (`int N; retf`) for generic software
interrupts.  `runtime_dispatch_builtin` (`runtime16.c`) recognizes that
stack-thunk pattern when reached via a missed dispatch, executes the interrupt
service (`int_handler`), consumes the generated far-return frame, and reports
it handled.  This is required for the mode-13h map palette/setup path (`int
10h`) and removes the former bogus `SS:...` dispatch miss while leaving all
normal lifted dispatch unchanged.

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
- **Virtual UI canvas for window resizing (modes `10h`/`12h`):** the guest UI
  geometry is driven by DGROUP `5169:7FAA` width, `7FAC` height, `7FAE`
  stride (bytes/row) and the line-offset table pointed to by `7FA6` at
  `7FF4 + 2*y`.  After every INT 10h mode set `runtime16.c` applies
  `runtime_set_virtual_resolution()` through `video_set_custom_size()` and
  rewrites those globals/table (width multiple of 8; stride <= 255;
  `stride*height <= 65536`; height <= 650; width <= 2040).  The guest's line
  table only has room for 480 rows, and its fill patterns are stored right
  after it, so `runtime16.c` writes at most 480 entries and
  `recomp_row_start()` computes taller rows; `tools/lift_simearth.py` routes
  all 74 indexed table reads through it.  Host window resizes call
  `runtime_apply_virtual_resolution()` at guest poll points; the initial
  1280x700 default window keeps the native 640x350 canvas.  On a live size
  change `video_set_custom_size()` migrates the current planar framebuffer to
  the new stride/height (preserving existing UI pixels, filling newly exposed
  right/bottom workspace with sampled desktop gray and extending the sampled
  cyan header band across the new top width) and relocates the GR.OVL font/UI
  cache between plane offsets `0xA000..0xFFFF` and `+0x10000` when the canvas
  crosses the 64 KiB boundary (cache I/O functions `ovl00_2C1D7` write,
  `ovl00_2B3C1`/`ovl25_2F000` read).  The MAP/GLOBE blitters
  hardcode 80-byte rows; `patch_row_stride()` in `tools/lift_simearth.py`
  rewrites those constants to `recomp_row_bytes()`, which scales them to the
  live stride and returns them unchanged at the native width (site counts are
  exact, so a changed lift fails instead of drawing garbage).  The cache
  functions are recognized through the lifted-function stack
  (`g_recomp_track_fn`, enabled only while a virtual canvas is active).
  The guest also derives state from the canvas size once and keeps it, so a
  live resize refreshes the screen clip rectangle (`9C6A..9C70`), the INT 33h
  range and the catch-all click region (id `FF00` in the list at `DS:9686`,
  without which presses past x=640 are dropped) at once, and `canvas_repaint_poll()` does the rest at the next idle
  entry of the event loop `fn_04CA4` (`DS:10D4` = 0, so never inside a menu,
  drag or dialog): it hides the cursor, rebuilds the per-window clip regions
  (`fn_1989A`), recreates the globe's cached point list (`rtglobe.dat`),
  clears the workspace and calls the guest's full repaint (`fn_05258`).
  Dialog templates have fixed positions for a 640x350 screen, so
  `dialog_center_poll()` moves a dialog (modal or without a title bar, and
  anchored to the screen) to the middle of a larger canvas when `fn_1B82E`
  opens it, and restores the template when `fn_1B9B4` closes it.  Movable
  windows, including Help, keep their own positions.  A resize made while such
  a dialog is open, or while a window is being dragged, is applied afterwards;
  until then the host scales the old canvas to the window.
  `tools/video_selftest.c` covers the canvas migration and
  `tools/runtime_selftest.c` the geometry, click region and dialogs.  The
  `virtual_resize` playtest exercises grow/shrink/re-grow plus a post-resize
  menu redraw, and `virtual_workspace` uses the expanded area (cursor, window
  drag, tile-info popup, crop/regrow repaint, globe); `virtual_dialogs` covers
  centered dialogs, a resize during a dialog and title bars past x=640.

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

# interactive window coverage (Windows interactive desktop only; Win32 GDI)
py -3.14 tools\mode_window_smoke.py
py -3.14 tools\mode_window_smoke.py --only V,e,M,m,H --verbose
py -3.14 tools\mode_window_smoke.py --only T,2 --verbose   # opt-in new modes

# same test against the MSYS2 SDL2 build
py -3.14 tools\mode_window_smoke.py --exe build\sdl\Lovelock.exe
```

### Results (2026-12-18, this worktree)

- Lift/build: current `analysis/lift_report.txt` reports 1,564 functions
  (1,254 resident + 310 overlay), 21 chunks, 0 lift errors and 3 unresolved
  stubs (this modes workstream's intermediate count was 1,386 = 1,088 + 298).
  Seeds in `analysis/lift_misses.txt` cover the missing non-default driver
  entries:
  - `0 2C60D` (GR.OVL Lores-EGA helper);
  - `1 2AED4`, `1 2AEBC`, `1 2B24A`, `1 2B4B2` (GR.OVL mono/Hercules driver
    mode setters and draw wrappers);
  - `12 2D490`, `12 2D549` (MAP.OVL MCGA/VGA mono driver);
  - `13 2D490`, `13 2D56D` (MAP.OVL Hercules driver);
  - `14 2D490`, `14 2D566` (MAP.OVL Mono EGA driver);
  - `17 2D490`, `17 2D588` (MAP.OVL VGA colour mode-12 driver; the same
    linear addresses are already lifted for `ovl11` mode 10 because all
    MAP.OVL sections load at segment `2D49`, so dispatch needs per-overlay
    entries);
  - `3 2AD7E`, `3 2ADA6`, `3 2AD89`, `3 2AF8E`, `3 2B4FE`, `3 2B6E7`
    (GR.OVL Tandy driver tile/font/draw helpers);
  - `2 2ADA3`, `2 2ADC0`, `2 2AED6`, `2 2B2A8`, `2 2B3DF` (GR.OVL MCGA/VGA
    mode-13h driver helpers).
- `py -3.14 tools\smoke_test.py`: `exit=3`, `timeout.bmp 640x350 colours=13
  nonblack_samples~5398`, `SMOKE OK` — existing mode E path unchanged.
- `py -3.14 tools\run_video_selftest.py`: `video_selftest: ok, 233 checks` —
  covers planar mode 10h register operations (map mask, set/reset, write modes
  0/1/2, latches, rotate, bit mask, logic op, CRTC offset, attribute palette,
  DAC read/write), planar 0Dh/0Eh/0Fh/11h/12h geometry/pixels, VGA mode 13h
  linear memory/palette, Tandy mode 09h bank/nibble layout, Hercules ports and
  720x348 bank layout, CGA modes 04h/06h bank layout/palette selection,
  and `video_read_indices`/`video_write_index` round trips in seven modes.
- `py -3.14 tools\mode_test.py` (default, original resources):

  ```
  PASS E (mode10): rc=3 640x350 colors=13 nonblack=4360
  PASS V (mode12): rc=3 640x480 colors=14 nonblack=3960
  PASS e (mode0d): rc=3 320x200 colors=1 nonblack=0
  PASS M (mode0f): rc=3 640x350 colors=1 nonblack=0 [missing-resource dispatch misses x7]
  PASS m (mode11): rc=3 640x480 colors=1 nonblack=0 [missing-resource dispatch misses x7]
  PASS H (hercules): rc=3 720x348 colors=1 nonblack=0 [missing-resource dispatch misses x7]
  PASS T (mode09): rc=0 320x200 colors=1 nonblack=0
  PASS 2 (mode13): rc=0 320x200 colors=1 nonblack=0
  PASS C (invalid): rc=1 expected Bad Display Mode
  PASS L (invalid): rc=1 expected Bad Display Mode
  mode_test: OK
  ```

- `py -3.14 tools\mode_test.py --substitute` (passes the runtime
  `--substitute-resources` host option; private-temp fallback resources):

  ```
  PASS E (mode10): rc=3 640x350 colors=13 nonblack=4360
  PASS V (mode12): rc=3 640x480 colors=14 nonblack=3960
  PASS e (mode0d): rc=3 320x200 colors=13 nonblack=2277
  PASS M (mode0f): rc=3 640x350 colors=2 nonblack=1987
  PASS m (mode11): rc=3 640x480 colors=2 nonblack=1113
  PASS H (hercules): rc=3 720x348 colors=2 nonblack=1728
  PASS T (mode09): rc=3 320x200 colors=16 nonblack=2547
  PASS 2 (mode13): rc=3 320x200 colors=20 nonblack=2282
  PASS C (invalid): rc=1 expected Bad Display Mode
  PASS L (invalid): rc=1 expected Bad Display Mode
  mode_test: OK
  ```

  All substituted E/V/e/M/m/H/T/2 runs have **zero unhandled ports and zero
  dispatch misses** (the T/2 runs also have no `Could not find fonts!` or
  `Not enough space for tiles` abort and create no empty placeholder files in
  the temp game directory).  V renders a complete 13-colour 640x480 title/UI;
  Lores EGA (`e`) renders a 13-colour 320x200 frame; `M`/`m`/`H` stay alive
  with 2-colour 640x350/640x480/720x348 output; Tandy (`T`) renders a
  16-colour 320x200 Tandy frame and mode 13h (`2`) renders a nonblank
  320x200 linear VGA frame using the fallback font/tile/palette data.  These
  frames verify the lifted driver paths, not authentic alternate-mode art:
  glyphs use the embedded BIOS 8x8 font, the Tandy tile fallback is blank and
  the mode-13h palette resource is a placeholder.

The mode helper creates each temporary game directory under
`work/mode_tests/` (hard links to the read-only install, edited `SIMEARTH.CFG`
only in the temp copy), sets the temp directory as cwd so snapshots and miss
logs stay under `work/`, and checks the expected INT 10h/port requests,
snapshot dimensions and colour content.  `mode_test.py` fails on any dispatch
miss or unhandled port except the documented empty-resource noise in
unsubstituted mono/Hercules runs; the original game directory is never
modified and substitute runs clean up their host temp directory.

## 4. Interactive window coverage (`tools/mode_window_smoke.py`)

Headless BMP snapshots do not exercise the OS window, input mapping or
resizing.  `tools/mode_window_smoke.py` launches the visible Win32 GDI or SDL2
window in a temporary game directory under `work/mode_window/mode_<letter>/`
(a full copy of the game files, never a hard link to or edit of the original
install; substitute modes pass the runtime `--substitute-resources` host
option instead of copying resource files into the game copy), and drives it
with real OS keys and mouse input:

- Verifies the interactive client size follows the active mode's native
  resolution.  `src/main.c` (`ui_target_client_size`) now resizes the window
  when `video_get_size()` changes, using 2x integer scale when it fits the
  desktop work area and 1x otherwise: `E`/`M` 640x350 -> 1280x700, `V`/`m`
  640x480 -> 1280x960, `e`/`T`/`2` 320x200 -> 640x400, `H` 720x348 ->
  1440x696.
  This keeps the previous 1280x700 default mode-E window while giving mode 12,
  Lores EGA and Hercules matching aspect and integer pixel scaling instead of
  always stretching to 1280x700.
- Real OS Enter keys dismiss the splash and Help and show the main screen
  (confirmed by `[IRQ09]` make events in the trace and client captures).
- The window is resized to 480x300, a real press-drag-release File -> New
  Planet click opens the copy-protection dialog at the new coordinates, the
  window is resized again to 960x600 while that modal loop is active, and a
  real Continue click at the resized coordinates reaches `[COPYPROT]` and
  opens the New Planet setup screen.  Every capture is checked for expected
  dimensions, nonblank content and palette: 16-18 colours for E/V/e (Tandy
  uses <=20 colours too), up to 256 for mode 13h's linear palette, and
  black/white-only output for M/m/H (black/white sample fraction
  0.9998-1.0000; a couple of stray grayscale edge pixels are compositor
  antialiasing).  The post-Enter captures retry briefly (up to 4 captures)
  so a slow mode-09 redraw/input transition does not produce a false failure.
- Posts `WM_CLOSE`, expects the guest DOS exit code 0, zero dispatch misses,
  no unhandled ports/INT calls/CRT errors/watchdog, and verifies the original
  game directory manifest is unchanged.

Why the mouse mapping uses the active video grid: after each mode sets its
video mode the guest programs INT 33h device bounds to the active display
extents (`E`/`M` 0..636 x 0..346, `V`/`m` 0..636 x 0..476, `e` 0..316 x
0..196, `H` 0..716 x 0..344; when the window is enlarged the virtual canvas
width/height minus 4).  `src/recomp/runtime16.c` `mouse_map_coords()` scales
the host coordinate from `platform_mouse()` against `video_get_size()` into
those bounds, so the same logical click works in every mode and in enlarged
virtual workspaces.  Host resizing maps client pixels to virtual pixels in
`main.c`; a window smaller than native*base still stretches the native canvas.

Fixes found by this validation:

- **DPI-unaware window blur/size mismatch (Win32 and SDL):** on the 150%-scaled
  test desktop both backends previously created DPI-unaware windows whose
  physical client was 1920x1050 for a requested 1280x700, and Windows
  bitmap-stretched the rendered EGA frame (desktop capture showed 700-1900
  interpolated colours instead of the 16-colour palette).  `main.c` now calls
  `SetProcessDPIAware()` (now per monitor, see [QOL.md](QOL.md#monitor-scaling))
  before creating the window in both Windows UI init
  paths, and auto-sizes the client to the mode dimensions above.  Captures are
  now crisp palette-limited frames with exact physical client dimensions.
- The test retries focus/capture if another interactive desktop test overlaps
  or steals the foreground window, since the shared desktop capture sees
  overlapping windows.

Results (Windows 11 host, 3840x2160 physical desktop at 150% scaling, MSVC
Release Win32 GDI and MSYS2 gcc SDL2 builds):

| Mode | Native / window client | Guest mode log | Captured content | Win32 / SDL2 |
|------|------------------------|----------------|------------------|--------------|
| `E` | 640x350 / 1280x700 | INT 10h 10h planar | 16 colours, splash/Help/main/dialog/setup | PASS / PASS |
| `V` | 640x480 / 1280x960 | INT 10h 12h planar | 16 colours, full title/UI frame | PASS / PASS |
| `e` | 320x200 / 640x400 | INT 10h 0Dh planar | 16-18 colours (fallback lcegaIA) | PASS / PASS |
| `M` | 640x350 / 1280x700 | INT 10h 0Fh or 10h planar | 2-colour black/white (fallback monoIA) | PASS / PASS |
| `m` | 640x480 / 1280x960 | INT 10h 11h planar | 2-colour black/white (fallback monoIA) | PASS / PASS |
| `H` | 720x348 / 1440x696 | no INT 10h; Hercules ports, 720x348 | 2-colour black/white (fallback monoIA) | PASS / PASS |

Both builds passed the 6-mode default list in ~52-53 s each with full
real-time drag cadence (11 responsiveness probes per case), with `0 missed this
run`, clean `WM_CLOSE` exit code 0, and no unhandled INT/port/CRT errors (the
initial SDL2/Win32 runs used copied HCEGAIA files for `e`/`M`/`m`/`H`; the
script now passes `--substitute-resources`).  A current Win32 GDI re-run after
the fallback/script changes passes the default 6 modes in 51.5 s (`6 mode(s);
failures=0`) using the runtime fallback option, and the opt-in `--only T,2`
run also passes both modes in 19.6 s (`2 mode(s); failures=0`): each has
640x400 client, splash/Help/main, resized File -> New Planet, copy-protection
Continue to setup, zero dispatch misses, clean exit 0, and unchanged source
game-dir manifest.  Mode `T` captures 18 colours at 640x400 (the 320x200 Tandy
frame at 2x); mode `2` captures 20-25 colours (the 320x200 linear mode-13h
frame with fallback palette).  These interactive runs confirm driver, window,
input and resize paths, not authentic alternate-mode artwork/fonts.  Win32
GDI and both SDL2 builds have not been re-run for `T`/`2` after this workstream.
The existing 5-scenario `real_window_smoke.py` suite also still passes on both
builds (~26 s each at `--time-scale 4`) with initial client 1280x700.

## 5. Known limitations / untested paths

- The reference install lacks `lcegaIA.*`, `monoIA.*` and `tdygaIA.*`, so
  those modes cannot render authentic game artwork with the original files
  alone.  Default behavior is unchanged: `T` and `2` abort at the font loader
  with `Could not find fonts!` (exit 0), and `e`, `M`, `m`, `H` stay alive
  with a blank screen/placeholder files.  With explicit fallback resources
  (`--substitute-resources` / `SIMEARTH_SUBSTITUTE_RESOURCES=1`, or
  `mode_test.py --substitute`), Lores EGA renders a 13-colour 320x200 frame,
  mono/Hercules render monotone 1-bit frames, Tandy renders a 16-colour
  320x200 Tandy frame and mode 13h renders a nonblank 320x200 linear frame,
  all with zero dispatch misses and zero unhandled ports.  The fallback data
  is explicitly not authentic: `lcegaIA`/`monoIA` are `HCEGAIA` byte copies
  (wrong glyph/bitmap shapes), Tandy/mode-13h type-0xB font resources use the
  embedded IBM BIOS 8x8 glyph bitmap, the type-9 `0x3B6` tile block is a blank
  16 KiB fallback, and type-9 `0x2710` is a placeholder palette buffer.  The
  `lcegaIA`/`monoIA`/`tdygaIA` files are synthesized only in a private host
  temp directory and removed on exit; the original game directory is never
  modified, and no authentic `lcegaIA`/`monoIA`/`tdygaIA` artwork/fonts are
  bundled or faked silently.
- Unsubstituted `M`/`m`/`H` runs create empty `monoIA.*` placeholder files and
  stay blank; they log six unique bogus targets per run (values such as
  `501B8`, `CB690`, `5BA95`, `15798`, `07CD0`, `0FB53`).  These are
  non-code/data or out-of-image values coming from the missing resource data
  (not reachable function entries) and are deliberately **not** promoted; the
  helper keeps them as warnings on those three reference-resource cases only.
  Genuine non-default driver entries promoted in this pass are listed in the
  results section above (`2C60D`, `2AED4`/`2AEBC`, `2B24A`/`2B4B2`, the
  `2D490`/callback entries in MAP.OVL overlays 12, 13, 14 and 17, and the
  GR.OVL Tandy/mode-13h driver helpers in overlays 2 and 3).
- CGA config code 1 is unreachable from this executable's config/command-line
  parser (`C`/`L` are rejected); CGA modes 04h/05h/06h are implemented in the
  HAL and covered by `video_selftest.c` only.
- The default 256-colour VGA palette is an approximation of the BIOS default
  (first 16 entries are exact standard EGA values; the 6x6x6 cube uses
  `{0,12,25,38,51,63}` levels), not a bit-exact BIOS/DOSBox dump.  Mode 13h
  rendering through the lifted game works headlessly with the fallback
  `tdygaIA.*` resources (placeholder palette buffer; `bios_int10` palette-set
  calls are still logged/stubbed rather than writing the DAC), and the HAL is
  also covered directly by `video_selftest.c`.
- Tandy mode 09h uses the fixed default 16-colour RGB table; Tandy palette
  registers/overscan effects are not modelled.
- Text-mode BIOS font rendering (mode 03h/02h/07h) remains black, as before.
- `bios_int10` still ignores cursor/teletype/palette-set calls in the runtime;
  with the virtual BDA from the IRQ/IVT work (0040:0463=0xD4 for the EGA
  colour CRTC), the Mono EGA (`M`) config path selects mode `10h` instead of
  `0Fh` when the driver checks BDA `0x463`; both are planar 640x350 and
  rendered correctly by the HAL, and `mode_test.py` accepts either.
- Interactive window coverage is Windows-only (`mode_window_smoke.py` requires
  an interactive Windows desktop and drives the Win32/SDL2 window with real
  OS input); Linux/macOS interactive alternate-mode windows were not
  separately run.  On non-Windows builds `ui_target_client_size()` always uses
  2x (no work-area fit check), so a very small desktop may crop the window.
- The `mode_window_smoke.py` default list stays the original six modes
  (`E`/`V`/`e`/`M`/`m`/`H`); `T` and `2` are opt-in via `--only T,2` and
  passed on Win32 GDI with runtime fallback resources, but were not run on
  SDL2 here.  All substitute interactive runs use `--substitute-resources`
  fallback data from the private temp directory, so they verify the lifted
  driver paths, window sizing, input mapping and palette-limited rendering,
  but are not full gameplay with real `lcegaIA`/`monoIA`/`tdygaIA` assets.
  Mono/Hercules glyph shapes, Tandy/mode-13h glyphs/tiles and the mode-13h
  palette are not authentic.

## 6. Presentation: placement, filters and the mouse (issues #42, #46, #61)

`src/recomp/host/host_present.c/.h` decides where the finished game frame goes
in the window and how it is scaled.  It works on the RGB frame from
`video_render_rgb()`, so guest memory, the guest palette, BMP/PCX snapshots, F12
screenshots and saves never see it.  `src/main.c` holds the current
`HostPresentConfig`; all zero is the original presentation.

The settings are `display_filter`, `display_aspect`, `display_scaling` and the
[fine controls](#fine-controls) ([QOL.md](QOL.md#filter-aspect-and-scaling)).

| Field | Values |
|---|---|
| `filter` | `NEAREST` (default); `SHARP`: nearest, with blended pixel edges at uneven scales and exact pixels at whole-number ones; `CRT`: soft pixels, scanlines and a faint colour mask |
| `aspect` | `SQUARE` (default): square game pixels; `4_3`: pixels shaped as on a 4:3 monitor; `STRETCH`: fill the window |
| `fit` | `AUTO` (default): fill the window, or the largest whole-number scale in fullscreen; `INTEGER`: whole-number scale everywhere; `FULL`: the largest size that keeps the aspect |

`host_present_rect()` is the only place that computes the destination rectangle.
Both backends draw with it and `host_present_map()` maps the mouse through it,
so the two cannot disagree.  Points in the black border give the nearest edge
pixel, as fullscreen always did.  `host_present_unmap()` is the inverse: the window
pixels that show a rectangle of game pixels; the map inspector uses it.  The F9 overlay is composited afterwards at
window resolution and is not filtered.

**Order.**  (1) `video_render_rgb()`; (2) `host_present_colors()`: [color
set](#color-sets), then brightness and gamma, in place on that frame, for every filter; (3) `host_present_filter()`:
scanline compensation, horizontal scaling and mask per source row, then vertical
scaling and scanlines; (4) the backend draws the result unscaled; (5) the overlay.  For
nearest, step 3 does nothing and the backend scales the frame itself exactly as
before.  Step 2 needs a new frame each time, or the colours would be
changed twice.  New colour work belongs there, screen-space work after the vertical
pass.

**Hotkeys.**  Change the filter with
`host_ui_step_setting(ui, HOST_UI_SET_DISPLAY_FILTER, 1)`, never by writing
`g_present_cfg`: that saves the choice, keeps F9 in step and respects a value
fixed by the command line or environment.

**4:3 and the resizable workspace.**  4:3 fixes the shape of a *pixel*, from the
video mode's own size (640x350 gives pixels 1.37 times as tall as wide), not the
shape of the whole picture.  A larger window therefore still adds workspace: a
1920x1440 window shows a 960x525 canvas and fills completely.  Window sizes from
`scale` use the corrected height, so 2x is 1280x960 instead of 1280x700.  With
whole-number scaling the width is a whole multiple and the height follows the
aspect.  Where 2x does not fit, as on a 1366x768 or 1600x900 screen, `auto` uses
the largest 4:3 size for the window and in fullscreen instead of dropping to 1x.  A window too small for 1x shows the frame shrunk to fit.

**Limits.**  Scanlines and mask need at least two screen pixels per game pixel
and are off below that, where they would only cause moire.  The Wii U build keeps
its own aspect-correct rectangle and has no filters or fine controls.

### Fine controls

| Field | Range (default) | How |
|---|---|---|
| `scanlines` | 0..100 (40) | Darkest point of a row; rows get brighter by half of that, more would clip light grey |
| `mask` | 0..100 (20) | Two of three channels lose up to 35% in each screen column |
| `softness` | 0..100 (100) | Width of the horizontal blend between pixels: 100 = linear, 0 = as `SHARP` |
| `curvature` | 0..100 (0) | See below |
| `vignette` | 0..100 (0) | Up to half dark in the middle of an edge, a quarter left in the corners |
| `brightness` | -50..50 (0) | Percent, after gamma |
| `gamma` | -50..100 (0) | Output = input ^ (1 / (1 + gamma/100)) |

The defaults give exactly the CRT look of 0.7.0, and the test keeps hashes of it.
With the first five at 0, CRT gives the same pixels as `SHARP`, and as nearest at
whole-number scales.  At 0, brightness and gamma do not touch the frame.  They keep
the four EGA levels apart, except that light grey can reach white at high values.

**Curvature.**  With u and v from -1 to 1 across the picture, the point (u, v) of the
window shows the game at (u(1 + kv²), v(1 + ku²)), where k = curvature / 1000.  The
middle of each edge stays in place, the corners move in, and what is outside the game
is black.  `host_present_map()` uses the same functions as the drawing, and
`host_present_unmap()` inverts them by iteration and returns the box around the bent
rectangle.  Scanlines and mask stay straight; bent ones would beat against the pixels
of the real screen.  It is all in integers, so every platform draws the same picture.

### Color sets

`palette` replaces the 16 EGA colors of the finished frame with those of a set in
`src/recomp/host/host_palette.c`.  A color that is not one of the 16 stays as it is.
Off, the frame is not touched.  The guest palette never changes, so saves, BMP/PCX
and F12 screenshots keep the game's colors.  The legend of the map inspector goes
through the same step, so it matches the screen.

| Color | Original | Protanopia | Deuteranopia | Tritanopia | High contrast |
|---|---|---|---|---|---|
| Black | `000000` | `000000` | `000000` | `000000` | `000000` |
| Blue | `0000AA` | `250086` | `0800AC` | `0000AA` | `0000A7` |
| Green | `00AA00` | `1C9800` | `00AA00` | `0D7F00` | `038A02` |
| Cyan | `00AAAA` | `0797A5` | `16A2A3` | `019FA0` | `2FBFC0` |
| Red | `AA0000` | `A90000` | `B71206` | `AA0000` | `650100` |
| Magenta | `AA00AA` | `BC00A5` | `A5018D` | `842AB4` | `AA00AA` |
| Brown | `AA5500` | `AD5805` | `692300` | `AB6014` | `7A3500` |
| Light grey | `AAAAAA` | `B3B3B3` | `AEAEAE` | `AAAAAA` | `959595` |
| Dark grey | `555555` | `4E4E4E` | `555555` | `525252` | `414141` |
| Light blue | `5555FF` | `5D59FF` | `5655FF` | `9853FD` | `4A55FF` |
| Light green | `55FF55` | `09CB23` | `01FA81` | `3DDD13` | `57FF55` |
| Light cyan | `55FFFF` | `09E6FB` | `47FBFC` | `3AFFFF` | `56FFFE` |
| Light red | `FF5555` | `FF5659` | `FC6782` | `FF414A` | `FF5555` |
| Light magenta | `FF55FF` | `FF81FF` | `FF55FF` | `FE6CFF` | `FD51FC` |
| Yellow | `FFFF55` | `FFFF55` | `FFFF2F` | `F2EB3D` | `FFFF55` |
| White | `FFFFFF` | `FFFFFF` | `FFFFFF` | `FFFFFF` | `FFFFFF` |

**How they were chosen.**  A search moved the colors as little as possible (hue by
less than 20 degrees, so "red" in the game's help is still red) until all 120 pairs
were clearly apart for a person who lacks that kind of cone.  Distances are CIEDE2000
(Sharma, Wu and Dalal 2005); about 1 is just visible side by side.  What such a person
sees comes from two published models in full strength, and the smaller distance
counts: Brettel, Vienot and Mollon 1997, and for protanopia and deuteranopia also
Machado, Oliveira and Fernandes 2009.  Sources are named in
`tools/host_tests/host_palette_test.c`, which repeats the checks:

| Seen with | Closest pair, original | Closest pair, set | Set, normal vision |
|---|---|---|---|
| Protanopia | 3.3 (light green, yellow) | 14.3 | 14.6 |
| Deuteranopia | 6.7 (green, light red) | 14.3 | 15.5 |
| Tritanopia | 4.0 (green, cyan) | 14.3 | 14.8 |

The high contrast set raises the WCAG 2.2 ratio of the game's 14 main text and
background pairs to at least 4.5, for example red on light grey from 3.3.  Disabled
text, white titles on light grey and magenta on black reach 3.  It does not help with
color blindness.  In the other three sets no text pair falls below 88% of its old
ratio, or of 4.5 if it was higher.

These are models, not people: nobody with color blindness has tried the sets yet.

**Host pages.**  The map viewer and the charts do not rely on color, whatever the set.
Every class of a map layer has its own pattern and a legend row with its name, and
every chart line its own dashes, marker and label.  This is needed: with tritanopia
two chart colors are only 1.5 apart.  The tests check that no two classes of a layer
share a pattern and no two lines share both color and dashes.

**Cost.**  Filters run on the CPU, on the same thread as the game.  Only output
rows that show a changed game row are redone, and after each filtered frame the
game gets at least as much time as the frame took.  Measured with gcc -O2 on the
development PC (`host_present_test --bench`), without the backend's own copy:

| Canvas -> output | Sharp, every row | CRT, every row | Cursor-sized change |
|---|---|---|---|
| 640x350 -> 1280x700 | 0.7 ms | 2.0 ms | 0.1 ms |
| 960x525 -> 1920x1080 | 2.9 ms | 7.7 ms | 0.2-0.4 ms |
| 960x540 -> 3840x2160 | 4.8 ms | 16.1 ms | 0.2-0.5 ms |

Of the fine controls, brightness and gamma cost 0.2 ms per frame at 640x350 and 0.6 ms at 960x540,
at any window size, and nothing at 0.  A color set costs 0.7 and 1.6 ms, with or without them.  Scanlines, mask, softness and vignette are part
of the CRT times above.  Curvature handles every pixel by itself.  These were measured
on the same PC while it was busy with other work, so plain CRT is listed again:

| Canvas -> output | CRT, every row | Curved, every row | Curved, normal picture | Curved, cursor-sized change |
|---|---|---|---|---|
| 640x350 -> 1280x700 | 3.3 ms | 11 ms | 8 ms | 0.6 ms |
| 960x525 -> 1920x1080 | 9.5 ms | 27 ms | 18 ms | 1.3 ms |
| 960x540 -> 3840x2160 | 19 ms | 103 ms | 70 ms | 4 ms |

A full redraw happens when the whole picture changes, for example when a map window is
dragged.  At 4K with curvature that is about 15 frames a second, and because the
game gets at least as much time, 7.  That is why curvature is off by default.

**Tests.**  `tools/host_tests/host_present_test.c` compares the default with a
copy of the previous drawing and mouse code, pixel for pixel, for 4 video modes
in 13 client sizes, windowed and fullscreen; checks every setting's rectangle,
aspect and mouse round trip in the same sizes; and checks that the mouse hits the
pixel drawn under it, also on a curved screen, that sharp is exact at whole-number
scales, that partial redraws equal full ones, and that neutral controls change nothing.  `tools/host_ui_test.py` boots the game with
other settings and checks the drawn client area and native clicks
([OVERLAY.md](OVERLAY.md)).

### Manual visual checklist

Not run by agents.  On a desktop, with the Win32 and SDL2 builds:

1. Default settings: the picture looks as before, windowed, resized and
   fullscreen.
2. Sharp at an uneven size (drag the window): text has even strokes and no
   shimmer while windows are dragged.
3. CRT at 2x, 3x and fullscreen: even scanlines without moire bands; window
   titles and grey text stay readable.
4. 4:3 on a 16:9 screen: black bars left and right in fullscreen, and circles in
   the title picture look round.
5. In each case click the menu bar, a window's close box and a map tile near all
   four corners: the click lands under the pointer.
6. Move the mouse quickly with CRT at the largest window: the game does not slow
   down noticeably.
7. On the Picture tab the game is not dimmed.  Move each control through its range:
   the picture follows at once, and **Reset this tab** brings the first look back.
8. CRT with curvature 50 and 100: straight lines bend smoothly without jagged steps,
   the corners are black, and scanlines show no bands.  Repeat step 5.
9. Gamma and brightness at both ends: menus, grey text and maps stay readable.
10. Each color set: the boxes in the Colours row show it, the game changes at once, and
    `original` brings the old colors back.  Text stays readable in menus, the help and
    the Terrain, Edit and Globe windows, and the map inspector's legend matches.
11. Set all to other values, quit and start again: the picture is the same.  F12 still
    saves the plain colours.
