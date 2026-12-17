# SimEarthRecomp — agent notes

## Goal

Statically recompile the DOS release of SimEarth (1990, Maxis) with the
pcrecomp toolchain and run the lifted 16-bit code natively.

## Paths on this machine

| What | Path |
|------|------|
| This project | `C:\Users\steph\Documents\GitHub\SimEarthRecomp` |
| Original game files | `C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth` |
| pcrecomp toolbox | `C:\Users\steph\Documents\pcrecomp` |
| Python with tools deps | `py -3.14` (capstone 5.0.7, unicorn 2.1.4) |

The default `python` (3.15) does **not** have capstone/unicorn. Always run
pcrecomp tools with `py -3.14`.

## Rules

- Never commit the original game files (`SIMEARTH.EXE`, `*.OVL`, `*.DAT`,
  `*.NDX`, etc.) or anything copied from them. Derived analysis like
  `analysis/symbols.toml` and `analysis/report.txt` is fine.
- Generated lifted C goes in `src/recomp/gen/` and is gitignored; regenerate
  with the project driver rather than committing it.
- pcrecomp is a separate checkout at `C:\Users\steph\Documents\pcrecomp`; do not
  modify it to work around a SimEarth issue unless the same change is worth
  upstreaming there. Project-specific 16-bit runtime changes go in
  `src/recomp/` (vendored from `runtime/recomp16`).
- Commands from pcrecomp's tools are expected to run with `cwd` = the pcrecomp
  root (`py -3.14 tools/...`); `tools/recon.py` already does this.

## Current state

- Full recomp plan is in `docs/ROADMAP.md` (Phase 0 done, Phase 1 next).
- Initial recon is in `docs/RECON.md` and `analysis/`; generated via
  `py -3.14 tools/recon.py`.
- No lift driver yet; `src/main.c` is a scaffold placeholder.
- `src/recomp/` is the pcrecomp `runtime/recomp16` runtime (Civ-specific
  `startup.c` excluded). Its platform layer still assumes Civilization — title,
  320x200 Mode 13h — and must be adapted for SimEarth (config says Display
  Mode E).

## Key facts from recon

- `SIMEARTH.EXE`: 406,346 bytes, MZ, header 0x5200 bytes, 5,115 relocations,
  entry `29D9:035F` (linear `0x2A0EF`), no appended MZ overlays.
- Microsoft copyright 1990 string at file offset `0x568C2`.
- `GLOBE.OVL`, `GR.OVL`, `MAP.OVL`, `SIM.OVL`: separate non-MZ files; no
  `INT 3Fh`; format/loader unresolved.
- `analyze.py` first pass: 602 resident function candidates in
  `0x5200–0x6334A`, 173,165 linear-decoded instructions, 1,617 strings; report
  banner says Civilization (hardcoded in the tool, cosmetic).
- Linear-decode interrupt histogram: INT 21h ×96, INT 3h ×33, INT 33h ×10,
  INT 10h ×4, INT 16h ×2, INT 1Ch ×1 (some likely data bytes).
- `START.BAT`: `SIMEARTH.EXE` then `exit`. `SIMEARTH.CFG`: `Display Mode: E`,
  `Sound Mode: I`.
