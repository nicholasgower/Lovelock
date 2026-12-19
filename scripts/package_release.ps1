#requires -Version 5.1
<#
.SYNOPSIS
Create a clean source-only release archive of SimEarthRecomp without game data.

.DESCRIPTION
Builds a source release zip with `git archive` from a committed ref (default
HEAD).  The archive contains only files tracked in git, so user-supplied game
files, generated lifted C (src/recomp/gen), build outputs, work logs and local
saves/snapshots can never enter it.  No compiled executable is included:
lifted code and executables linked from it are derivative works of the original
game binary and are not redistributed.

The script validates that CMakeLists.txt project VERSION and CHANGELOG.md agree,
refuses to overwrite existing artifacts unless -Force is given, and writes:
  <output>/SimEarthRecomp-<version>-source.zip
  <output>/SimEarthRecomp-<version>-source.zip.sha256
  <output>/SimEarthRecomp-<version>-manifest.txt

Usage:
  powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 [options]

Options (PowerShell -Name and GNU --name forms are both accepted):
  --version X.Y.Z       expected version (default: CMakeLists.txt); mismatch fails
  --ref REF             git commit/tag/ref to archive (default: HEAD)
  --output-dir DIR      output directory (default: out/release; relative to repo root)
  --force               overwrite the three exact artifact files if they exist
  --allow-dirty         allow packaging with uncommitted tracked changes (the
                        committed ref is archived; working tree changes are not)
  --dry-run             validate and print the plan without writing files
  --verbose             list every file in the source archive during dry-run
  --help                show this help
#>
$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

$Usage = @'
Usage:
  powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 [options]

Options:
  --version X.Y.Z       expected version (default: CMakeLists.txt); mismatch fails
  --ref REF             git commit/tag/ref to archive (default: HEAD)
  --output-dir DIR      output directory (default: out/release)
  --force               overwrite the three exact artifact files if they exist
  --allow-dirty         package committed ref even if tracked files are modified
  --dry-run             validate and print the plan without writing files
  --verbose             list archive files during dry-run
  --help                show this help
'@

function Stop-WithError([string]$Message) {
    [Console]::Error.WriteLine("ERROR: $Message")
    exit 1
}

$InvokeDir = (Get-Location).Path
$opt = @{
    Version    = $null
    Ref        = 'HEAD'
    OutputDir  = 'out/release'
    Force      = $false
    AllowDirty = $false
    DryRun     = $false
    Verbose    = $false
    Help       = $false
}

$i = 0
while ($i -lt $args.Count) {
    $tok = [string]$args[$i]
    if ($tok -eq '--help' -or $tok -eq '-help' -or $tok -eq '-h' -or $tok -eq '-?') {
        $opt.Help = $true
        $i++
        continue
    }
    if ($tok -notmatch '^(--?[A-Za-z][A-Za-z0-9_-]*)(?:=(.*))?$') {
        Stop-WithError "unexpected argument '$tok'; see --help"
    }
    $rawName = $tok.TrimStart('-')
    if ($rawName.Contains('=')) { $rawName = $rawName.Substring(0, $rawName.IndexOf('=')) }
    $inline = $null
    if ($tok.Contains('=')) { $inline = $tok.Substring($tok.IndexOf('=') + 1) }
    $name = ($rawName -replace '[-_]', '').ToLowerInvariant()

    if (@('version', 'ref', 'outputdir') -contains $name) {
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
            'version'   { $opt.Version = $val }
            'ref'       { $opt.Ref = $val }
            'outputdir' { $opt.OutputDir = $val }
        }
        $i++
        continue
    }

    if ($null -ne $inline) {
        Stop-WithError "option --$rawName does not take a value"
    }
    switch ($name) {
        'force'      { $opt.Force = $true }
        'allowdirty' { $opt.AllowDirty = $true }
        'dryrun'     { $opt.DryRun = $true }
        'verbose'    { $opt.Verbose = $true }
        default      { Stop-WithError "unknown option '$tok'; see --help" }
    }
    $i++
}

if ($opt.Help) {
    Write-Host $Usage
    exit 0
}

$Root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $Root

function Invoke-GitCapture {
    param([string[]]$GitArgs)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = & git -C $Root @GitArgs 2>&1
        $code = $LASTEXITCODE
    } catch {
        $ErrorActionPreference = $prev
        return [pscustomobject]@{ Code = 127; Lines = @(); Text = $_.Exception.Message }
    } finally {
        $ErrorActionPreference = $prev
    }
    $lines = @()
    if ($null -ne $out) {
        foreach ($line in @($out)) {
            $lines += [string]$line
        }
    }
    return [pscustomobject]@{
        Code  = [int]$code
        Lines = $lines
        Text  = ($lines -join "`n")
    }
}

if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Stop-WithError "git not found on PATH"
}

$cmakePath = Join-Path $Root 'CMakeLists.txt'
$changelogPath = Join-Path $Root 'CHANGELOG.md'
if (-not (Test-Path -LiteralPath $cmakePath -PathType Leaf)) {
    Stop-WithError "CMakeLists.txt not found under repo root: $Root"
}
if (-not (Test-Path -LiteralPath $changelogPath -PathType Leaf)) {
    Stop-WithError "CHANGELOG.md not found under repo root: $Root"
}

$cmakeText = [IO.File]::ReadAllText($cmakePath)
if ($cmakeText -notmatch 'project\s*\(\s*SimEarthRecomp\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
    Stop-WithError "cannot read project(SimEarthRecomp VERSION X.Y.Z) from CMakeLists.txt"
}
$cmakeVersion = $matches[1]
if ([string]::IsNullOrWhiteSpace($opt.Version)) {
    $Version = $cmakeVersion
} else {
    $Version = $opt.Version
    if ($Version -ne $cmakeVersion) {
        Stop-WithError "version mismatch: requested $Version but CMakeLists.txt project VERSION is $cmakeVersion"
    }
}
if ($Version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+$') {
    Stop-WithError "invalid version '$Version' (expected X.Y.Z)"
}
$changelogText = [IO.File]::ReadAllText($changelogPath)
$versionHeading = '##\s+' + [regex]::Escape($Version) + '(?:\s|$)'
if (-not ([regex]::IsMatch($changelogText, $versionHeading, [Text.RegularExpressions.RegexOptions]::Multiline))) {
    Stop-WithError "CHANGELOG.md has no '## $Version' heading matching CMakeLists.txt project VERSION"
}

$top = Invoke-GitCapture @('rev-parse', '--show-toplevel')
if ($top.Code -ne 0 -or [string]::IsNullOrWhiteSpace($top.Text)) {
    Stop-WithError "not a git repository: $Root"
}

$dirty = Invoke-GitCapture @('status', '--porcelain', '--untracked-files=no')
if ($dirty.Code -ne 0) {
    Stop-WithError "git status failed: $($dirty.Text)"
}
if (-not [string]::IsNullOrWhiteSpace($dirty.Text)) {
    if (-not $opt.AllowDirty) {
        Stop-WithError "working tree has uncommitted tracked changes; commit or stash them first, or pass --allow-dirty (the committed ref is still what gets archived)"
    }
    Write-Host "WARNING: working tree has uncommitted tracked changes; archiving committed ref '$($opt.Ref)' only."
}

$rev = Invoke-GitCapture @('rev-parse', '--verify', '--quiet', ($opt.Ref + '^{commit}'))
if ($rev.Code -ne 0 -or [string]::IsNullOrWhiteSpace($rev.Text)) {
    Stop-WithError "git ref not found: $($opt.Ref)"
}
$commitHash = $rev.Lines[0].Trim()

$meta = Invoke-GitCapture @('show', '-s', '--format=%H%n%cI%n%s', $commitHash)
if ($meta.Code -ne 0 -or $meta.Lines.Count -lt 3) {
    Stop-WithError "cannot read commit metadata for $commitHash"
}
$fullHash = $meta.Lines[0].Trim()
$commitDate = $meta.Lines[1].Trim()
$commitSubject = ($meta.Lines[2..($meta.Lines.Count - 1)] -join ' ').Trim()

$ls = Invoke-GitCapture @('ls-tree', '-r', '--name-only', $commitHash)
if ($ls.Code -ne 0) {
    Stop-WithError "git ls-tree failed for ${commitHash}: $($ls.Text)"
}
$trackedFiles = @()
foreach ($line in $ls.Lines) {
    if (-not [string]::IsNullOrWhiteSpace($line)) { $trackedFiles += $line.Trim() }
}
if ($trackedFiles.Count -eq 0) {
    Stop-WithError "ref $($opt.Ref) has no tracked files"
}

$forbiddenPath = '(?i)(^|/)(\.git|src/recomp/gen|work|build|out|dist|game_data)(/|$)'
$forbiddenExt = '(?i)\.(exe|dll|ovl|com|sys|drv|vxd|ocx|iso|img|ima|cue|mdf|ccd|nrg|dat|ndx|win|cfg|pla|pcx|lbm|voc|wav|mid|mus|xmi|mp3|ogg|avi|mpg|smk|flc|fli|pak|wad|grp|res|rez|vol|gob|lfd|obj|lib|pdb|pyc|pyo|zip|7z|cab)$'
$liftedName = '(?i)(^|/)(recomp_[0-9]+\.c|recomp_all\.h|recomp_dispatch\.c|recomp_symbols\.h|recomp_symbols\.c)$'
foreach ($f in $trackedFiles) {
    if ($f -match $forbiddenPath -or $f -match $forbiddenExt -or $f -match $liftedName) {
        Stop-WithError "refusing to package forbidden file in $($opt.Ref): $f"
    }
}

$requiredFiles = @(
    'CMakeLists.txt',
    'README.md',
    'LICENSE',
    'NOTICE',
    'AGENTS.md',
    'CHANGELOG.md',
    'docs/RELEASE.md',
    'analysis/semantic_symbols.toml',
    'tools/lift_simearth.py',
    'tools/check_symbols.py',
    'tools/check_docs.py',
    'tools/save_format.py',
    'tools/run_runtime_selftest.py',
    'tools/run_video_selftest.py',
    'tools/test_lift_tables.py',
    'scripts/build.ps1',
    'scripts/verify_release.ps1',
    'scripts/package_release.ps1',
    '.github/workflows/repo-hygiene.yml',
    '.github/workflows/release-verify-selfhosted.yml'
)
foreach ($req in $requiredFiles) {
    if ($trackedFiles -notcontains $req) {
        Stop-WithError "refusing to package: required release file is not tracked in $($opt.Ref): $req"
    }
}

$OutDir = $opt.OutputDir
if (-not [IO.Path]::IsPathRooted($OutDir)) {
    $OutDir = Join-Path $Root $OutDir
}
$OutDir = [IO.Path]::GetFullPath($OutDir)
if (Test-Path -LiteralPath $OutDir -PathType Leaf) {
    Stop-WithError "output path exists and is a file, not a directory: $OutDir"
}

$baseName = "SimEarthRecomp-$Version-source"
$zipPath = Join-Path $OutDir ($baseName + '.zip')
$shaPath = Join-Path $OutDir ($baseName + '.zip.sha256')
$manifestPath = Join-Path $OutDir ("SimEarthRecomp-$Version-manifest.txt")
$prefix = "SimEarthRecomp-$Version/"

$conflicts = @()
foreach ($p in @($zipPath, $shaPath, $manifestPath)) {
    if (Test-Path -LiteralPath $p) { $conflicts += $p }
}

if ($opt.DryRun) {
    Write-Host "SimEarthRecomp source package (dry run)"
    Write-Host "  version:    $Version (matches CMakeLists.txt and CHANGELOG.md)"
    Write-Host "  ref:        $($opt.Ref) -> $fullHash"
    Write-Host "  commit:     $commitDate $commitSubject"
    Write-Host "  files:      $($trackedFiles.Count) tracked source files"
    Write-Host "  archive:    $zipPath"
    Write-Host "  checksum:   $shaPath"
    Write-Host "  manifest:   $manifestPath"
    if ($conflicts.Count -gt 0) {
        if ($opt.Force) {
            Write-Host "  existing outputs would be replaced (-Force): $($conflicts.Count) file(s)"
        } else {
            Write-Host "  note: existing output file(s) present; a real run would refuse without -Force"
        }
    }
    if ($opt.Verbose) {
        Write-Host "Tracked files:"
        foreach ($f in $trackedFiles) { Write-Host "  $f" }
    }
    Write-Host "Dry run OK: no archive or sidecar files were written."
    exit 0
}

if ($conflicts.Count -gt 0 -and -not $opt.Force) {
    Stop-WithError ("refusing to overwrite existing artifact file(s): " + ($conflicts -join '; ') + ". Pass --force to overwrite exactly these files or choose another --output-dir.")
}

if (-not (Test-Path -LiteralPath $OutDir -PathType Container)) {
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
}

$guid = [guid]::NewGuid().ToString('N')
$tmpZip = Join-Path $OutDir (".$baseName.$guid.tmp.zip")
$tmpSha = Join-Path $OutDir (".$baseName.$guid.tmp.sha256")
$tmpManifest = Join-Path $OutDir (".SimEarthRecomp-$Version.$guid.tmp.manifest.txt")

try {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $archiveOut = & git -C $Root archive --format=zip ("--prefix=$prefix") ("--output=$tmpZip") $fullHash 2>&1
        $archiveCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prev
    }
    if ($archiveCode -ne 0 -or -not (Test-Path -LiteralPath $tmpZip -PathType Leaf)) {
        Stop-WithError "git archive failed (exit $archiveCode): $(($archiveOut -join ' ').Trim())"
    }

    # Inspect the completed zip so ignored/untracked/game/derived files are
    # proven absent rather than merely assumed absent from git.
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $entryRel = @()
    $zip = [IO.Compression.ZipFile]::OpenRead($tmpZip)
    try {
        foreach ($e in $zip.Entries) {
            $full = ($e.FullName -replace '\\', '/')
            if ($full.EndsWith('/')) { continue }
            if (-not $full.StartsWith($prefix)) {
                Stop-WithError "archive entry is outside expected prefix '$prefix': $full"
            }
            $rel = $full.Substring($prefix.Length)
            if ($rel -match $forbiddenPath -or $rel -match $forbiddenExt -or $rel -match $liftedName) {
                Stop-WithError "archive contains forbidden file: $rel"
            }
            $entryRel += $rel
        }
    } finally {
        $zip.Dispose()
    }
    if ($entryRel.Count -ne $trackedFiles.Count) {
        Stop-WithError "archive file count ($($entryRel.Count)) does not match tracked file count ($($trackedFiles.Count))"
    }
    foreach ($req in $requiredFiles) {
        if ($entryRel -notcontains $req) {
            Stop-WithError "archive is missing required release file: $req"
        }
    }

    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $tmpZip).Hash.ToLowerInvariant()
    $zipName = Split-Path -Leaf $zipPath
    $manifest = @(
        "SimEarthRecomp $Version source release artifact",
        "Version: $Version",
        "Ref: $($opt.Ref)",
        "Commit: $fullHash",
        "Commit date: $commitDate",
        "Commit subject: $commitSubject",
        "Archive: $zipName",
        "SHA256: $hash",
        "Files: $($entryRel.Count) tracked source files from git",
        "Excludes: original SimEarth game files, generated lifted C (src/recomp/gen),",
        "          compiled binaries, build outputs and work/ logs/snapshots.",
        "Notes: source only; supply your own legal SimEarth DOS copy and build locally.",
        "See docs/RELEASE.md for build and verification instructions."
    ) -join "`n"
    $manifest = $manifest + "`n"

    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [IO.File]::WriteAllText($tmpSha, "$hash  $zipName`n", $utf8)
    [IO.File]::WriteAllText($tmpManifest, $manifest, $utf8)

    if ($opt.Force) {
        foreach ($p in @($zipPath, $shaPath, $manifestPath)) {
            if (Test-Path -LiteralPath $p) {
                Remove-Item -LiteralPath $p -Force
            }
        }
    }
    [IO.File]::Move($tmpZip, $zipPath)
    $tmpZip = $null
    [IO.File]::Move($tmpSha, $shaPath)
    $tmpSha = $null
    [IO.File]::Move($tmpManifest, $manifestPath)
    $tmpManifest = $null

    $size = (Get-Item -LiteralPath $zipPath).Length
    Write-Host "Packaged SimEarthRecomp $Version source artifact"
    Write-Host "  commit:   $fullHash ($commitDate)"
    Write-Host "  files:    $($entryRel.Count) tracked source files (no game data / gen / work / build)"
    Write-Host "  zip:      $zipPath ($size bytes)"
    Write-Host "  sha256:   $hash"
    Write-Host "  checksum: $shaPath"
    Write-Host "  manifest: $manifestPath"
} finally {
    foreach ($p in @($tmpZip, $tmpSha, $tmpManifest)) {
        if ($null -ne $p -and (Test-Path -LiteralPath $p)) {
            Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue
        }
    }
}
exit 0
