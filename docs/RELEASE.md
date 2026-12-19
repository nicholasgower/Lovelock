# Release, verification and packaging

Current project version: **0.3.0** (from `project(SimEarthRecomp VERSION 0.3.0)`
in `CMakeLists.txt`, matched by the `## 0.3.0` heading in `CHANGELOG.md`).
Existing release tags are `v0.2.0` and `v0.2.1`; annotated local `v0.3.0` is
on the verified release commit (not pushed/public).  Do not push a public tag
or publish a release without maintainer approval.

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
- Compiled executables or object files.  A built `simearth_recomp` binary
  embeds lifted code and is therefore a derivative work for personal/local use,
  not something to redistribute in a release artifact.
- Local build trees, `work/` logs/snapshots/saves, or `out/` packages.

Release artifacts are **source-only**.  Users bring their own SimEarth copy,
lift it locally, and build locally.  `SIMEARTH_DIR` / `--game-dir` point at the
external game directory; the tooling reads it and keeps generated output in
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
- Python 3.10+; on this machine use `py -3.14` (capstone 5.0.7, unicorn 2.1.4
  are needed by the lift driver).
- A separate [pcrecomp](https://github.com/sp00nznet/pcrecomp) checkout
  (`PCRECOMP_HOME`, or `C:\Users\steph\Documents\pcrecomp` as the fallback).
- Your own original SimEarth DOS files in a directory outside this checkout
  (for example `C:\Users\steph\...\SimEarth`).

```powershell
git clone <repo-url> SimEarthRecomp
cd SimEarthRecomp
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
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py --game-dir "C:\path\to\SimEarth"
py -3.14 tools\save_format.py --selftest
py -3.14 tools\run_video_selftest.py
py -3.14 tools\run_runtime_selftest.py
```

Then run the game:

```powershell
.\build\simearth_recomp.exe --game-dir "C:\path\to\SimEarth"
```

On Linux/WSL2 use CMake as documented in `README.md`, and run
`python3 tools/smoke_test.py --exe build/wsl/simearth_recomp --game-dir ...`.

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
   report differs, the script prints a note.  Current baseline: 1,563
   functions (1,253 resident + 310 overlay), 21 chunks, 78 overlay thunks, 4
   unresolved dynamic far stubs, 0 lift errors.
3. **Symbol catalog check** — `tools/check_symbols.py` validates
   `analysis/semantic_symbols.toml` and emitted symbol metadata against the
   generated dispatch tables/prototypes in `src/recomp/gen/` and the lift
   report (fresh `work/release/lift_report.txt` after a lift, otherwise
   tracked `analysis/lift_report.txt`).  A mismatch fails the gate (exit 1).
   With `--exe` or `--skip-lift` when generated lift metadata is absent, the
   step is skipped with a clear message and summary `SKIP` line (exit 2 from
   the checker means missing generated inputs).
4. **Docs drift check** — `tools/check_docs.py` validates current-state
   docs/test-count markers against tracked source-of-truth inputs (lift report,
   semantic catalog, playtest registry, save-format table and CMake/CHANGELOG
   version); `--selftest` is also run in hosted CI.
5. **Build** — `scripts\build.ps1 -Release`.
6. **Audit** — pcrecomp's `tools/audit_repo.py .`; fails unless tracked files,
   history and generated/uploaded paths are clean.
7. **Smoke** — `tools/smoke_test.py` (headless 640x350 EGA snapshot, zero
   misses/unhandled services, `SMOKE OK`).
8. Optional **full headless tests** (`--full-tests`), in order:
   `save_format.py --selftest` (game-free 100-record/40,987-byte save/PCX table
   selftest), `test_lift_tables.py`, `run_video_selftest.py` (176 checks),
   `run_runtime_selftest.py` (759 game-free DOS/BIOS/mouse/video/timer/keymap/
   SMC/tail/enhancement checks), `enhancements_test.py` (17 cases),
   `host_options_test.py` (50 headless CLI/prefs/env/keymap cases),
   `audio_test.py` (18 live cases + 87 offline synthesis/scheduler checks),
   `mode_test.py`, `error_config_test.py` (72 cases),
   `save_backup_test.py` (7 cases), `playtest.py` (32 scenarios), and the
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
`--skip-build` reuses `build\simearth_recomp.exe`; `--python PATH` and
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

- `SimEarthRecomp-<version>-source.zip` — clean source tree rooted at
  `SimEarthRecomp-<version>/`.
- `SimEarthRecomp-<version>-source.zip.sha256` — lowercase SHA-256 and
  filename for `sha256sum -c` / `Get-FileHash`.
- `SimEarthRecomp-<version>-manifest.txt` — version, commit hash/date/subject,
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

## Versioning and tagging

- `CMakeLists.txt` `project(SimEarthRecomp VERSION X.Y.Z ...)` is the
  authoritative version.  Keep `CHANGELOG.md`'s top heading `## X.Y.Z` in
  sync, and update `docs/STATUS.md` known limitations when behavior changes.
- Use semantic-style `X.Y.Z` numbers while in 0.x (minor features increment
  minor, fixes increment patch).  Release tags use annotated `vX.Y.Z` matching
  the CMake version, e.g.:

  ```powershell
  # Only after the release checklist passes and a maintainer approves release:
  git tag -a v0.3.0 -m "SimEarthRecomp 0.3.0"
  git push origin v0.3.0
  ```

- Keep `CMakeLists.txt`/`CHANGELOG.md` at `0.3.0` while release-verification
  and CI tooling changes are integrated; do not bump the version or create a
  tag/release as part of tooling or docs work.
- The verified release commit has an annotated local `v0.3.0` tag and a
  source-only package under `out/release/`; no public release/push has been
  made (publishing is a separate maintainer decision).

## Release checklist

- [ ] Version is aligned in `CMakeLists.txt` and `CHANGELOG.md` (currently
      `0.3.0`); docs/STATUS known limitations are current.
- [ ] `git status` is clean (no tracked game files, generated lift C, binaries,
      `work/`, build outputs or untracked release artifacts).
- [ ] Game-free checks pass without game data or lifted code:
      `py -3.14 tools\save_format.py --selftest` (`100 table records, 40987
      bytes`), `py -3.14 tools\run_video_selftest.py` (176 checks),
      `py -3.14 tools\run_runtime_selftest.py` (759 checks),
      `py -3.14 tools\check_symbols.py --selftest` (19 cases),
      `py -3.14 tools\check_docs.py` (`--selftest` too), and
      `py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .`
      reports `CLEAN`.  Hosted `repo-hygiene.yml` runs these plus Python/
      PowerShell syntax, `test_lift_tables.py` and
      `package_release.ps1 --dry-run`.
- [ ] `scripts\verify_release.ps1 --game-dir <dir>` passes (1,563-function
      lift, `check_symbols.py` catalog check, `check_docs.py`, Release build,
      audit, headless smoke) on a fresh clone or the worktree.
- [ ] `scripts\verify_release.ps1 --game-dir <dir> --full-tests` passes
      (`save_format.py --selftest`, `test_lift_tables.py`, 176 video selftest
      checks, 759 runtime selftest checks, 17 `enhancements_test.py` cases,
      50 headless `host_options_test.py` cases, 18 live/87 offline
      `audio_test.py` cases, `mode_test.py`, 72 `error_config_test.py` cases,
      7 `save_backup_test.py` cases, 32-scenario `playtest.py`, and the
      headless 5-scenario `conformance.py --check` against dosbox-automation
      with the 98% scanline-aligned static-chrome gate — aligned 99.85-99.95%,
      raw exact 97.59-98.33% — plus Mars save differential/determinism).
- [ ] `scripts\verify_release.ps1 --game-dir <dir> --desktop-tests` passes on
      an interactive Windows desktop (`real_mouse_smoke`, `real_window_smoke`).
- [ ] `scripts\package_release.ps1 --dry-run` validates version and file list.
- [ ] Build and package the source zip, check the `.sha256` and manifest, and
      inspect the zip listing for game data/generated files (the script also
      verifies this).
- [ ] Commit the release changes on the release branch, then create the
      annotated `vX.Y.Z` tag only after maintainer approval.
- [ ] Publish only the source zip + checksums/manifest and source tag; never
      publish original game files, `src/recomp/gen/`, or a compiled executable.
      Document the supported build/run steps from this repo.

## CI workflows and hosted-CI limitation

- **Hosted `repo-hygiene.yml`** (push/pull_request/workflow_dispatch, Ubuntu):
  Python syntax (`py_compile tools/*.py`), PowerShell parser check on
  `scripts/*.ps1`, pcrecomp lift-table unit test, game-free video HAL selftest,
  runtime unit selftest, `save_format.py --selftest`, `check_symbols.py
  --selftest`, `check_docs.py` + `--selftest`, pcrecomp `audit_repo.py .`, and
  `package_release.ps1 --dry-run`.  It uses no game data, creates no lifted
  code (`src/recomp/gen` is absent, so full `check_symbols.py` catalog
  validation is not run there) and produces no binary; tools that need a built
  executable/game files (`enhancements_test.py`, `host_options_test.py`,
  `save_backup_test.py`, `audio_test.py`, `mode_test.py`,
  `error_config_test.py`, `playtest.py`) run locally or in the self-hosted
  workflow.
- **Self-hosted `release-verify-selfhosted.yml`** (manual `workflow_dispatch`
  on `[self-hosted, windows]`): runs `scripts\verify_release.ps1` with a game
  directory on the runner supplied through the `game_dir` input or the runner's
  `SIMEARTH_DIR` environment variable, and pcrecomp via `pcrecomp_dir` or
  `PCRECOMP_HOME`.  `check_symbols.py` and `check_docs.py` always run after the lift; optional
  inputs enable `--full-tests` (save-format selftest, lift-table test,
  video/runtime selftests, enhancements, host options headless, audio, mode,
  error/config, save backups, 32-scenario playtest, headless 5-scenario
  conformance `--check`), `--desktop-tests` (interactive real-window smokes)
  and `--package`; when packaging is enabled the workflow uploads only the
  source zip/checksum/manifest from `out/release/`.  It uses no secrets and
  fails clearly if no game directory is available rather than faking success.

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
  (offline and live port/ISR checks pass, 18 live/87 offline checks); rhythm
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
  keymap input and the tail-jump trampoline are covered; 4 unresolved dynamic
  far stubs are never hit on tested paths.
- `scripts/verify_release.ps1` targets Windows/MSVC via `scripts\build.ps1`;
  Linux/WSL2 users build with CMake and run the Python tests directly.
  `scripts/package_release.ps1` is source-only and works with PowerShell 5.1+;
  desktop tests (`--desktop-tests`) require an interactive Windows desktop;
  headless conformance additionally requires dosbox-automation 0.85.1.
