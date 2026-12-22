<#
.SYNOPSIS
Build Lovelock for Wii U (Aroma homebrew) and package it as a WUHB bundle.

.DESCRIPTION
End-to-end Windows build pipeline:
  1. locate the user's SimEarth DOS files (never committed/copied into git);
  2. lift SIMEARTH.EXE + *.OVL if src/recomp/gen is missing or -ForceLift;
  3. stage the required game files under work/wiiu/content (gitignored);
  4. cross-compile with devkitPro (devkitPPC + wut + wiiu-sdl2) via MSYS2;
  5. create build/wiiu/Lovelock.rpx and build/wiiu/Lovelock.wuhb (Aroma WUHB
     with embedded game content, icon, TV and GamePad splash images);
  6. validate the artifacts with tools/check_wiiu_build.py; and
  7. lay out out/wiiu/wiiu/apps/Lovelock/Lovelock.wuhb (copy the "wiiu"
     folder to the SD card root) plus Lovelock-WiiU-Aroma.zip + sha256.

.PARAMETER GameDir
Folder containing SIMEARTH.EXE, *.OVL, SHARED.*, HCEGAIA.* and SIMEARTH.CFG.
Defaults to $env:SIMEARTH_DIR, then the documented local SimEarth path.

.PARAMETER RpxOnly
Only build Lovelock.rpx (no game content / WUHB / Aroma package).

.PARAMETER ForceLift
Re-run tools/lift_simearth.py even if src/recomp/gen already exists.

.PARAMETER NoZip
Skip Lovelock-WiiU-Aroma.zip (the out/wiiu SD folder is still populated).

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\build_wiiu.ps1 -GameDir "C:\Games\SimEarth"

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\build_wiiu.ps1 -GameDir "C:\Games\SimEarth" -ForceLift -Jobs 8
#>
[CmdletBinding()]
param(
    [string]$GameDir = "",
    [string]$BuildDir = "build\wiiu",
    [string]$ContentDir = "work\wiiu\content",
    [string]$OutDir = "out\wiiu",
    [int]$Jobs = 0,
    [switch]$ForceLift,
    [switch]$RpxOnly,
    [switch]$NoZip
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

function Write-Step([string]$msg) { Write-Host "==> $msg" -ForegroundColor Cyan }

function Convert-ToMsysPath([string]$Path) {
    $full = $Path
    if (-not [System.IO.Path]::IsPathRooted($full)) {
        $full = Join-Path (Get-Location).Path $full
    }
    $full = [System.IO.Path]::GetFullPath($full)
    if ($full -match '^([A-Za-z]):\\(.*)$') {
        return "/" + $Matches[1].ToLowerInvariant() + "/" + ($Matches[2] -replace '\\', '/')
    }
    return ($full -replace '\\', '/')
}

function Invoke-Lift([string]$gameDir, [string]$logPath, [string]$reportPath) {
    $lift = Join-Path $root "tools\lift_simearth.py"
    $py = Get-Command py -ErrorAction SilentlyContinue
    $py3 = Get-Command python -ErrorAction SilentlyContinue
    if ($py) {
        & $py.Source -3.14 $lift --game-dir $gameDir --report $reportPath 2>&1 |
            Tee-Object -FilePath $logPath
    } elseif ($py3) {
        & $py3.Source $lift --game-dir $gameDir --report $reportPath 2>&1 |
            Tee-Object -FilePath $logPath
    } else {
        throw "Python with capstone/unicorn not found (expected 'py -3.14' or 'python')."
    }
    if ($LASTEXITCODE -ne 0) {
        throw "Lift failed (exit $LASTEXITCODE); see $logPath"
    }
    if (-not (Test-Path (Join-Path $root "src\recomp\gen\recomp_all.h"))) {
        throw "Lift completed but src\recomp\gen\recomp_all.h is missing."
    }
}

# Game files required by the runtime's resource validation, plus optional
# files that improve in-game behavior.  Source names are matched
# case-insensitively and staged with canonical uppercase names.
$RequiredGameFiles = @(
    "SIMEARTH.EXE", "GR.OVL", "GLOBE.OVL", "MAP.OVL", "SIM.OVL",
    "SHARED.DAT", "SHARED.NDX", "HCEGAIA.DAT", "HCEGAIA.NDX", "SIMEARTH.CFG"
)
$OptionalGameFiles = @("SIMEARTH.WIN")

# ---------------------------------------------------------------------------
# 1. Resolve inputs
# ---------------------------------------------------------------------------
if (-not $GameDir) {
    if ($env:SIMEARTH_DIR) { $GameDir = $env:SIMEARTH_DIR }
}
if (-not $GameDir -and -not $RpxOnly) {
    $defaultGame = "C:\Users\steph\Documents\emulators\emulators\DOS\roms\SimEarth"
    if (Test-Path -LiteralPath $defaultGame) { $GameDir = $defaultGame }
}
if (-not $RpxOnly) {
    if (-not $GameDir) {
        throw "No SimEarth folder given. Pass -GameDir <dir> or set SIMEARTH_DIR."
    }
    if (-not (Test-Path -LiteralPath $GameDir -PathType Container)) {
        throw "SimEarth folder not found: $GameDir"
    }
    $GameDir = (Resolve-Path -LiteralPath $GameDir).Path
}

$msys = $env:SIMEARTH_MSYS2
if (-not $msys) {
    foreach ($cand in @("C:\msys64", "C:\devkitPro\msys2")) {
        if (Test-Path -LiteralPath (Join-Path $cand "usr\bin\bash.exe")) {
            $msys = $cand; break
        }
    }
}
if (-not $msys -or -not (Test-Path -LiteralPath (Join-Path $msys "usr\bin\bash.exe"))) {
    throw "devkitPro MSYS2 bash not found. Install devkitPro (wiiu-dev, wiiu-sdl2) or set SIMEARTH_MSYS2."
}
$msys = (Resolve-Path -LiteralPath $msys).Path
$sdlHeader = Join-Path $msys "opt\devkitpro\portlibs\wiiu\include\SDL2\SDL.h"
if (-not (Test-Path -LiteralPath $sdlHeader)) {
    throw "Wii U toolchain/SDL2 missing under $msys\opt\devkitpro. Install with devkitPro pacman: wiiu-dev wiiu-sdl2."
}

New-Item -ItemType Directory -Force (Join-Path $root "work\wiiu") | Out-Null
$liftReportPath = Join-Path $root "work\wiiu\lift_report.txt"

# ---------------------------------------------------------------------------
# 2. Lift generated C if needed
# ---------------------------------------------------------------------------
$genAll = Join-Path $root "src\recomp\gen\recomp_all.h"
$needLift = $ForceLift -or -not (Test-Path $genAll) -or -not (Test-Path (Join-Path $root "src\recomp\gen\recomp_symbols.c"))
if ($needLift) {
    if ($RpxOnly -and -not $GameDir) {
        throw "src\recomp\gen is missing; pass -GameDir to lift before -RpxOnly."
    }
    Write-Step "Lifting SimEarth to C (report: work\wiiu\lift_report.txt)"
    Invoke-Lift $GameDir (Join-Path $root "work\wiiu\lift.log") $liftReportPath
} else {
    Write-Host "    src\recomp\gen already present (use -ForceLift to regenerate)"
}

# ---------------------------------------------------------------------------
# 3. Generate artwork + stage user-supplied game content (work/ is gitignored)
# ---------------------------------------------------------------------------
$assetDir = Join-Path $root "work\wiiu\assets"
$assetM = Convert-ToMsysPath $assetDir
if ($RpxOnly) {
    $assetM = ""
} else {
    Write-Step "Generating WUHB artwork in work\wiiu\assets"
    $artScript = Join-Path $root "tools\make_wiiu_art.py"
    if ($py) { & $py.Source -3.14 $artScript --out $assetDir }
    else { & python $artScript --out $assetDir }
    if ($LASTEXITCODE -ne 0) { throw "Wii U artwork generation failed." }
}

$contentM = $null
if (-not $RpxOnly) {
    Write-Step "Staging user-supplied SimEarth files into $ContentDir"
    $srcFiles = @(Get-ChildItem -LiteralPath $GameDir -File)
    $missing = @()
    foreach ($name in $RequiredGameFiles) {
        $hit = $srcFiles | Where-Object { $_.Name -ieq $name } | Select-Object -First 1
        if (-not $hit) { $missing += $name }
    }
    if ($missing.Count -gt 0) {
        throw ("SimEarth folder '$GameDir' is missing required file(s): " + ($missing -join ", "))
    }
    $contentPath = Join-Path $root $ContentDir
    if (Test-Path -LiteralPath $contentPath) {
        Remove-Item -LiteralPath $contentPath -Recurse -Force
    }
    New-Item -ItemType Directory -Force $contentPath | Out-Null
    foreach ($name in ($RequiredGameFiles + $OptionalGameFiles)) {
        $hit = $srcFiles | Where-Object { $_.Name -ieq $name } | Select-Object -First 1
        if ($hit) {
            Copy-Item -LiteralPath $hit.FullName -Destination (Join-Path $contentPath $name) -Force
        } elseif ($OptionalGameFiles -contains $name) {
            Write-Host "    optional file not present: $name"
        }
    }
    $exeStaged = Join-Path $contentPath "SIMEARTH.EXE"
    $mz = [System.IO.File]::ReadAllBytes($exeStaged)
    if ($mz.Length -lt 2 -or $mz[0] -ne 0x4D -or $mz[1] -ne 0x5A) {
        throw "Staged SIMEARTH.EXE is not a DOS MZ executable."
    }
    Write-Host ("    staged {0} files ({1:N0} bytes) - gitignored, embedded only in this WUHB" -f `
        (Get-ChildItem -LiteralPath $contentPath -File).Count,
        ((Get-ChildItem -LiteralPath $contentPath -File | Measure-Object Length -Sum).Sum))
    $contentM = Convert-ToMsysPath $contentPath
}

# ---------------------------------------------------------------------------
# 4. Cross-compile RPX (+ WUHB) with devkitPro
# ---------------------------------------------------------------------------
Write-Step "Building Lovelock for Wii U (devkitPPC + wut + SDL2)"
$buildM = Convert-ToMsysPath $BuildDir
$shM = Convert-ToMsysPath (Join-Path $root "scripts\build_wiiu.sh")
$jobsVal = if ($Jobs -gt 0) { "$Jobs" } else { "" }
$rpxOnlyFlag = if ($RpxOnly) { "1" } else { "0" }
$bashCmd = "export SIMEARTH_WIIU_RPX_ONLY='$rpxOnlyFlag'; export JOBS='$jobsVal';"
if ($contentM) { $bashCmd += " export SIMEARTH_WIIU_CONTENT='$contentM';" }
if ($assetM) { $bashCmd += " export SIMEARTH_WIIU_ASSET_DIR='$assetM';" }
$bashCmd += " '$shM' '$buildM'"
$buildLog = Join-Path $root "work\wiiu\build.log"
& (Join-Path $msys "usr\bin\bash.exe") -lc $bashCmd 2>&1 | Tee-Object -FilePath $buildLog
if ($LASTEXITCODE -ne 0) {
    throw "Wii U build failed (exit $LASTEXITCODE); see $buildLog"
}

$rpxFull = [System.IO.Path]::GetFullPath((Join-Path $root (Join-Path $BuildDir "Lovelock.rpx")))
if (-not (Test-Path -LiteralPath $rpxFull)) { throw "Build did not produce $rpxFull" }
$wuhbFull = [System.IO.Path]::GetFullPath((Join-Path $root (Join-Path $BuildDir "Lovelock.wuhb")))
if (-not $RpxOnly -and -not (Test-Path -LiteralPath $wuhbFull)) {
    throw "Build did not produce $wuhbFull"
}

# ---------------------------------------------------------------------------
# 5. Validate artifacts
# ---------------------------------------------------------------------------
Write-Step "Validating build artifacts"
$checker = Join-Path $root "tools\check_wiiu_build.py"
$checkArgs = @("tools\check_wiiu_build.py", "--rpx", $rpxFull)
if (-not $RpxOnly) { $checkArgs += @("--wuhb", $wuhbFull, "--sha256") }
$py = Get-Command py -ErrorAction SilentlyContinue
if ($py) { & $py.Source -3.14 @checkArgs } else { & python @checkArgs }
if ($LASTEXITCODE -ne 0) { throw "Artifact validation failed." }

if ($RpxOnly) {
    Write-Host ""
    Write-Host "Built RPX only: $rpxFull"
    exit 0
}

# ---------------------------------------------------------------------------
# 6. Package Aroma SD-card layout (sd:/wiiu/apps/Lovelock/Lovelock.wuhb)
# ---------------------------------------------------------------------------
Write-Step "Packaging Aroma homebrew layout in $OutDir"
$outFull = [System.IO.Path]::GetFullPath((Join-Path $root $OutDir))
$pkgAppDir = Join-Path $outFull "wiiu\apps\Lovelock"
New-Item -ItemType Directory -Force $pkgAppDir | Out-Null
Copy-Item -LiteralPath $wuhbFull -Destination (Join-Path $outFull "Lovelock.wuhb") -Force
Copy-Item -LiteralPath $wuhbFull -Destination (Join-Path $pkgAppDir "Lovelock.wuhb") -Force

$readme = @"
Lovelock for Wii U (Aroma homebrew)
===================================

Install
-------
1. Copy this "wiiu" folder to the root of your Wii U SD card, giving:
     sd:/wiiu/apps/Lovelock/Lovelock.wuhb
2. Boot Aroma.  With the Homebrew on Menu plugin, Lovelock appears on the
   Wii U Menu; launch it from there.

This bundle embeds your own SimEarth DOS files read-only at /vol/content.
Do not redistribute it; SimEarth is still copyrighted by its owners.

Writable data
-------------
Saves, host.ini, logs and work/ are created on first run under:
  sd:/wiiu/apps/Lovelock/
(If the SD card is unavailable the app falls back to /vol/save.)

GamePad controls
----------------
Touchscreen       Move pointer + left mouse button (tap/click and drag)
Right stick       Move pointer (a host arrow cursor is drawn)
ZR / ZL           Left / right mouse button
A / B / X / Y     Enter / Escape / Space / Backspace
D-pad             Arrow keys
L / R             F1 (Help) / Tab
Plus              Lovelock settings overlay (F9: scale, volume, sound, ...)
Minus             Wii U software keyboard for text entry

A physical USB keyboard/mouse is also handled through SDL where available.

Notes
-----
- First release tested under Cemu 2.6 (headless virtual desktop); physical
  Wii U hardware validation is still pending.
- Host file dialogs are disabled; Save/Load use the guest's own picker.
- "Restart game" in the settings overlay is not available on Wii U.
"@
Set-Content -LiteralPath (Join-Path $pkgAppDir "README.txt") -Value $readme -Encoding ASCII

$zipFull = Join-Path $outFull "Lovelock-WiiU-Aroma.zip"
if (-not $NoZip) {
    if (Test-Path -LiteralPath $zipFull) { Remove-Item -LiteralPath $zipFull -Force }
    Compress-Archive -Path (Join-Path $outFull "wiiu") -DestinationPath $zipFull -CompressionLevel Optimal
    $zipHash = (Get-FileHash -LiteralPath $zipFull -Algorithm SHA256).Hash.ToLowerInvariant()
    $wuhbHash = (Get-FileHash -LiteralPath $wuhbFull -Algorithm SHA256).Hash.ToLowerInvariant()
    Set-Content -LiteralPath "$zipFull.sha256" -Value "$zipHash  Lovelock-WiiU-Aroma.zip" -Encoding ASCII
    Write-Step "Checking Aroma package"
    $zipArgs = @("tools\check_wiiu_build.py", "--wuhb", $wuhbFull, "--zip", $zipFull)
    if ($py) { & $py.Source -3.14 @zipArgs } else { & python @zipArgs }
    if ($LASTEXITCODE -ne 0) { throw "Aroma package validation failed." }
    Write-Host ""
    Write-Host "Built:  $rpxFull"
    Write-Host "        $wuhbFull"
    Write-Host "Aroma SD layout: $pkgAppDir\Lovelock.wuhb"
    Write-Host "Aroma zip:       $zipFull"
    Write-Host "                 sha256 $zipHash"
    Write-Host "WUHB sha256:     $wuhbHash"
} else {
    Write-Host ""
    Write-Host "Built:  $rpxFull"
    Write-Host "        $wuhbFull"
    Write-Host "Aroma SD layout: $pkgAppDir\Lovelock.wuhb"
    Write-Host "Zip skipped (-NoZip)."
}
