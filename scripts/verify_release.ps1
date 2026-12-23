#requires -Version 5.1
<#
.SYNOPSIS
Verify a Lovelock release from a local checkout using user-supplied game files.

.DESCRIPTION
Runs the release verification pipeline without putting game files or generated
lifted C in git:

  preflight -> lift -> symbol catalog check -> Release build -> repo audit
  -> headless smoke test -> optional full headless tests / desktop tests
  -> optional source package

The original SimEarth DOS files are supplied by the user via --game-dir /
-GameDir or the SIMEARTH_DIR environment variable.  They are read from that
directory and never copied into the repository, generated code or artifact.

Usage:
  powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 `
      --game-dir "C:\path\to\SimEarth" [options]

Options (PowerShell -Name and GNU --name forms are both accepted):
  --game-dir PATH       SimEarth directory (default: SIMEARTH_DIR env var)
  --exe PATH            verify an existing executable; skips lift and build
                        (symbol check runs only if generated lift metadata exists)
  --skip-lift           reuse src/recomp/gen from an earlier lift
  --skip-build          reuse build\Lovelock.exe
  --python PATH         Python executable (default: PYTHON env, py -3.14, python)
  --pcrecomp DIR        pcrecomp checkout (default: PCRECOMP_HOME/PCRECOMP env)
  --full-tests          also run headless test suites (save-format selftest,
                        lift-table test, video/runtime selftests, enhancements,
                        host options, audio, mode, error/config, save backups,
                        33-scenario playtest, 5-scenario headless conformance)
  --desktop-tests       also run interactive real-window smoke tests (requires
                        an interactive Windows desktop)
  --package             create the source-only release zip after verification
                        (fails if the artifact already exists; use
                        scripts\package_release.ps1 -Force to overwrite)
  --dry-run             validate arguments and print the plan without running
  --help                show this help

Logs are written to work/release/logs/ (gitignored).  The tracked
analysis/lift_report.txt file is not modified; the fresh lift report goes to
work/release/lift_report.txt.
#>
$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

$Usage = @'
Usage:
  powershell -ExecutionPolicy Bypass -File scripts\verify_release.ps1 --game-dir PATH [options]

Options:
  --game-dir PATH       SimEarth directory (default: SIMEARTH_DIR env var)
  --exe PATH            verify an existing executable; skips lift and build
                        (symbol check runs only if generated lift metadata exists)
  --skip-lift           reuse src/recomp/gen from an earlier lift
  --skip-build          reuse build\Lovelock.exe
  --python PATH         Python executable (default: PYTHON env, py -3.14, python)
  --pcrecomp DIR        pcrecomp checkout (default: PCRECOMP_HOME/PCRECOMP env)
  --full-tests          also run headless test suites (save-format selftest,
                        lift-table, video/runtime selftests, enhancements,
                        host options, audio, mode, error/config, save backups,
                        33-scenario playtest, 5-scenario headless conformance)
  --desktop-tests       also run interactive real-window tests
  --package             create the source-only release zip after verification
  --dry-run             validate arguments and print the plan without running
  --help                show this help
'@

function Stop-WithError([string]$Message) {
    [Console]::Error.WriteLine("ERROR: $Message")
    exit 1
}

$InvokeDir = (Get-Location).Path
$opt = @{
    GameDir      = $null
    Exe          = $null
    Python       = $null
    Pcrecomp     = $null
    FullTests    = $false
    DesktopTests = $false
    DryRun       = $false
    SkipLift     = $false
    SkipBuild    = $false
    Package      = $false
    Help         = $false
}

# Manual parser so both PowerShell (-GameDir PATH) and GNU (--game-dir PATH)
# spellings work in Windows PowerShell 5.1 as well as PowerShell 7.
$i = 0
while ($i -lt $args.Count) {
    $tok = [string]$args[$i]
    if ($tok -eq '--help' -or $tok -eq '-help' -or $tok -eq '-h' -or $tok -eq '-?') {
        $opt.Help = $true
        $i++
        continue
    }
    if ($tok -notmatch '^(--?[A-Za-z][A-Za-z0-9_-]*)(?:=(.*))?$') {
        Stop-WithError "unexpected argument '$tok'; pass --game-dir PATH or see --help"
    }
    $rawName = $tok.TrimStart('-')
    if ($rawName.Contains('=')) { $rawName = $rawName.Substring(0, $rawName.IndexOf('=')) }
    $inline = $null
    if ($tok.Contains('=')) { $inline = $tok.Substring($tok.IndexOf('=') + 1) }
    $name = ($rawName -replace '[-_]', '').ToLowerInvariant()

    if (@('gamedir', 'exe', 'python', 'pcrecomp') -contains $name) {
        if ($null -ne $inline) {
            $val = $inline
        } else {
            if ($i + 1 -ge $args.Count) {
                Stop-WithError "option --$rawName requires a value"
            }
            $i++
            $val = [string]$args[$i]
        }
        if ([string]::IsNullOrWhiteSpace($val)) {
            Stop-WithError "option --$rawName requires a non-empty value"
        }
        switch ($name) {
            'gamedir'  { $opt.GameDir = $val }
            'exe'      { $opt.Exe = $val }
            'python'   { $opt.Python = $val }
            'pcrecomp' { $opt.Pcrecomp = $val }
        }
        $i++
        continue
    }

    if ($null -ne $inline) {
        Stop-WithError "option --$rawName does not take a value"
    }
    switch ($name) {
        'fulltests'    { $opt.FullTests = $true }
        'desktoptests' { $opt.DesktopTests = $true }
        'dryrun'       { $opt.DryRun = $true }
        'skiplift'     { $opt.SkipLift = $true }
        'skipbuild'    { $opt.SkipBuild = $true }
        'package'      { $opt.Package = $true }
        default        { Stop-WithError "unknown option '$tok'; see --help" }
    }
    $i++
}

if ($opt.Help) {
    Write-Host $Usage
    exit 0
}

$Root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $Root

# --- Resolve and validate user-supplied game files ---------------------------
if ([string]::IsNullOrWhiteSpace($opt.GameDir)) {
    $opt.GameDir = $env:SIMEARTH_DIR
}
if ([string]::IsNullOrWhiteSpace($opt.GameDir)) {
    $legacyDefault = 'C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth'
    if (Test-Path -LiteralPath $legacyDefault -PathType Container) {
        $opt.GameDir = $legacyDefault
    } else {
        Stop-WithError "no game directory supplied. Pass --game-dir PATH (or -GameDir PATH) or set SIMEARTH_DIR to your own copy of the original SimEarth DOS files. Game files are never committed."
    }
}
if (-not [IO.Path]::IsPathRooted($opt.GameDir)) {
    $opt.GameDir = Join-Path $InvokeDir $opt.GameDir
}
if (-not (Test-Path -LiteralPath $opt.GameDir -PathType Container)) {
    Stop-WithError "game directory not found: $($opt.GameDir)"
}
$GameDir = (Resolve-Path -LiteralPath $opt.GameDir).Path

$requiredGameFiles = @(
    'SIMEARTH.EXE',
    'GR.OVL', 'GLOBE.OVL', 'MAP.OVL', 'SIM.OVL',
    'SHARED.DAT', 'SHARED.NDX', 'HCEGAIA.DAT', 'HCEGAIA.NDX',
    'SIMEARTH.CFG'
)
$missingGame = @()
foreach ($f in $requiredGameFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $GameDir $f) -PathType Leaf)) {
        $missingGame += $f
    }
}
if ($missingGame.Count -gt 0) {
    Stop-WithError "game directory '$GameDir' is missing required SimEarth file(s): $($missingGame -join ', '). Supply your own original DOS copy via --game-dir or SIMEARTH_DIR."
}

# --- Resolve verification mode and executable --------------------------------
$skipLift = $opt.SkipLift
$skipBuild = $opt.SkipBuild
$exeSupplied = $false
if (-not [string]::IsNullOrWhiteSpace($opt.Exe)) {
    $exeSupplied = $true
    $skipLift = $true
    $skipBuild = $true
    if (-not [IO.Path]::IsPathRooted($opt.Exe)) {
        $opt.Exe = Join-Path $InvokeDir $opt.Exe
    }
    if (-not (Test-Path -LiteralPath $opt.Exe -PathType Leaf)) {
        Stop-WithError "executable not found: $($opt.Exe)"
    }
    $ExePath = (Resolve-Path -LiteralPath $opt.Exe).Path
} else {
    $ExePath = Join-Path $Root 'build\Lovelock.exe'
    if ($skipBuild -and -not (Test-Path -LiteralPath $ExePath -PathType Leaf)) {
        Stop-WithError "cannot --skip-build: executable not found at $ExePath (build first or omit --skip-build)"
    }
}

# --- Resolve Python ----------------------------------------------------------
$PythonCmd = @()
if (-not [string]::IsNullOrWhiteSpace($opt.Python)) {
    $PythonCmd = @($opt.Python)
} elseif (-not [string]::IsNullOrWhiteSpace($env:PYTHON)) {
    $PythonCmd = @($env:PYTHON)
} elseif (Get-Command py -ErrorAction SilentlyContinue) {
    $PythonCmd = @('py', '-3.14')
} elseif (Get-Command python -ErrorAction SilentlyContinue) {
    $PythonCmd = @('python')
} else {
    Stop-WithError "no Python found; install Python 3.10+ with capstone/unicorn and pass --python PATH or set PYTHON"
}
if (-not (Get-Command $PythonCmd[0] -ErrorAction SilentlyContinue)) {
    Stop-WithError "Python command not found: $($PythonCmd[0]) (pass --python PATH or set PYTHON)"
}
$pyArgs = @()
if ($PythonCmd.Count -gt 1) { $pyArgs += $PythonCmd[1..($PythonCmd.Count - 1)] }
$pyArgs += @('-c', 'import sys; print(sys.version_info[0], sys.version_info[1], sys.version_info[2])')
$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$pyProbe = & $PythonCmd[0] @pyArgs 2>&1
$pyProbeCode = $LASTEXITCODE
$ErrorActionPreference = $prevEap
if ($pyProbeCode -ne 0) {
    Stop-WithError "Python command failed ($($PythonCmd -join ' ')): $(($pyProbe -join ' ').Trim()). On this machine tools require 'py -3.14' (or pass --python PATH)."
}
$needLift = (-not $skipLift) -and (-not $exeSupplied)
if ($needLift) {
    $pyArgs = @()
    if ($PythonCmd.Count -gt 1) { $pyArgs += $PythonCmd[1..($PythonCmd.Count - 1)] }
    $pyArgs += @('-c', 'import capstone, unicorn; print(capstone.__version__, unicorn.__version__)')
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $pyDeps = & $PythonCmd[0] @pyArgs 2>&1
    $pyDepsCode = $LASTEXITCODE
    $ErrorActionPreference = $prevEap
    if ($pyDepsCode -ne 0) {
        Stop-WithError "Python is missing capstone/unicorn ($($PythonCmd -join ' ')): $(($pyDeps -join ' ').Trim()). Use 'py -3.14' or pass --python PATH."
    }
}

# --- Resolve pcrecomp (needed for lift and repo audit) -----------------------
$Pcrecomp = $null
if (-not [string]::IsNullOrWhiteSpace($opt.Pcrecomp)) {
    $Pcrecomp = $opt.Pcrecomp
} elseif (-not [string]::IsNullOrWhiteSpace($env:PCRECOMP_HOME)) {
    $Pcrecomp = $env:PCRECOMP_HOME
} elseif (-not [string]::IsNullOrWhiteSpace($env:PCRECOMP)) {
    $Pcrecomp = $env:PCRECOMP
} else {
    $cands = @(
        'C:\Users\steph\Documents\pcrecomp',
        (Join-Path (Split-Path -Parent $Root) 'pcrecomp'),
        '/usr/local/pcrecomp'
    )
    foreach ($c in $cands) {
        if (Test-Path -LiteralPath (Join-Path $c 'tools\audit_repo.py') -PathType Leaf) {
            $Pcrecomp = $c
            break
        }
    }
    if ([string]::IsNullOrWhiteSpace($Pcrecomp)) {
        Stop-WithError "pcrecomp checkout not found (tried $($cands -join ', ')). Clone https://github.com/sp00nznet/pcrecomp and set PCRECOMP_HOME or pass --pcrecomp DIR."
    }
}
if (-not [IO.Path]::IsPathRooted($Pcrecomp)) {
    $Pcrecomp = Join-Path $InvokeDir $Pcrecomp
}
if (-not (Test-Path -LiteralPath $Pcrecomp -PathType Container)) {
    Stop-WithError "pcrecomp directory not found: $Pcrecomp"
}
$Pcrecomp = (Resolve-Path -LiteralPath $Pcrecomp).Path
$auditScript = Join-Path $Pcrecomp 'tools\audit_repo.py'
if (-not (Test-Path -LiteralPath $auditScript -PathType Leaf)) {
    Stop-WithError "pcrecomp audit tool not found: $auditScript"
}
if ($needLift -and -not (Test-Path -LiteralPath (Join-Path $Pcrecomp 'tools\disasm') -PathType Container)) {
    Stop-WithError "pcrecomp checkout '$Pcrecomp' has no tools\disasm (needed by tools/lift_simearth.py)"
}

# --- Validate repository inputs ----------------------------------------------
$requiredRepoFiles = @(
    'tools\lift_simearth.py',
    'tools\check_symbols.py',
    'tools\check_docs.py',
    'tools\smoke_test.py',
    'tools\test_lift_tables.py',
    'tools\run_video_selftest.py',
    'tools\run_runtime_selftest.py',
    'tools\enhancements_test.py',
    'tools\host_options_test.py',
    'tools\settings_golden_test.py',
    'tools\safe_mode_test.py',
    'tools\error_page_test.py',
    'tools\first_run_test.py',
    'tools\host_ui_test.py',
    'tools\screenshot_test.py',
    'tools\screenshot_test.c',
    'tools\host_title_test.py',
    'tools\crash_triage.py',
    'tools\debug_run.py',
    'tools\inspect_miss.py',
    'tools\save_backup_test.py',
    'tools\save_atomic_test.py',
    'tools\file_dialog_test.py',
    'tools\save_format.py',
    'tools\arch_fixture_test.py',
    'tools\audio_test.py',
    'tools\audio_fidelity.py',
    'tools\audio_mixer_test.py',
    'tools\mode_test.py',
    'tools\error_config_test.py',
    'tools\playtest.py',
    'analysis\semantic_symbols.toml',
    'scripts\build.ps1',
    'scripts\package_release.ps1'
)
foreach ($rel in $requiredRepoFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $Root $rel) -PathType Leaf)) {
        Stop-WithError "required repository file missing: $rel"
    }
}
if (-not $skipBuild) {
    if (-not (Test-Path -LiteralPath (Join-Path $Root 'scripts\build.ps1') -PathType Leaf)) {
        Stop-WithError "build script not found: scripts\build.ps1"
    }
    if ($skipLift) {
        $genDir = Join-Path $Root 'src\recomp\gen'
        $genFiles = @(Get-ChildItem -LiteralPath $genDir -Filter 'recomp_*.c' -File -ErrorAction SilentlyContinue)
        if ($genFiles.Count -eq 0 -or -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_all.h') -PathType Leaf) -or
            -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_symbols.h') -PathType Leaf) -or
            -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_symbols.c') -PathType Leaf)) {
            Stop-WithError "cannot --skip-lift: no generated sources/symbol metadata in src\recomp\gen; run the lift first (omit --skip-lift)"
        }
    }
}

$WorkDir = Join-Path $Root 'work\release'
$LogDir = Join-Path $WorkDir 'logs'

# Plan the curated-catalog check.  A fresh lift produces
# work/release/lift_report.txt; when lift is reused (--skip-lift) we point at
# the tracked analysis/lift_report.txt.  With --exe (or a tree without
# generated metadata) src/recomp/gen may be absent, so the check is skipped
# with an explicit message rather than treated as a failure.
$genDir = Join-Path $Root 'src\recomp\gen'
$genDispatch = Join-Path $genDir 'recomp_dispatch.c'
$genHeader = Join-Path $genDir 'recomp_all.h'
$symbolCheckReport = $null
$symbolCheckSkip = $null
if ($needLift) {
    $symbolCheckReport = Join-Path $WorkDir 'lift_report.txt'
} elseif (-not (Test-Path -LiteralPath $genDispatch -PathType Leaf) -or
          -not (Test-Path -LiteralPath $genHeader -PathType Leaf)) {
    $symbolCheckSkip = 'generated lift output not found under src\recomp\gen (run the lift first)'
} elseif (Test-Path -LiteralPath (Join-Path $Root 'analysis\lift_report.txt') -PathType Leaf) {
    $symbolCheckReport = Join-Path $Root 'analysis\lift_report.txt'
} elseif (Test-Path -LiteralPath (Join-Path $WorkDir 'lift_report.txt') -PathType Leaf) {
    $symbolCheckReport = Join-Path $WorkDir 'lift_report.txt'
} else {
    $symbolCheckSkip = 'lift report metadata not found (analysis/lift_report.txt or work/release/lift_report.txt)'
}

if ($opt.DryRun) {
    Write-Host "Lovelock release verification (dry run)"
    Write-Host "  repo:      $Root"
    Write-Host "  game dir:  $GameDir (user-supplied; read-only)"
    Write-Host "  python:    $($PythonCmd -join ' ')"
    Write-Host "  pcrecomp:  $Pcrecomp"
    Write-Host "  exe:       $ExePath"
    Write-Host "  logs:      $LogDir"
    Write-Host "Planned steps:"
    if ($needLift) {
        Write-Host "  - lift: tools/lift_simearth.py --report work/release/lift_report.txt"
    } else {
        Write-Host "  - lift: skipped"
    }
    if ($null -ne $symbolCheckSkip) {
        Write-Host "  - check_symbols: skipped ($symbolCheckSkip)"
    } else {
        Write-Host "  - check_symbols: tools/check_symbols.py --report $symbolCheckReport"
    }
    Write-Host "  - docs drift: tools/check_docs.py"
    if ($skipBuild) {
        Write-Host "  - build: skipped"
    } else {
        Write-Host "  - build: scripts/build.ps1 -Release"
    }
    Write-Host "  - audit: $auditScript ."
    Write-Host "  - smoke: tools/smoke_test.py"
    if ($opt.FullTests) {
        Write-Host "  - full tests: save_format_selftest, crash_triage_selftest, debug_run_selftest, inspect_miss_selftest, test_lift_tables, video_selftest, runtime_selftest, enhancements_test, host_options_test, settings_golden_test, safe_mode_test, error_page_test, first_run_test, host_ui_test, screenshot_test, host_title_test, arch_fixture_test, audio_test, audio_fidelity, audio_mixer_test, mode_test, error_config_test, save_backup_test, save_atomic_test, file_dialog_test, playtest, conformance (5 headless scenarios, --check scanline-aligned gate)"
    }
    if ($opt.DesktopTests) {
        Write-Host "  - desktop tests: real_mouse_smoke, real_window_smoke (interactive desktop)"
    }
    if ($opt.Package) {
        Write-Host "  - package: scripts/package_release.ps1 (source-only zip in out/release)"
    }
    Write-Host "Dry run OK: no lift/build/test/package command was run."
    exit 0
}

New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$env:SIMEARTH_DIR = $GameDir
$env:PCRECOMP_HOME = $Pcrecomp
$env:PCRECOMP = $Pcrecomp

$script:Failures = @()
$script:Passed = @()
$script:Skipped = @()

function Add-Pass([string]$Name) {
    $script:Passed += $Name
}
function Add-Skip([string]$Name) {
    $script:Skipped += $Name
}
function Add-Failure([string]$Name, [string]$Reason) {
    $script:Failures += "$Name`: $Reason"
}

function Invoke-Step {
    param(
        [string]$Name,
        [string[]]$Command,
        [string[]]$ArgList,
        [int]$Tail = 0
    )
    $log = Join-Path $LogDir ($Name + '.log')
    $all = @()
    if ($Command.Count -gt 1) { $all += $Command[1..($Command.Count - 1)] }
    $all += $ArgList
    Write-Host ""
    Write-Host "==> $Name"
    Write-Host ("    " + (($Command + $ArgList) -join " "))
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $code = 1
    try {
        & $Command[0] @all *> $log
        $code = $LASTEXITCODE
    } catch {
        Write-Host ("    failed to start: " + $_.Exception.Message)
        $code = 127
    } finally {
        $ErrorActionPreference = $prev
    }
    if (Test-Path -LiteralPath $log) {
        $lines = @(Get-Content -LiteralPath $log)
        if ($Tail -gt 0 -and $lines.Count -gt $Tail) {
            Write-Host ("    ... ($($lines.Count - $Tail) earlier lines omitted; full log: $log)")
            $lines = @($lines[($lines.Count - $Tail)..($lines.Count - 1)])
        }
        foreach ($ln in $lines) { Write-Host ("    " + $ln) }
    }
    Write-Host "    exit code: $code  (log: $log)"
    return [int]$code
}

# --- Lift --------------------------------------------------------------------
if ($needLift) {
    $liftReport = Join-Path $WorkDir 'lift_report.txt'
    $code = Invoke-Step -Name 'lift' -Command $PythonCmd -ArgList @(
        'tools/lift_simearth.py', '--game-dir', $GameDir, '--report', $liftReport
    ) -Tail 20
    if ($code -ne 0) {
        Stop-WithError "lift failed (exit $code); see $(Join-Path $LogDir 'lift.log')"
    }
    if (-not (Test-Path -LiteralPath $liftReport -PathType Leaf)) {
        Stop-WithError "lift did not write expected report: $liftReport"
    }
    $repText = [IO.File]::ReadAllText($liftReport)
    if ($repText -notmatch 'lift_errors=0') {
        Stop-WithError "lift reported errors; see $liftReport"
    }
    $stats = ''
    if ($repText -match '(?m)^lifted resident=(\d+) overlay=(\d+) total=(\d+)\s*$') {
        $stats += "lifted=$($matches[3]) ($($matches[1]) resident + $($matches[2]) overlay)"
    }
    if ($repText -match '(?m)^chunks=(\d+)\s+overrides\(thunks\)=(\d+)\s+unresolved_stubs=(\d+)\s+lift_errors=(\d+)') {
        $stats += " chunks=$($matches[1]) thunks=$($matches[2]) stubs=$($matches[3]) lift_errors=$($matches[4])"
    }
    Write-Host "  lift stats: $stats"
    $genDir = Join-Path $Root 'src\recomp\gen'
    $genFiles = @(Get-ChildItem -LiteralPath $genDir -Filter 'recomp_*.c' -File -ErrorAction SilentlyContinue)
    if ($genFiles.Count -eq 0 -or -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_all.h') -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_symbols.h') -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $genDir 'recomp_symbols.c') -PathType Leaf)) {
        Stop-WithError "lift produced no generated C/symbol metadata in $genDir"
    }
    $trackedReport = Join-Path $Root 'analysis\lift_report.txt'
    if (Test-Path -LiteralPath $trackedReport -PathType Leaf) {
        $trackedText = [IO.File]::ReadAllText($trackedReport)
        if ($trackedText.Replace("`r`n", "`n").Trim() -ne $repText.Replace("`r`n", "`n").Trim()) {
            Write-Host "  NOTE: fresh lift report differs from tracked analysis/lift_report.txt (tracked file left untouched)"
        }
    }
    Add-Pass 'lift'
} else {
    Write-Host ""
    Write-Host "==> lift: skipped"
}

# --- Symbol catalog check ----------------------------------------------------
if ($null -eq $symbolCheckSkip -and
    -not (Test-Path -LiteralPath $symbolCheckReport -PathType Leaf)) {
    if ($needLift) {
        Stop-WithError "fresh lift report missing for symbol check: $symbolCheckReport"
    }
    $symbolCheckSkip = "lift report metadata not found: $symbolCheckReport"
}
if ($null -ne $symbolCheckSkip) {
    Write-Host ""
    Write-Host "==> check_symbols: skipped"
    Write-Host "    $symbolCheckSkip"
    Write-Host "    explanation: tools/check_symbols.py validates analysis/semantic_symbols.toml against generated dispatch tables/prototypes and a lift report; it is skipped only when those generated inputs are absent (for example --exe on a prebuilt binary). Run the lift and re-run without --exe/--skip-lift to include this gate."
    Add-Skip 'check_symbols'
} else {
    $code = Invoke-Step -Name 'check_symbols' -Command $PythonCmd -ArgList @(
        'tools/check_symbols.py', '--report', $symbolCheckReport
    )
    if ($code -ne 0) {
        Add-Failure 'check_symbols' "exit $code (log: $(Join-Path $LogDir 'check_symbols.log'))"
        Stop-WithError "symbol catalog check failed (exit $code); see $(Join-Path $LogDir 'check_symbols.log'). Exit 2 means generated lift metadata is missing/malformed; exit 1 means analysis/semantic_symbols.toml drifted from the lifted output."
    }
    Add-Pass 'check_symbols'
}

# --- Docs drift check --------------------------------------------------------
$code = Invoke-Step -Name 'check_docs' -Command $PythonCmd -ArgList @(
    'tools/check_docs.py'
)
if ($code -ne 0) {
    Add-Failure 'check_docs' "exit $code (log: $(Join-Path $LogDir 'check_docs.log'))"
    Stop-WithError "docs drift check failed (exit $code); see $(Join-Path $LogDir 'check_docs.log') and run py -3.14 tools/check_docs.py"
}
Add-Pass 'check_docs'

# --- Build -------------------------------------------------------------------
if ($skipBuild) {
    Write-Host ""
    Write-Host "==> build: skipped (using $ExePath)"
    if (-not (Test-Path -LiteralPath $ExePath -PathType Leaf)) {
        Stop-WithError "executable not found: $ExePath"
    }
} else {
    $powershell = 'powershell.exe'
    if (-not (Get-Command $powershell -ErrorAction SilentlyContinue)) {
        Stop-WithError "powershell.exe not found; scripts\build.ps1 requires Windows PowerShell/MSVC"
    }
    $buildScript = Join-Path $Root 'scripts\build.ps1'
    $code = Invoke-Step -Name 'build' -Command @($powershell) -ArgList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $buildScript, '-Release'
    )
    if ($code -ne 0) {
        Stop-WithError "Release build failed (exit $code); see $(Join-Path $LogDir 'build.log')"
    }
    if (-not (Test-Path -LiteralPath $ExePath -PathType Leaf)) {
        Stop-WithError "build succeeded but executable not found at $ExePath"
    }
    Add-Pass 'build'
}

# --- Repo audit --------------------------------------------------------------
$code = Invoke-Step -Name 'audit' -Command $PythonCmd -ArgList @($auditScript, '.')
if ($code -ne 0) {
    Add-Failure 'audit' "audit_repo.py failed (exit $code)"
    Stop-WithError "repo audit failed (exit $code); see $(Join-Path $LogDir 'audit.log'). Tracked game data, lifted output or history issues must be fixed before release."
}
$auditLog = Join-Path $LogDir 'audit.log'
if (-not (Select-String -LiteralPath $auditLog -Pattern 'CLEAN' -Quiet)) {
    Stop-WithError "repo audit did not report CLEAN; see $auditLog"
}
Add-Pass 'audit'

# --- Headless smoke ----------------------------------------------------------
$code = Invoke-Step -Name 'smoke' -Command $PythonCmd -ArgList @(
    'tools/smoke_test.py', '--exe', $ExePath, '--game-dir', $GameDir
)
$smokeLog = Join-Path $LogDir 'smoke.log'
$smokeOk = ($code -eq 0) -and (Test-Path -LiteralPath $smokeLog) -and
    (Select-String -LiteralPath $smokeLog -Pattern 'SMOKE OK' -Quiet)
if (-not $smokeOk) {
    Stop-WithError "headless smoke test failed (exit $code); see $smokeLog"
}
Add-Pass 'smoke'

# --- Optional full headless tests --------------------------------------------
if ($opt.FullTests) {
    $fullSteps = @(
        @{ Name = 'save_format_selftest'; ArgList = @('tools/save_format.py', '--selftest') },
        @{ Name = 'crash_triage_selftest'; ArgList = @('tools/crash_triage.py', '--selftest') },
        @{ Name = 'debug_run_selftest';   ArgList = @('tools/debug_run.py', '--selftest') },
        @{ Name = 'inspect_miss_selftest'; ArgList = @('tools/inspect_miss.py', '--selftest') },
        @{ Name = 'test_lift_tables';     ArgList = @('tools/test_lift_tables.py') },
        @{ Name = 'video_selftest';       ArgList = @('tools/run_video_selftest.py') },
        @{ Name = 'runtime_selftest';     ArgList = @('tools/run_runtime_selftest.py') },
        @{ Name = 'enhancements_test';    ArgList = @('tools/enhancements_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'host_options_test';    ArgList = @('tools/host_options_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'settings_golden_test'; ArgList = @('tools/settings_golden_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'safe_mode_test';       ArgList = @('tools/safe_mode_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'error_page_test';      ArgList = @('tools/error_page_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'first_run_test';       ArgList = @('tools/first_run_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'host_ui_test';         ArgList = @('tools/host_ui_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'screenshot_test';      ArgList = @('tools/screenshot_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'host_title_test';      ArgList = @('tools/host_title_test.py', '--exe', $ExePath) },
        @{ Name = 'arch_fixture_test';    ArgList = @('tools/arch_fixture_test.py') },
        @{ Name = 'audio_test';           ArgList = @('tools/audio_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'audio_fidelity';       ArgList = @('tools/audio_fidelity.py', '--check') },
        @{ Name = 'audio_mixer_test';     ArgList = @('tools/audio_mixer_test.py') },
        @{ Name = 'mode_test';            ArgList = @('tools/mode_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'error_config_test';    ArgList = @('tools/error_config_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'save_backup_test';     ArgList = @('tools/save_backup_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'save_atomic_test';     ArgList = @('tools/save_atomic_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'file_dialog_test';     ArgList = @('tools/file_dialog_test.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'playtest';             ArgList = @('tools/playtest.py', '--all', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'conformance';          ArgList = @('tools/conformance.py', 'run', '--scenario', 'all', '--check', '--recomp-exe', $ExePath, '--game-dir', $GameDir) }
    )
    foreach ($step in $fullSteps) {
        $c = Invoke-Step -Name $step.Name -Command $PythonCmd -ArgList $step.ArgList
        if ($c -ne 0) {
            Add-Failure $step.Name "exit $c (log: $(Join-Path $LogDir ($step.Name + '.log')))"
        } else {
            Add-Pass $step.Name
        }
    }
}

# --- Optional interactive desktop tests --------------------------------------
if ($opt.DesktopTests) {
    $desktopSteps = @(
        @{ Name = 'real_mouse_smoke';  ArgList = @('tools/real_mouse_smoke.py', '--exe', $ExePath, '--game-dir', $GameDir) },
        @{ Name = 'real_window_smoke'; ArgList = @('tools/real_window_smoke.py', '--exe', $ExePath, '--game-dir', $GameDir) }
    )
    foreach ($step in $desktopSteps) {
        $c = Invoke-Step -Name $step.Name -Command $PythonCmd -ArgList $step.ArgList
        if ($c -ne 0) {
            Add-Failure $step.Name "exit $c (log: $(Join-Path $LogDir ($step.Name + '.log')))"
        } else {
            Add-Pass $step.Name
        }
    }
}

# --- Optional source-only package --------------------------------------------
if ($opt.Package) {
    $powershell = 'powershell.exe'
    $packageScript = Join-Path $Root 'scripts\package_release.ps1'
    $code = Invoke-Step -Name 'package' -Command @($powershell) -ArgList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $packageScript
    )
    if ($code -ne 0) {
        Add-Failure 'package' "exit $code (log: $(Join-Path $LogDir 'package.log'))"
    } else {
        Add-Pass 'package'
    }
}

# --- Summary -----------------------------------------------------------------
Write-Host ""
Write-Host "Release verification summary:"
foreach ($p in $script:Passed) { Write-Host "  PASS  $p" }
foreach ($f in $script:Failures) { Write-Host "  FAIL  $f" }
foreach ($s in $script:Skipped) { Write-Host "  SKIP  $s (optional; needs generated lift metadata)" }
if ($script:Failures.Count -gt 0) {
    Write-Host "VERIFY FAILED ($($script:Failures.Count) failure(s))"
    exit 1
}
Write-Host "VERIFY OK (version in CMakeLists.txt; logs in $LogDir)"
exit 0
