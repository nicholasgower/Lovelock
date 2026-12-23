# Release, verification and packaging

Current project version: **0.7.0** (from `project(Lovelock VERSION 0.7.0)`
in `CMakeLists.txt`, matched by the `## 0.7.0` heading in `CHANGELOG.md`).
Existing historical tags are `v0.2.0`, `v0.2.1`, `v0.3.0`, `v0.4.0`,
`v0.4.1`, `v0.5.0`, `v0.6.0` and `v0.6.1`; the public repository is `nicholasgower/Lovelock`, its official
v0.4.0 release was the first Lovelock release, and v0.7.0 is the current
release.  Do not push a public tag or publish a release without maintainer
approval.

## Source versus user-supplied game files

This repository tracks only project-owned work: host/runtime C code, lift
drivers, test tooling, build/release scripts, documentation and derived
metadata (`analysis/*.txt`, `analysis/symbols.toml`,
`analysis/semantic_symbols.toml`, `analysis/CATALOG.md`).

It does **not** track, and must never be made to track:

- Original SimEarth files (`SIMEARTH.EXE`, `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`,
  `SIM.OVL`, `*.DAT`, `*.NDX`, `*.WIN`, `SIMEARTH.CFG`, saves, snapshots, ...);
  the user supplies their own legal DOS copy in a directory outside the repo.
- Generated lifted C under `src/recomp/gen/` (`recomp_*.c`, `recomp_all.h`,
  `recomp_dispatch.c`, `recomp_symbols.h`, `recomp_symbols.c`).  It is derived
  from the game binary/catalog metadata, is gitignored, and is regenerated
  locally by `tools/lift_simearth.py`.
- Compiled executables or object files.  A built `Lovelock` binary
  embeds lifted code and is therefore a derivative work for personal/local use,
  not something to redistribute in a release artifact.
- Local build trees, `work/` logs/snapshots/saves, or `out/` packages.

Release artifacts never contain game files or generated lifted code.  Two
artifact families exist:

- The **source archive** (`Lovelock-<version>-source.zip`) contains only
  tracked project source/docs/tooling for development builds.
- The **RecompLauncher archives** (`Lovelock-v<version>-Windows-x64.zip`,
  `Lovelock-v<version>-Linux-x64.tar.gz`, `Lovelock-v<version>-Linux-x64.AppImage`)
  contain the project-owned setup/play bootstrap (`Lovelock.exe`/`Lovelock`),
  `recomplauncher.json`, pinned Python/Zig/SDL2 build tools, and the
  project's runtime/lift sources.  They contain no lifted game code and no
  game files.  On the player's PC the bootstrap copies their SimEarth dump
  (case-insensitively; all-uppercase and all-lowercase dumps are accepted) to
  `{data}/build/game` with canonical uppercase names, lifts and compiles into
  `{data}/build`, and launches that locally built program.

For manual development, users bring their own SimEarth copy, lift it locally,
and build locally.  `SIMEARTH_DIR` / `--game-dir` point at the external game
directory; the tooling reads it and keeps generated output in
`src/recomp/gen/` or `work/`.

Typical user-supplied files expected in the game directory:

| Required for lift/build/smoke | Notes |
|---|---|
| `SIMEARTH.EXE`, `GR.OVL`, `GLOBE.OVL`, `MAP.OVL`, `SIM.OVL` | Original 1990 DOS release |
| `SHARED.DAT`, `SHARED.NDX`, `HCEGAIA.DAT`, `HCEGAIA.NDX` | Runtime resources |
| `SIMEARTH.CFG` | Display/sound configuration (`E` / `I` fully validated) |

`SIMEARTH.WIN` and dosbox-automation are optional for the default headless
smoke path (`SIMEARTH.WIN` is used by the UI when present; headless
dosbox-automation 0.85.1 at
`C:\Users\steph\Documents\tools\dosbox-automation\dosbox.exe` or
`SIMEARTH_DOSBOX_AUTOMATION` is needed for conformance tests, included in
`--full-tests`).

## Fresh clone instructions

Prerequisites:

- Windows with PowerShell 5.1+ and MSVC build tools (the `scripts\*.ps1`
  verification orchestration uses `scripts\build.ps1`), or Linux/WSL2 with
  CMake, Ninja, a C compiler and `libsdl2-dev` for manual CMake builds.
- On Windows, SDL2 for MSVC: `py -3.14 scripts\get_sdl_windows.py` downloads the
  pinned package once.  Without it the build stops and names the switch for the
  Win32 GDI window (`-Gdi`, or `-DSIMEARTH_USE_SDL2=OFF` with CMake).
- Python 3.10+; on this machine use `py -3.14` (capstone 5.0.7, unicorn 2.1.4
  are needed by the lift driver).
- A separate [pcrecomp](https://github.com/sp00nznet/pcrecomp) checkout
  (`PCRECOMP_HOME`, or `C:\Users\steph\Documents\pcrecomp` as the fallback).
- Your own original SimEarth DOS files in a directory outside this checkout
  (for example `C:\Users\steph\...\SimEarth`).

```powershell
git clone <repo-url> Lovelock
cd Lovelock
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"   # optional, only for gcc/video selftest

# One-shot verification: lift -> Release build -> audit -> headless smoke
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 `
  --game-dir "C:\path\to\SimEarth"

# Or with SIMEARTH_DIR set in the environment:
$env:SIMEARTH_DIR = "C:\path\to\SimEarth"
powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1

# Manual steps (equivalent to README):
py -3.14 tools\lift_simearth.py --game-dir "C:\path\to\SimEarth"
py -3.14 tools\check_symbols.py
py -3.14 tools\check_docs.py
py -3.14 scripts\get_sdl_windows.py
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py --game-dir "C:\path\to\SimEarth"
py -3.14 tools\save_format.py --selftest
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\host_ui_test.py --exe build\Lovelock.exe
```

Then run the game:

```powershell
.\build\Lovelock.exe --game-dir "C:\path\to\SimEarth"
```

On Linux/WSL2 use CMake as documented in `README.md`, and run
`python3 tools/smoke_test.py --exe build/wsl/Lovelock --game-dir ...`.

## Verification script

`scripts/verify_release.ps1` runs the full release gate against a local
checkout and user-supplied game directory:

1. **Preflight** — validates the game directory and required files, Python
   plus `capstone`/`unicorn` when lifting, pcrecomp checkout, repo scripts and
   test tooling, without modifying the game directory.
2. **Lift** — `tools/lift_simearth.py --game-dir <dir> --report
   work/release/lift_report.txt`; fails on lift errors or invalid catalog
   metadata, and confirms generated files plus `recomp_symbols.h/.c` exist.
   The tracked `analysis/lift_report.txt` is left untouched; if the fresh
   report differs, the script prints a note.  The current baseline is
   in [STATUS.md](STATUS.md#current-numbers).
3. **Symbol catalog check** — `tools/check_symbols.py` validates
   `analysis/semantic_symbols.toml` and emitted symbol metadata against the
   generated dispatch tables/prototypes in `src/recomp/gen/` and the lift
   report (fresh `work/release/lift_report.txt` after a lift, otherwise
   tracked `analysis/lift_report.txt`).  A mismatch fails the gate (exit 1).
   With `--exe` or `--skip-lift` when generated lift metadata is absent, the
   step is skipped with a clear message and summary `SKIP` line (exit 2 from
   the checker means missing generated inputs).
4. **Docs drift check** — `tools/check_docs.py` checks the numbers table in
   `docs/STATUS.md` and the documented version against tracked inputs, Markdown
   links, and that guest functions named in host code are catalogued; `--selftest` is also run in hosted CI.
5. **Build** — `scripts\build.ps1 -Release`.
6. **Audit** — pcrecomp's `tools/audit_repo.py .`; fails unless tracked files,
   history and generated/uploaded paths are clean.
7. **Smoke** — `tools/smoke_test.py` (headless 640x350 EGA snapshot, zero
   misses/unhandled services, `SMOKE OK`).
8. Optional **full headless tests** (`--full-tests`), in order:
   `save_format.py --selftest` (game-free save/PCX table selftest), `test_lift_tables.py`, `run_video_selftest.py` (233 checks),
   `run_runtime_selftest.py` (game-free DOS/BIOS/mouse/video/timer/keymap/
   SMC/tail/enhancement checks), `enhancements_test.py` (18 cases),
   `host_options_test.py` (67 headless CLI/prefs/env/keymap cases),
   `settings_golden_test.py` (603 cases), `safe_mode_test.py` (27 cases),
   `host_ui_test.py` (2,679,915 game-free C overlay checks + 105 headless
   overlay/restart boot cases, 155 on SDL2; see `docs/OVERLAY.md`),
   `audio_test.py` (19 live cases + 91 offline synthesis/scheduler checks),
   `mode_test.py`, `error_config_test.py` (74 cases),
   `save_backup_test.py` (7 cases), `save_atomic_test.py` (8 + 9 cases),
   `playtest.py`, and the
   5-scenario headless `conformance.py run --scenario all --check` against
   dosbox-automation (SDL dummy + REST API; 98% scanline-aligned static-chrome
   gate — observed 99.85-99.95% — plus the deterministic Mars save
   differential/repeat-run determinism).
9. Optional **desktop tests** (`--desktop-tests`): `real_mouse_smoke.py` and
   `real_window_smoke.py` (interactive Windows desktop required; conformance
   is already headless in `--full-tests`).
10. Optional **package** (`--package`): runs `scripts/package_release.ps1` to
    write the source-only zip under `out/release/`.

Both `-GameDir`/`--game-dir` (and the other PowerShell `-Name` spellings) work.
Useful options: `--exe PATH` verifies an existing executable (for example an
MSYS2 SDL2 build), skips lift/build, and skips the symbol check when generated
lift metadata is absent; `--skip-lift` reuses `src/recomp/gen`;
`--skip-build` reuses `build\Lovelock.exe`; `--python PATH` and
`--pcrecomp DIR` override auto-detection; `--dry-run` prints the resolved plan
(including whether the symbol check will run or be skipped and why) and runs
nothing.  Per-step logs are written under `work/release/logs/` (gitignored),
and failures return a nonzero exit code with the failing step and log path.
Existing user files outside `work/release/` are not deleted.

Game-free checks can also be run directly without a game directory or lifted
code:

```powershell
py -3.14 tools\save_format.py --selftest
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\check_symbols.py --selftest
py -3.14 tools\check_docs.py
py -3.14 tools\check_docs.py --selftest
```

The pcrecomp `test_lift_tables.py` unit test additionally needs a pcrecomp
checkout on `PCRECOMP_HOME`/`PCRECOMP`; `check_symbols.py` needs the lifted
`src/recomp/gen/` plus a lift report (its `--selftest` and `check_docs.py` are
game-free).  `enhancements_test.py`, `host_options_test.py`,
`save_backup_test.py`, `audio_test.py`, `mode_test.py`,
`error_config_test.py`, `playtest.py` and `real_window_smoke.py` need a built
executable and user-supplied game files; desktop tests also need an interactive
desktop; headless conformance additionally needs dosbox-automation 0.85.1.

## Packaging script and artifact contents

`scripts/package_release.ps1` creates a clean source artifact from a committed
git ref (default `HEAD`) using `git archive`:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 --dry-run
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1
# Overwrite only the three exact artifact files after re-verification:
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 --force
```

Output files (default `out/release/`, gitignored via `out/`):

- `Lovelock-<version>-source.zip` — clean source tree rooted at
  `Lovelock-<version>/`.
- `Lovelock-<version>-source.zip.sha256` — lowercase SHA-256 and
  filename for `sha256sum -c` / `Get-FileHash`.
- `Lovelock-<version>-manifest.txt` — version, commit hash/date/subject,
  file count, SHA-256 and exclusions.

Archive contents are exactly the files tracked at the chosen commit: source,
tools, scripts, docs, tests, analysis metadata, `LICENSE`, `NOTICE`, and CI
workflow files.  Packaging validates that:

- `CMakeLists.txt` project `VERSION` matches `CHANGELOG.md`'s `## <version>`
  heading and any explicit `--version`.
- The working tree has no uncommitted tracked changes (refuse unless
  `--allow-dirty`; `--allow-dirty` still archives only the committed ref).
- Every archive entry is under the expected prefix and matches the tracked
  file count.
- No archive entry is game data/executables (`*.exe`, `*.ovl`, `*.dat`,
  `*.ndx`, `*.win`, `*.cfg`, PCX/BMP saves, etc.), generated lifted output,
  `src/recomp/gen/`, `work/`, `build/`, `out/`, `dist/` or `game_data/`.
- Required release files (including `docs/RELEASE.md`, scripts, workflows,
  `analysis/semantic_symbols.toml`, `tools/check_symbols.py`,
  `tools/check_docs.py`, `tools/save_format.py` and the game-free selftests)
  are present.
- Existing output files are never overwritten unless `--force` is passed; even
  then only the three exact artifact paths are replaced.

`--dry-run` validates all of the above except archive creation and writes
nothing; `--verbose` lists the tracked files during a dry run.

## RecompLauncher release archives

`recomplauncher.json` (repo root, validated by `tools/check_recomplauncher.py`
against the RecompLauncher Draft-07 schema) configures Easy Setup:

- Input `game`: the SimEarth DOS folder, checked for `SIMEARTH.EXE`; the
  bootstrapped prepare step additionally verifies the required `.OVL`, `.DAT`,
  `.NDX` and `.CFG` files case-insensitively and prints `wrong-input game ...`
  if one is missing.  Lowercase dumps are accepted and normalized when copied.
- `prepare`: runs the shipped bootstrap with `--prepare --game={input:game}
  --data={data}`; progress lines are `progress 0.02 ...` through `progress 1`.
  It writes `{data}/build/ready.json`, keeps the copied game files under
  `{data}/build/game` (`keeps_copy: true`), and reuses the kept copy when the
  launcher reruns setup after an update without asking for the folder again.
  A matching build prints `progress 1 Already built`.
- `start`: runs the same shipped bootstrap with `--play={data}/build
  --data={data}`.  The bootstrap launches `{data}/build/Lovelock(.exe)` with
  `--game-dir={data}/build/game`, `--prefs={data}/host.ini` and
  `--data-dir={data}` and forwards player options and exit code.
- Data writes stay under `{data}`: saves are `{data}/*.pla`, prefs are
  `{data}/host.ini`, work/backups are `{data}/work`, setup log is
  `{data}/logs/setup.log`, run log is `{data}/logs/lovelock.log`, and build
  output/tool caches are under `{data}/build`.  No first-run downloads or
  self-updaters exist.  After a successful prepare (and on matching
  `Already built` reruns) the bootstrap removes build-only scratch data:
  `{data}/build/src`, `.cache`, `tmp`, `lift_report.txt` and any stray `.pdb`
  files; only the built program, `ready.json` and the kept `game/` copy remain
  (about 11-13 MB instead of ~246 MB).  Re-running `--prepare` from the kept
  copy recreates those directories from the bundled payload.

`scripts/package_builder.py` builds the three platform archives using pinned,
SHA-256-verified downloads:

| Tool | Pin | Checksum source |
|---|---|---|
| Zig | 0.15.1 (`x86_64-windows`, `x86_64-linux`) | ziglang.org download index |
| Python standalone | CPython 3.12.16+20261215 (`windows-msvc`, `linux-gnu`, stripped) | astral-sh/python-build-standalone |
| SDL2 source / static library (Windows and Linux) | 2.32.10 | libsdl-org/SDL release |
| SDL2 for MSVC development builds (not shipped) | 2.32.10 VC | libsdl-org/SDL release |
| appimagetool (packaging only) | 1.9.1 x86_64 | AppImage/appimagetool release |
| AppImage runtime (start of the AppImage; [licenses](../scripts/appimage-runtime-licenses.txt)) | 20251108 x86_64 | AppImage/type2-runtime release |

The lifter comes from pcrecomp commit `f7aa4db` plus
`scripts/pcrecomp-computed-ret.patch`; the script stops if the files differ
(`PCRECOMP_FILES`).  `tools/linux_package_test.py` replaces the lifter with a
stand-in, but first has the packaged one translate a few synthetic bytes that need
the patch.

The script stages a trimmed `payload/{python,zig,sdl,app,licenses,BUILD_ID}`, builds the stripped bootstrap with Zig for each target
(`x86_64-windows-gnu` and `x86_64-linux-gnu.2.17`), verifies no generated
`recomp_*.c`, game files, `.pdb`, Python caches/packages or non-target Zig
toolchain directories are present, and writes:

- `Lovelock-v<version>-Windows-x64.zip` (zip root: `Lovelock.exe`,
  `recomplauncher.json`, `payload/`)
- `Lovelock-v<version>-Linux-x64.tar.gz` (one `Lovelock-v<version>-Linux-x64/`
  top folder with executable bits set)
- `Lovelock-v<version>-Linux-x64.AppImage` (AppRun, top-level
  `recomplauncher.json` and executable, `usr/bin/Lovelock` plus `usr/bin/payload`)
- per-file `.sha256` sidecars and `Lovelock-v<version>-release-checksums.txt`.

### Application icon

`tools/make_app_icon.py` draws the icon and writes the tracked
`src/recomp/host/lovelock.ico` and `app_icon.h`; run it again after changing the
art (`--check` reports stale files).

| Build | How the icon gets in |
|---|---|
| CMake on Windows (MSVC, MinGW) | `lovelock.rc` through the `RC` language |
| `scripts/build.ps1` | `rc.exe`, then linked by `cl` |
| Release `Lovelock.exe` and the game built on the player's PC | `package_builder.py` runs `zig rc` once and ships `payload/app/res/lovelock_icon.o`; both programs link it |
| Linux archives | `SDL_SetWindowIcon` at run time; the AppImage also carries the PNG |

The object is prebuilt because the trimmed Zig payload has no resource compiler.
If it is missing, `--prepare` logs a note and builds without an icon.

### Payload trimming and measured sizes

The bootstrap needs only the Python stdlib modules used by the lifter, one
Linux Python launcher (no duplicate `python`/`python3`/`python3.12` binaries
or `libpython*.so`), the compiler headers/libraries for its target, and no
other OS libc headers, libc++, sanitizers, docs or Zig build-web sources.
`scripts/package_builder.py` keeps explicit allowlists
(`PY_STDLIB_DIRS`/`PY_STDLIB_FILES`, `PY_WIN_CORE_FILES`/`PY_WIN_DLLS`,
`PY_LINUX_DYNLOAD`, `ZIG_KEEP_LIB_DIRS`, `ZIG_KEEP_LIBC_DIRS`,
`ZIG_KEEP_LIBC_INCLUDE_DIRS`) rather than copying entire toolkits.  License
texts stay under `payload/licenses/` (including the Linux Python license from
`lib/python3.12/LICENSE.txt`).  Bootstrap and player builds pass `-s`, so Zig
does not emit multi-megabyte PDB files.

Measured on 2026-12-21 with the pinned tools (Windows host, WSL2/Ubuntu for
the Linux tarball test; headless `tools/builder_test.py` passed 35/35 checks on
both the staged Windows payload and the extracted Linux tarball):

| Artifact / size | Before | After | Change |
|---|---|---|---|
| Windows zip | 117,051,699 B | 75,742,593 B | -35.3% |
| Linux tar.gz | 139,277,211 B | 75,180,213 B | -46.0% |
| Linux AppImage | 107,325,944 B | 68,667,896 B | -36.0% |
| Windows staged payload (raw) | 415,511,546 B | 292,463,430 B | -29.6% |
| Linux staged payload (raw) | 520,917,277 B | 253,871,216 B | -51.3% |
| `{data}/build` after Windows `--prepare` (max) | 245,973,592 B | 11,152,550 B | -95.5% |

Full audit, component breakdown and the Rust/Zig/compiler-requirement
decision report are in [docs/SIZE.md](SIZE.md).

### Windows game and SDL2

The game built on the player's PC links SDL2 statically, as on Linux; the setup window
stays Win32 GDI and needs no SDL2.  `scripts/build_sdl_windows.py` builds the library in
`work/release_tools/sdl-windows` from the same pinned source with the pinned Zig, on
Windows or Linux.  It needs CMake and Ninja, and takes about ten minutes on Windows.
`package_builder.py` runs it when the library is missing or was built from other inputs.

- **Static, not `SDL2.dll`:** the build stays one program file.  There is no DLL to
  copy, update or clean up, and none in the wrong place.  A DLL would make the download
  0.2 MB smaller ([SIZE.md](SIZE.md#windows-game-moved-from-gdi-to-sdl2-2026-12-23)).
- **Left out:** sound (Lovelock uses winmm), haptics, sensors, OpenGL and Vulkan.  The
  script stops if Direct3D or one of the gamepad drivers is missing.
- **License:** `payload/licenses/SDL2-LICENSE.txt`.
- **Windows on ARM64** runs this x64 package through Windows' own emulation, so it gets
  SDL2 too.  See [ARM64.md](ARM64.md) for native builds.

Without game files, `tools/windows_backends_test.py --stage <staged release>` checks
that the packaged sources link with SDL2 and with GDI, also on Linux.

### Linux programs, glibc and SDL2

The setup program and the game built on the player's PC are linked for
`x86_64-linux-gnu.2.17`: they use the system's glibc, version 2.17 (2012) or
newer, which the bundled Python needs as well.  SDL2 is linked in statically and
opens these libraries when it starts:

| Library | Needed for |
|---|---|
| `libX11.so.6`, `libXext.so.6` | A window on X11, or on Wayland through XWayland.  SDL2 tries this first. |
| `libXcursor`, `libXi`, `libXfixes`, `libXrandr`, `libXss` | Optional extras |
| `libwayland-client` (1.18 or newer), `libwayland-egl`, `libwayland-cursor`, `libxkbcommon`, `libEGL`, `libGLESv2` | A native Wayland window: without XWayland, or with `SDL_VIDEODRIVER=wayland` |
| `libdecor-0` and one of its plugins | The title bar of a native window on desktops that leave it to the program, such as GNOME |
| `libpulse.so.0` | Sound with PulseAudio or PipeWire |
| `libasound.so.2` | Sound with ALSA, if there is no PulseAudio |

SDL2 can draw in a Wayland window only through OpenGL ES.  On X11 the programs keep
drawing without the graphics driver (`src/recomp/platform/sdl_video_start.h`).

Do not go back to `x86_64-linux-musl`.  A static musl program cannot open
libraries at run time, so v0.6.0 and earlier packages had neither a window nor
sound.  Distributions without glibc (Alpine) and without the usual loader path
(NixOS) cannot run the package; its bundled Python never ran there either.

`scripts/build_sdl_linux.py` builds the SDL2 bundle in
`work/release_tools/sdl-linux` from the pinned SDL2 source and pinned Debian
header packages, on Windows or Linux.  It also builds `wayland-scanner`, which turns
SDL's protocol files into C.  Keep the Wayland headers at 1.18: code made with 1.20 or
later does not load on older systems.  The licences of the protocols and headers are
collected in `licenses/Wayland-LICENSES.txt` of the package.  It needs CMake and Ninja.
`package_builder.py` runs it when the bundle is missing or was built from other
inputs.  It stops if SDL2 is configured without one of the libraries above, or
with the `offscreen` driver, which makes a program without a display run on unseen.

On Windows the AppImage step needs WSL.  On Linux, `package_builder.py --platform
linux` builds both Linux archives directly, as the CI job `linux-package` does.

Test both archives on Linux.  This needs no game files, and uses its own X and
sound servers:

```sh
python3 tools/linux_package_test.py --stage <unpacked tarball>
python3 tools/linux_package_test.py --appimage <file.AppImage>
```

`--wayland` also opens both programs natively in Weston.  For input, scaling and
monitors in a native window there is `tools/linux_wayland_test.py`, which needs the
game ([TESTING.md](TESTING.md#native-wayland-without-a-desktop)).

Verification for the bootstrap is `tools/builder_test.py --stage
<staged release> --game-dir <SimEarth dir>`; it creates an all-lowercase dump,
tests paths with spaces, already-built reruns, kept-copy rebuilds, missing-file
`wrong-input`, post-build scratch cleanup/no-PDB/compact data directory, and
headless `--play` (watchdog exit 3).  It was also run on Linux against the
extracted tarball and unpacked AppImage with a lowercase dump on ext4.
`tools/builder_gui_test.py --exe <bootstrap> [--game-dir <dir>]` covers the
graphical builder menu headlessly: 47 game-free checks on Windows / 49 on
Linux (defaults, folder
picker queue/cancel, live checklist, text edit/Tab focus, config persistence,
BMP snapshots, `--help`, Linux no-args/no-TTY GUI trigger), plus the full
worker-thread build + hidden-menu Play/restore flow on a staged release with a
real game copy (69 checks on Windows, 71 on Linux).  The builder GUI is
documented in [BUILDER.md](BUILDER.md).

## Versioning and tagging

- `CMakeLists.txt` `project(Lovelock VERSION X.Y.Z ...)` is the
  authoritative version.  Keep `CHANGELOG.md`'s top heading `## X.Y.Z` in
  sync, and update `docs/STATUS.md` known limitations when behavior changes.
- Use semantic-style `X.Y.Z` numbers while in 0.x (minor features increment
  minor, fixes increment patch).  Release tags use annotated `vX.Y.Z` matching
  the CMake version, e.g.:

  ```powershell
  # Only after the release checklist passes and a maintainer approves release:
  git tag -a v0.7.0 -m "Lovelock 0.7.0"
  git push origin v0.7.0
  ```

- Keep `CMakeLists.txt`/`CHANGELOG.md` at the current release version while
  release-verification and CI tooling changes are integrated.
- Historical tags `v0.3.0` through `v0.6.1` remain on their original
  commits; the official v0.7.0 release is created on `nicholasgower/Lovelock`
  with the portable archives and source archive as assets.

## Release checklist

- [ ] Version is aligned in `CMakeLists.txt` and `CHANGELOG.md` (currently
      `0.7.0`); docs/STATUS known limitations are current.
- [ ] `git status` is clean (no tracked game files, generated lift C, binaries,
      `work/`, build outputs or untracked release artifacts).
- [ ] Game-free checks pass without game data or lifted code:
      `py -3.14 tools\save_format.py --selftest`, `py -3.14 tools\run_video_selftest.py` (233 checks),
      `py -3.14 tools\run_runtime_selftest.py`,
      `py -3.14 tools\crash_triage.py --selftest` (12 cases),
      `py -3.14 tools\debug_run.py --selftest` (17 cases),
      `py -3.14 tools\inspect_miss.py --selftest` (8 cases),
      `py -3.14 tools\check_symbols.py --selftest` (24 cases),
      `py -3.14 tools\check_docs.py` (`--selftest` too), and
      `py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .`
      reports `CLEAN`.  Hosted `repo-hygiene.yml` runs these plus Python/
      PowerShell syntax, `test_lift_tables.py`, host UI selftest and
      `package_release.ps1 --dry-run`.
- [ ] `scripts\verify_release.ps1 --game-dir <dir>` passes (lift, `check_symbols.py` catalog check, `check_docs.py`, Release build,
      audit, headless smoke) on a fresh clone or the worktree.
- [ ] `scripts\verify_release.ps1 --game-dir <dir> --full-tests` passes
      (`save_format.py --selftest`, crash triage/debug run/inspect miss
      selftests, `test_lift_tables.py`, 233 video selftest
      checks, the runtime selftest, 18 `enhancements_test.py` cases,
      67 headless `host_options_test.py` cases, 9 `screenshot_test.py` cases, 69,169+70 `host_ui_test.py`
       overlay/restart checks, 12 crash-report cases, 14 file-dialog cases,
      19 live/91 offline
      `audio_test.py` cases, `mode_test.py`, 74 `error_config_test.py` cases,
      7 `save_backup_test.py` cases, 8+9 `save_atomic_test.py` cases,
      `playtest.py`, and the
      headless 5-scenario `conformance.py --check` against dosbox-automation
      with the 98% scanline-aligned static-chrome gate — aligned 99.85-99.95%,
      raw exact 97.59-98.33% — plus Mars save differential/determinism).
- [ ] `scripts\verify_release.ps1 --game-dir <dir> --desktop-tests` passes on
      an interactive Windows desktop (`real_mouse_smoke`, `real_window_smoke`).
- [ ] `scripts\package_release.ps1 --dry-run` validates version and file list.
- [ ] `py -3.14 tools\check_recomplauncher.py --schema work\recomplauncher.schema.json`
      passes and `scripts\package_builder.py --platform all` builds the Windows
      zip, Linux tarball and AppImage with pinned toolchains and no lifted C
      or game files.
- [ ] `tools\builder_test.py` passes on the staged Windows release and on the
      extracted Linux tarball/AppImage with an all-lowercase SimEarth dump.
- [ ] `tools/linux_package_test.py` passes on the Linux tarball and AppImage (the
      CI job `linux-package` runs it), and a person has opened the AppImage on a
      Linux desktop, built the game, and seen and heard it.
- [ ] `tools\builder_gui_test.py --exe <bootstrap> --game-dir <dir>` passes
      headlessly on the staged Windows release and Linux tarball/AppImage
      (game-free checks + graphical Build and Play/restore flow).
- [ ] Build and package the source zip, check the `.sha256` and manifest, and
      inspect the zip listing for game data/generated files (the script also
      verifies this).
- [ ] Commit the release changes on the release branch, then create the
      annotated `vX.Y.Z` tag only after maintainer approval.
- [ ] Publish the source zip + checksums/manifest and the three setup/play
      builder archives on the annotated `vX.Y.Z` GitHub release; never publish
      original game files, `src/recomp/gen/`, or a prebuilt lifted executable.
      `recomplauncher.json` must be at the root of each builder archive.

## CI workflows and hosted-CI limitation

- **Hosted `repo-hygiene.yml`** (push/pull_request/workflow_dispatch, Ubuntu):
  Python syntax (`py_compile tools/*.py`), PowerShell parser check on
  `scripts/*.ps1`, pcrecomp lift-table unit test, game-free video HAL selftest,
  runtime unit selftest, `save_format.py --selftest`, `check_symbols.py
  --selftest`, `check_docs.py` + `--selftest`, graphical builder C compile +
  `builder_gui_test.py` game-free headless UI checks (with `libsdl2-dev`),
  pcrecomp `audit_repo.py .`, and `package_release.ps1 --dry-run`.  It uses no
  game data, creates no lifted
  code (`src/recomp/gen` is absent, so full `check_symbols.py` catalog
  validation is not run there) and produces no binary; tools that need a built
  executable/game files (`enhancements_test.py`, `host_options_test.py`,
  `save_backup_test.py`, `audio_test.py`, `mode_test.py`,
  `error_config_test.py`, `playtest.py`) run locally or in the self-hosted
  workflow.
  The job `linux-package` also builds the Windows zip, checks its contents and links
  both Windows window backends from it with a stand-in for the lifted code.  It cannot
  start them.
  It builds the Linux tarball and AppImage like a release,
  with a stand-in for the lifted code, and requires a real X11 window with the
  right picture and a tone in a real PulseAudio stream, also on Ubuntu 18.04.
  It also upgrades an outdated build with the Build and Play buttons, checks the
  contents with `tools/check_packages.py`, and keeps the archives as the artifact
  `linux-packages`.
  Another job, `arm64`, runs the game-free selftests on an ARM64 runner.  Release
  archives are x64 only; [ARM64.md](ARM64.md#packaging) lists what ARM64 ones need.
  A third job, `macos`, builds `Lovelock.app` with a stand-in for the lifted code
  and runs the game-free selftests on Apple Silicon ([MACOS.md](MACOS.md)).
- **Self-hosted `release-verify-selfhosted.yml`** (manual `workflow_dispatch`
  on `[self-hosted, windows]`): runs `scripts\verify_release.ps1` with a game
  directory on the runner supplied through the `game_dir` input or the runner's
  `SIMEARTH_DIR` environment variable, and pcrecomp via `pcrecomp_dir` or
  `PCRECOMP_HOME`.  `check_symbols.py` and `check_docs.py` always run after the lift; optional
  inputs enable `--full-tests` (save-format selftest, lift-table test,
  video/runtime selftests, enhancements, host options headless, audio, mode,
  error/config, save backups, playtest, headless 5-scenario
  conformance `--check`), `--desktop-tests` (interactive real-window smokes)
  and `--package`; when packaging is enabled the workflow uploads only the
  source zip/checksum/manifest from `out/release/`.  It uses no secrets and
  fails clearly if no game directory is available rather than faking success.

**Agent PR CI gate:** after opening or updating a pull request, wait for all
required CI checks to finish before declaring the work complete or merging.
Do not push speculative fixes while a run is in progress; wait for the run to
finish, then diagnose any red check immediately, push a corrective commit to
the PR branch, and repeat until all checks pass. If a check is unavailable or
infrastructure-only, report that explicitly.

**Unavoidable hosted-CI limitation:** public GitHub-hosted runners do not have
the original SimEarth DOS files, which are copyrighted and cannot be committed,
cached or uploaded.  Without them, the lift, native build, smoke test,
playtest, audio/mode/error suites and conformance tests cannot run, and the
lifted C/executable cannot be published.  Hosted CI therefore stops at the
game-free checks above; full verification is done locally or on a self-hosted
runner that owns a legal copy of the game.

## Known limitations

- Physical Linux desktop/GPU/audio hardware and macOS runtime validation remain
  incomplete (WSL2/WSLg and dummy audio drivers were validated); see
  `docs/STATUS.md` and `docs/TESTING.md`.
- Alternate display modes are smoke-tested but not fully playtested; Display
  Mode E / EGA mode 10h is the validated path, and the reference install lacks
  some alternate resource files.  Explicit `--substitute-resources` private
  temp fallback resources (HCEGAIA copies plus synthetic tdygaIA with embedded
  BIOS 8x8 fonts, blank 16 KiB tile fallback and placeholder palette) now give
  clean headless frames for E/V/e/M/m/H/T/2, but are explicitly not authentic
  alternate-mode artwork/fonts and default T/2 still abort at the font loader;
  interactive coverage passes for the default E/V/e/M/m/H list on Win32/SDL2
  and opt-in Tandy/mode-13h T/2 on Win32 GDI (SDL2 T/2 not re-run).
- Sound Modes A/B/C/T have deterministic OPL2/AY8930/SN76489 synthesis
  (offline and live port/ISR checks pass, 19 live/91 offline checks); rhythm
  mode, AY noise masks/IO, exact DAC/analog timing, DOSBox/real-hardware
  comparison and interactive listening remain unverified; host volume/mute is
  env/API-only (no in-game mixer UI).
- Conformance passes the 98% scanline-aligned static-chrome gate on all 5
  scenarios (aligned 99.85-99.95%, raw exact 97.59-98.33%; historical pre-SMC
  DOSBox 0.74-3 baseline was 88.26-92.42%) and the Mars save
  differential/determinism checks; static chrome matches apart from cursor and
  year-digit overlays plus the one-row dosbox-automation/Staging text baseline,
  while whole-frame exact match is still dominated by the randomized no-game
  terrain map (documented in `docs/CONFORMANCE.md`).  Headless conformance uses
  dosbox-automation 0.85.1 via SDL dummy drivers and its REST API.
- Guest INT 09h keyboard input is dispatched cooperatively on the main thread
  at function entry and loop back-edges (not a separate preemptive CPU
  thread); INT 08h timer IRQ is dispatched the same way (see `docs/IRQ.md`).
- Deeper gameplay/QA follow-up work (see `docs/STATUS.md`): additional brush
  types/multi-stroke edits and quantitative simulation effects, Save As
  disk-full/arbitrary permission failures, snapshot numbering past `snap6`/
  100+ wrap, physical non-US keyboard hardware, authentic alternate-display
  resources/full playthroughs and physical Linux desktop/audio hardware + macOS.
  Map paint/Air Sample, write-error dialogs, DPI-aware window sizing, shifted/
  keymap input and the tail-jump trampoline are covered; 3 unresolved dynamic
  far stubs are never hit on tested paths.
- `scripts/verify_release.ps1` targets Windows/MSVC via `scripts\build.ps1`;
  Linux/WSL2 users build with CMake and run the Python tests directly.
  `scripts/package_release.ps1` is source-only and works with PowerShell 5.1+;
  desktop tests (`--desktop-tests`) require an interactive Windows desktop;
  headless conformance additionally requires dosbox-automation 0.85.1.
