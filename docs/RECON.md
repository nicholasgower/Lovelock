> **Update:** this file is the initial reconnaissance snapshot.  The `.OVL`
> files were subsequently decoded as code overlays loaded via the descriptor
> table in segment `0x29D9` with 78 resident thunks; see `docs/ANATOMY.md`,
> `docs/LIFT.md`, `docs/TESTING.md`, and `docs/ROADMAP.md` for the current
> state and superseding details.

# Initial reconnaissance — 2026-12-17

First look at the DOS SimEarth install using pcrecomp tools (`pe/catalog.py`,
`disasm/analyze.py`, a linear `disasm/decode16.py` pass) and direct PE/MZ
inspection. Nothing here is final; the open questions are listed at the end.

## Install directory

Source: `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth`
(a pre-packaged DOSBox 0.72 install; `content.xml` is package metadata).

| File | Size | Notes |
|------|------|-------|
| `SIMEARTH.EXE` | 406,346 | MZ executable — the target |
| `GLOBE.OVL` | 19,735 | non-MZ module (globes?) |
| `GR.OVL` | 19,086 | non-MZ module (graphics?) |
| `MAP.OVL` | 21,792 | non-MZ module (maps?) |
| `SIM.OVL` | 24,582 | non-MZ module (simulation?) |
| `HCEGAIA.DAT` / `.NDX` | 311,572 / 3,620 | EGA data + index (name suggests EGA tile/screen data) |
| `SHARED.DAT` / `.NDX` | 103,455 / 1,516 | shared data + index |
| `RTGLOBE.DAT` | 43,598 | data |
| `SIMEARTH.CFG` | 32 | `Display Mode: E`, `Sound Mode: I` |
| `SIMEARTH.WIN` | 714 | binary window/UI layout? |
| `START.BAT` | 18 | `SIMEARTH.EXE` then `exit` |
| `SIMEARTH.TXT`, `!MANUAL.TXT` | 10,252 / 4,214 | player docs (Czech/English notes) |

`START.BAT` calls `SIMEARTH.EXE` directly, so there is no launcher or
external setup step to reproduce.

## SIMEARTH.EXE (MZ header)

| Field | Value |
|-------|-------|
| Signature | `MZ` |
| File size | 406,346 bytes |
| Header paragraphs (`e_cparhdr`) | 1,312 = 0x520 paragraphs = **0x5200 bytes** |
| Relocations (`e_crlc`) | **5,115** (relocation table fills most of the header) |
| Image end | 406,346 bytes — equals file size, so **no appended overlay** in the EXE |
| Initial `CS:IP` | `29D9:035F` — linear offset `0x2A0EF` in the loaded-image view |
| Initial `SS:SP` | `5E8D:1400` |
| Relocation table offset | 0x20 |

Compiler hints: the string `Copyright (c) 1990, Microsoft Corp.` is at file
offset `0x568C2`. Video-mode-related strings `EGA`, `CGA`, `Tandy` sit near
`0x5FFxx` (end of image). The 5,115 relocations are consistent with a
Microsoft C segmented (large/compact) build, but the exact compiler version
and memory model still need to be confirmed from the startup code.

## The `.OVL` files

None of `GLOBE.OVL`, `GR.OVL`, `MAP.OVL`, `SIM.OVL` has an `MZ` signature, and
there are no appended MZ overlays inside `SIMEARTH.EXE`. A raw byte scan of the
EXE and all four `.OVL` files found **zero `CD 3F` (`INT 3Fh`) instructions**
(the mechanism pcrecomp's Civ target uses for overlays), and the decoded
interrupt histogram contains no `INT 3Fh`.

| File | Size | Entropy | First 16 bytes |
|------|------|---------|----------------|
| `GLOBE.OVL` | 19,735 | 6.72 | `F4 01 6A 2C 8D 00 6A 2C 02 03 6A 2C 00 1A 6A 2C` |
| `GR.OVL` | 19,086 | 6.94 | `C4 14 D2 2A 7A 18 D2 2A 37 10 D2 2A E1 12 D2 2A` |
| `MAP.OVL` | 21,792 | 7.04 | `57 53 51 50 51 D1 E1 D1 E1 D1 E1 D1 E1 D1 E1 D1` |
| `SIM.OVL` | 24,582 | 6.85 | `7E 03 9C 2D 7A 04 9C 2D 53 04 9C 2D 6C 00 9C 2D` |

The first bytes of `GLOBE.OVL`, `GR.OVL` and `SIM.OVL` look like tables of
16-bit word pairs with a repeating high word (`0x2C6A`, `0x2AD2`, `0x2D9C`),
i.e. possibly seg:off-style pointer tables or offsets — not proof either way
of code vs. resource data. The format and the code that loads these files are
**unresolved**.

## Tool output

### catalog.py

Classifies the directory's single binary as:

```
[SIMEARTH.EXE]  406,346 bytes
SHA1: 58fb8d4bd38b6dbd8c1fe5b6e14d0c5cb6eed48b
MZ -- real-mode DOS executable
read with: tools/disasm/decode16.py
```

### analyze.py (first pass)

```
Analyzing resident code (0x5200 - 0x6334A)...
  Found 602 functions in resident code

Total functions detected:  602
Resident functions:        602
Overlay functions:         0
Total instructions:        173165
Strings extracted:         1617

Function Categories:
  unknown     :  601 functions
  map         :    1 functions

Largest function:
  res_02F2CA  0002F2CA  213120B  105876 insts  Far  map
```

(This tool prints a hardcoded "Sid Meier's Civilization (1991)" banner —
cosmetic only.)

Caveats on that pass:

- The analysis decodes linearly between detected entry points, so **data is
  being decoded as code**: `add` accounts for 100,176 of the 173,165 lines, and
  the 1,617 "strings" include data/table bytes. The largest span,
  `res_02F2CA` (213,120 bytes to the end of the image), is almost certainly
  many functions plus data; it is not one real function.
- `res_02F2CA` itself does start with a plausible prologue (`push bp; mov bp,sp`,
  saves registers, loads `DS = 0x29D9`, calls `29D9:0035` through a far call),
  so there is real code near the boundary the analyzer got stuck on. The
  catalog needs refinement, not blanket distrust.
- Function symbols from this pass are in `analysis/symbols.toml`;
  `analysis/report.txt` has the full output.

### Interrupt histogram (linear decode, whole resident range)

| Vector | Count | Meaning (likely) |
|--------|-------|------------------|
| `INT 21h` | 96 | DOS file / console services |
| `INT 3h` | 33 | unexpected — debugger breakpoint, data, or a custom mechanism; needs explanation |
| `INT 33h` | 10 | mouse driver (SimEarth has a mouse-driven UI) |
| `INT 10h` | 4 | BIOS video |
| `INT 16h` | 2 | BIOS keyboard |
| `INT 1Ch` | 1 | timer tick |
| others | several | `INT 0h`, `3Bh`, `75h`, `7Ah`, `CCh`, `CDh` — probably data misdecoded |

Restricted to `<= 0x2F2CA`: INT 21h ×94, INT 3h ×19, INT 33h ×10, INT 10h ×4,
INT 16h ×2. Port I/O instructions are also present in the linear decode
(`in` 134, `out` 144 across the whole range) and will need classifying
(VGA/EGA, PIT/PIC, sound).

## Additional string clues

- Video modes named in the EXE near `0x5FF58`: `Hires EGA`, `Lores EGA`,
  `Mono EGA`, `MCGA/VGA Color`, `MCGA/VGA mono`, `VGA Color`, `Tandy`,
  `Hercules`, `CGA`. `Display Mode: E` in `SIMEARTH.CFG` therefore selects an
  EGA mode (exact mode to be traced).
- Sound/UI fragments: `Sound Mode` / `Bad sound mode in configuration file`,
  `SimEarth configuration file missing`, `Bad 'Display Mode' in configuration
  file`; `Covox Sound Libraries, Copyright 1989 Covox Inc.` at `0x2E554`;
  `MSMOUSE` at `0x5773B`.
- Maxis code reuse: the string `Illegal graphics mode for this version of
  SimCity` is present at `0x60010` (the DOS SimEarth engine shares SimCity
  code/strings).

## Runtime notes

- `src/recomp/` is a copy of pcrecomp's `runtime/recomp16` (Civ-era 16-bit DOS
  runtime). The Civ-specific `startup.c`, Win32-only `recomp_trace.c` and
  `cpu_selftest.c` were left out.
- The runtime's video HAL is VGA Mode 13h (320×200×256) and its SDL2 window
  title says "Civilization"; SimEarth's config selects Display Mode E (EGA),
  and the game mentions EGA/CGA/Tandy, so the video/platform layer will need
  adapting (probably 16-colour EGA or VGA planar modes, TBD once the video
  setup code is traced).
- `dos_compat.c` already implements a broad INT 21h file/memory/console
  surface, INT 10h/16h/33h; check which subfunctions SimEarth actually calls
  once the lifted code runs.
- `src/main.c` is a placeholder; no MZ loader or startup replacement yet.

## Open questions / next steps

1. **Startup and compiler:** trace `29D9:035F` and the CRT startup, identify
   MSVC version and memory model, and find C `main`.
2. **`.OVL` format/loading:** locate the file-open/read paths for
   `GLOBE.OVL`/`GR.OVL`/`MAP.OVL`/`SIM.OVL` and decode their tables. Do they
   contain code to lift, or resources to pass through?
3. **Catalog accuracy:** determine the real code/data boundary (strings begin
   near `0x5D0B6`), split the 213 KB span, and score the catalog against IDA
   if available.
4. **Lift driver:** adapt a `lift16.Lifter` driver (DinoPark's
   `tools/lift_full.py` is the pcrecomp reference) to emit `src/recomp/gen/`.
5. **Runtime bring-up:** implement the SimEarth MZ image loader (relocations,
   initial segments), CRT startup replacement, EGA/video HAL, and whatever
   sound driver `Sound Mode: I` selects.
6. **Verification:** run `difftest16 --raw` on the resident code and compare
   lifted functions against Unicorn before chasing gameplay.
