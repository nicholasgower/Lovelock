# Install and builder payload size (issue #6)

Audit date: 2026-12-21.  Branch baseline: `e07c3cd` (Lovelock 0.4.1).
Measurements used the pinned downloads in `scripts/package_builder.py`
(Zig 0.15.1, CPython 3.12.16 standalone 20261215, SDL2 2.32.10) on Windows,
with the Linux tarball extracted and tested on ext4 in WSL2 Ubuntu 24.04.
All runtime tests were headless (`tools/builder_test.py`).

## Baseline audit

Compressed contribution in the original Windows zip (117,051,699 B):

| Component | Compressed | Uncompressed |
|---|---:|---:|
| Zig compiler executable | 56,564,950 B | 176,674,816 B |
| Zig `lib/` | 32,841,882 B | 170,945,422 B |
| Python stdlib `Lib/` | 11,288,659 B | 30,073,959 B |
| Python `DLLs/` | 6,422,610 B | 18,071,376 B |
| Python runtime DLL | 2,552,428 B | 6,970,880 B |
| Python `tcl/` | 2,010,859 B | 6,925,566 B |
| Python `include/` + `libs/` | 452,032 B | 1,983,682 B |
| `Lovelock.pdb` bootstrap debug info | 205,481 B | 1,216,512 B |
| App payload + licenses + bootstrap + json | ~420 kB | ~1.3 MB |

The original Linux tarball (139,277,211 B) contained 520,917,277 raw bytes:
Zig 344.2 MB, Python 158.2 MB, SDL2 16.3 MB, app/licenses/bootstrap ~2.1 MB.
The Linux Python extraction duplicated symlinks as files: `bin/python`,
`bin/python3`, `bin/python3.12` were three 21.2 MB copies, and
`libpython3.12.so` / `.so.1.0` were two 23.0 MB copies, plus Tcl/Tk and
terminfo not used by the setup script.

What setup actually invokes:

- `payload/app/tools/lift_simearth.py`, `symbol_metadata.py`, five vendored
  pcrecomp Python files (5,228 lines total).  Imports are pure Python stdlib:
  no capstone, unicorn, pip or site-packages.
- Python import closure observed on both Windows and Linux: about 50 top-level
  modules plus `encodings`, `importlib`, `tomllib`, `re`, `collections`,
  `urllib`, and eight `lib-dynload` extensions (`_bisect`, `_bz2`,
  `_datetime`, `_lzma`, `_opcode`, `_struct`, `math`, `zlib`; matching
  `_bz2.pyd`, `_lzma.pyd`, `zlib1.dll` on Windows).
- Zig `cc` for exactly two targets: `x86_64-windows-gnu` (Windows player) and
  `x86_64-linux-gnu.2.17` (Linux player; musl until v0.6.0).  `zig cc` needs the compiler executable,
  `lib/std`, `lib/compiler_rt`, `lib/c`, compiler builtin headers
  (`lib/include`), the target libc headers, and (per target) the bundled mingw
  or glibc sources.  It does not need `lib/libcxx*`, `lib/libtsan`,
  `lib/libunwind`, `lib/compiler`, `lib/build-web`, docs, other OS libc
  headers, or libraries for other CPUs/OSes.  The target libc headers and
  compiler headers must stay whole: Zig sub-compiles its bundled mingw CRT
  and winpthreads sources with their own additional standard headers (for
  example `pthread.h`, `stdbool.h`, `float.h`, `signal.h`), which do not show
  up in a dependency scan of the project's own C files.
- Runtime build outputs: `Lovelock.exe`/`Lovelock` (about 10-12 MB stripped),
  copied `game/` files (about 0.9 MB) and `ready.json`.  The old setup left
  `build/.cache/zig` (~149 MB), `build/src` (~32 MB), `build/lift_report.txt`
  and a stray 54 MB `*.pdb` (Zig emits `Lovelock.exe.tmp.pdb`, while the old
  cleanup tried to remove `Lovelock.exe.tmp.exe.pdb`).

## Implemented reductions

1. **Python payload pruned to the lifter closure**
   (`scripts/package_builder.py: copy_pruned_python`).
   - Windows: 64.5 MB -> 11.1 MB raw; keeps `python.exe`, `python312.dll`,
     `python3.dll`, VC runtime DLLs, three DLLs and an explicit stdlib
     allowlist; drops pip/site-packages, tkinter/Tcl, tests, ensurepip, venv,
     pydoc/idlelib, include/libs, `__pycache__`, pythonw and unused `.pyd`s.
   - Linux: 158.2 MB -> 25.6 MB raw; one `bin/python3`, no `libpython*.so`,
     eight lib-dynload extensions, the same stdlib allowlist, no
     Tcl/Tk/terminfo/include/share duplicates.
   - Adds the previously missing Linux Python license copy
     (`payload/licenses/python-linux-LICENSE.txt`, from
     `lib/python3.12/LICENSE.txt`).  Required licenses remain in the archive.
2. **Zig payload restricted to the two shipped targets**
   (`copy_pruned_zig` / `ZIG_KEEP_*`).
   - Windows: 348.6 MB -> 280.2 MB raw (lib 170.9 -> 103.6 MB); Linux:
     344.2 MB -> 210.8 MB raw (lib 170.9 -> 38.5 MB).
   - Keeps Zig executable, root lib files, `std`, `compiler_rt`, `include`,
     `c`, mingw libc (Windows) or glibc (Linux), and only that target's
     libc headers; drops libcxx/libcxxabi/tsan/unwind/compiler/docs/build-web,
     all other OS/CPU libc headers and libs.
3. **No debug symbols in shipped/bootstrap/player builds.**
   - `build_bootstrap` and the player compile add `-s`; no `Lovelock.pdb` is
     produced or shipped, and the post-build stray 54 MB PDB disappears.
4. **Post-build scratch cleanup** (`src/setup/lovelock_setup.c:
   cleanup_build_scratch`).
   - After writing `ready.json` (and on matching `Already built` reruns),
     removes `build/src`, `build/.cache`, `build/tmp`, `build/lift_report.txt`
     and temporary/PDB files.  Keeps `build/Lovelock(.exe)`, `build/ready.json`
     and `build/game/`, preserving documented kept-copy rebuilds.
   - `remove_tree` is implemented for Win32 and POSIX; temporary PDB and
     executable cleanup paths are corrected.
5. **Staging guardrails** (`verify_stage`): refuses `.pdb`, Python caches/
   packages, and unpruned Zig directories in a release stage.
6. **Tests**: `tools/builder_test.py` now asserts post-prepare and kept-copy
   rebuild cleanup (scratch removed, no PDB, build directory under 64 MB), for
   35 checks (was 23).

### Measured results

| Artifact / size | Before | After | Change |
|---|---:|---:|---:|
| Windows zip | 117,051,699 B | 75,795,946 B | -41,255,753 B (-35.2%) |
| Linux tar.gz | 139,277,211 B | 75,226,982 B | -64,050,229 B (-46.0%) |
| Linux AppImage | 107,325,944 B | 68,717,048 B | -38,608,896 B (-36.0%) |
| Windows stage payload (raw) | 415,511,546 B | 292,688,613 B | -29.6% |
| Linux stage payload (raw) | 520,917,277 B | 254,096,079 B | -51.2% |
| Windows `{data}/build` after prepare | 245,973,592 B | 11,152,550 B | -95.5% |
| Linux `{data}/build` after prepare | not separately measured | 13,336,882 B | (kept copy + binary) |

After pruning, Windows zip compressed contents are: Zig 70.6 MB (93.2%;
the compiler executable alone is 56.6 MB / 74.7%), Python 3.74 MB (4.9%),
app payload 0.26 MB, licenses/bootstrap/json 0.05 MB, plus zip overhead.
Linux tarball contents: Zig 210.8 MB raw, Python 25.6 MB raw, SDL2 16.3 MB,
app ~1.0 MB.

Verification: `py -3.14 scripts/package_builder.py --platform windows` then
`tools/builder_test.py` passed 35/35 checks on Windows; Linux tarball extracted
on ext4 passed 35/35 checks in WSL2; the unpacked Linux AppImage (with a
`Lovelock` entry symlink to `usr/bin/Lovelock`) also passed 35/35 checks; Linux
AppImage packaging completed.
Game-free checks run after the change: `py_compile`, `check_docs.py`,
`check_docs.py --selftest`, `check_recomplauncher.py`,
`save_format.py --selftest`, `check_symbols.py --selftest`,
`run_runtime_selftest.py`.

### Linux programs moved from musl to glibc (2026-12-22)

Needed for a window and sound ([RELEASE.md](RELEASE.md#linux-programs-glibc-and-sdl2)).
Zig's glibc files replace the musl ones, and the SDL2 bundle now ships only the
headers a build uses.

| Linux size | v0.6.0 | After (built on Linux) |
|---|---:|---:|
| tar.gz | 75,890,391 B | 75,425,546 B |
| AppImage | 69,327,352 B | 68,848,120 B |
| Unpacked | 255,863,910 B | 253,644,489 B |

### Windows game moved from GDI to SDL2 (2026-12-23)

Needed for gamepads ([RELEASE.md](RELEASE.md#windows-game-and-sdl2)).  Both columns are
the same source tree; "Before" leaves out `payload/sdl`.

| Windows size | Before | After | Change |
|---|---:|---:|---:|
| Zip | 76,557,291 B | 77,652,194 B | +1,094,903 B (+1.4%) |
| Unpacked | 294,846,753 B | 298,574,729 B | +3,727,976 B (+1.3%) |
| Built `Lovelock.exe` | about 9.6 MB | 11,183,616 B | about +1.6 MB |

The growth of the program was measured with a stand-in for the lifted code.  The
released 0.7.0 zip was 76,419,303 B.

| Way to ship SDL2 | Zipped | Beside the game |
|---|---:|---|
| Static library, 2.7 MB (**used**) | 838 kB | nothing |
| Official `SDL2.dll` and its import library, 1.8 MB | 640 kB | `SDL2.dll`, 1.6 MB |

Both need the same 0.25 MB of headers.  The DLL saves 0.2 MB, 0.3% of the download, but
setup would have to copy, update and clean up a second file.  Without `-s` the static
library would be 10.4 MB, because Zig adds debug data.

## Decision report: where to go next

### (a) Trim the current payload — DONE / recommended

Low-risk, verified, no behavioral change to lifted code or saves.  It removes
~41 MB from Windows, ~64 MB from Linux tar and ~39 MB from the AppImage, and
~235 MB from every local Windows data directory after setup.  Remaining
irreducible ZIP cost is the Zig compiler binary (~75% of the Windows archive).
Further micro-trimming of Python top-level modules or Zig `std` would save
little and adds risk; keeping explicit allowlists makes future drift visible.

### (b) Rust bootstrap + Rust lifter (eliminate Python) — NO-GO now

Projected saving is bounded by the whole Python payload: 3.74 MB compressed
in the current Windows zip (4.9%) and roughly 7-8 MB in the Linux tar.  A
static Rust bootstrap/lifter would add ~1-3 MB, so net saving is ~2-5 MB per
archive (~3-7%).  Cost: porting 5,228 lines of Python lifter/decoder plus
stdlib behavior (structs, patterns, TOML catalog, deterministic ordering,
error compatibility) to Rust, introducing a second toolchain for repackaging,
and high parity risk for a lift that is already validated (1,564 functions,
0 lift errors, 193 symbols).  Not justified for single-digit archive savings.

### (c) Zig-only lifter (use the already-bundled Zig) — NO-GO now

Same Python-elimination saving as Rust (~4-8% of archive), avoids adding a
new toolchain, but still requires porting the same 5,228-line lifter and
matching Python regex/struct/TOML/deterministic output behavior in Zig/C.
Zig language/std API churn adds maintenance risk.  Revisit only if a future
lifter feature or packaging requirement makes Python itself undesirable;
for now Python is the cheapest 3.7 MB in the Windows payload.

### (d) Compiler requirement for lifted C — NO-GO for default

The player still needs to compile generated lifted C plus the runtime; that
is why Zig is shipped.  Requiring a preinstalled MSVC/MinGW/GCC would eliminate
~70-75% of the archive (compiler executable + target headers/libs), but breaks
one-click RecompLauncher setup on typical Windows machines, requires detecting
and validating arbitrary compiler/ABI setups, and risks support burden.
Shipping a precompiled lifted executable is not allowed (derivative work).
Keep bundled Zig; a future optional "use system compiler" mode for advanced
Linux users could cut their download, but should not change the default
archive.

**Recommendation:** ship the trimmed payload + `-s` + scratch cleanup (a).
Do not start a Rust or Zig lifter rewrite for issue #6; the remaining large
item is the required Zig compiler, which is an intentional UX tradeoff rather
than accidental bloat.
