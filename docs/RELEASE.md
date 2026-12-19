# Release, verification and packaging

Current project version: **0.3.0** (from `project(SimEarthRecomp VERSION 0.3.0)`
in `CMakeLists.txt`, matched by the `## 0.3.0` heading in `CHANGELOG.md`).
Existing tags are `v0.2.0` and `v0.2.1`; do not create a `v0.3.0` tag or public
release until the checklist below has passed and a maintainer approves it.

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

`SIMEARTH.WIN` and DOSBox are optional for the default headless smoke path
(`SIMEARTH.WIN` is used by the UI when present; DOSBox is only needed for
conformance tests).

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
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\smoke_test.py --game-dir "C:\path\to\SimEarth"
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
   plus `capstone`/`unicorn` when lifting, pcrecomp checkout, and repo scripts.
2. **Lift** — `tools/lift_simearth.py --game-dir <dir> --report
   work/release/lift_report.txt`; fails on lift errors or invalid catalog
   metadata, and confirms generated files plus `recomp_symbols.h/.c` exist.
   The tracked `analysis/lift_report.txt` is left untouched; if the fresh
   report differs, the script prints a note.  Run `tools/check_symbols.py`
   separately (or after a fresh local lift) to validate the catalog and emitted
   symbol metadata against the generated lift.
3. **Build** — `scripts\build.ps1 -Release`.
4. **Audit** — pcrecomp's `tools/audit_repo.py .`; fails unless tracked files,
   history and generated/uploaded paths are clean.
5. **Smoke** — `tools/smoke_test.py` (headless 640x350 EGA snapshot, zero
   misses/unhandled services, `SMOKE OK`).
6. Optional **full headless tests** (`--full-tests`):
   `test_lift_tables.py`, `run_video_selftest.py`, `run_runtime_selftest.py`,
   `audio_test.py`, `mode_test.py`, `error_config_test.py`, `playtest.py`
   (19 scenarios).
7. Optional **desktop tests** (`--desktop-tests`): `real_mouse_smoke.py`,
   `real_window_smoke.py`, `conformance.py run --scenario all` (interactive
   Windows desktop and DOSBox 0.74-3 required).
8. Optional **package** (`--package`): runs `scripts/package_release.ps1` to
   write the source-only zip under `out/release/`.

Both `-GameDir`/`--game-dir` (and the other PowerShell `-Name` spellings) work.
Useful options: `--exe PATH` verifies an existing executable (for example an
MSYS2 SDL2 build) and skips lift/build; `--skip-lift` reuses `src/recomp/gen`;
`--skip-build` reuses `build\simearth_recomp.exe`; `--python PATH` and
`--pcrecomp DIR` override auto-detection; `--dry-run` prints the resolved plan
and runs nothing.  Per-step logs are written under `work/release/logs/`
(gitignored), and failures return a nonzero exit code with the failing step
and log path.  Existing user files outside `work/release/` are not deleted.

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
- Required release files (including `docs/RELEASE.md`, scripts and workflows)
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

- The current branch baseline has no `v0.3.0` tag and no public release
  artifact; creating one is a separate maintainer decision.

## Release checklist

- [ ] Version is aligned in `CMakeLists.txt` and `CHANGELOG.md` (currently
      `0.3.0`); docs/STATUS known limitations are current.
- [ ] `git status` is clean (no tracked game files, generated lift C, binaries,
      `work/`, build outputs or untracked release artifacts).
- [ ] `py -3.14 C:\Users\steph\Documents\pcrecomp\tools\audit_repo.py .` reports
      `CLEAN`.
- [ ] `scripts\verify_release.ps1 --game-dir <dir>` passes (lift, Release
      build, audit, headless smoke) on a fresh clone or the worktree.
- [ ] `scripts\verify_release.ps1 --game-dir <dir> --full-tests` passes
      (recommended before a release; desktop tests additionally on an
      interactive Windows desktop with DOSBox 0.74-3).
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
  pcrecomp `audit_repo.py .`, and `package_release.ps1 --dry-run`.  It uses no
  game data and produces no binary.
- **Self-hosted `release-verify-selfhosted.yml`** (manual `workflow_dispatch`
  on `[self-hosted, windows]`): runs `scripts\verify_release.ps1` with a game
  directory on the runner supplied through the `game_dir` input or the runner's
  `SIMEARTH_DIR` environment variable, and pcrecomp via `pcrecomp_dir` or
  `PCRECOMP_HOME`.  Optional inputs enable `--full-tests`, `--desktop-tests`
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
  some alternate resource files.
- Audio synthesis covers Sound Mode I (internal PC speaker) only; AdLib/Sound
  Blaster/Covox/Tandy modes boot cleanly on port/ISR stubs but are silent.
- Guest INT 09h keyboard input is dispatched cooperatively on the main thread
  at function entry and loop back-edges (not a separate preemptive CPU
  thread); INT 08h timer IRQ is dispatched the same way.
- Deeper gameplay tool effects, Save As/Snapshot overwrite/error dialogs,
  shifted keyboard layouts, DPI-aware sizing and unresolved dynamic stubs are
  still follow-up work (see `docs/STATUS.md`).
- `scripts/verify_release.ps1` targets Windows/MSVC via `scripts\build.ps1`;
  Linux/WSL2 users build with CMake and run the Python tests directly.
  `scripts/package_release.ps1` is source-only and works with PowerShell 5.1+;
  desktop tests require an interactive Windows desktop and DOSBox 0.74-3.
