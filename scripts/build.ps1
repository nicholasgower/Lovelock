# Build Lovelock with MSVC (x64 host; 16-bit guest is emulated).
#   scripts\build.ps1 [-Release] [-Gdi] [-Sdl <SDL2 development folder>]
# The default window is SDL2, from "py -3.14 scripts\get_sdl_windows.py".
# -Gdi builds the Win32 GDI window instead, which has no gamepad support.
param([switch]$Release, [switch]$Gdi, [string]$Sdl)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

$vcvars = $env:VCVARS
if (-not $vcvars) {
    $cands = @(
        "${env:ProgramFiles}\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
    $vcvars = $cands | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $vcvars) { Write-Output "no vcvars64.bat found; set VCVARS"; exit 1 }

if (-not $Gdi) {
    if (-not $Sdl) {
        $Sdl = Get-ChildItem "work\release_tools\sdl-msvc" -Directory -ErrorAction SilentlyContinue |
            Select-Object -First 1 | ForEach-Object { $_.FullName }
    }
    if (-not $Sdl -or -not (Test-Path "$Sdl\include\SDL.h") -or -not (Test-Path "$Sdl\lib\x64\SDL2.lib")) {
        Write-Output "BUILD FAILED: SDL2 not found.  Get it with: py -3.14 scripts\get_sdl_windows.py"
        Write-Output "Or build the Win32 GDI window, without gamepad support: scripts\build.ps1 -Gdi"
        exit 1
    }
}

New-Item -ItemType Directory -Force build\obj, work | Out-Null
$srcs = @("src\main.c", "src\recomp\cpu.c", "src\recomp\runtime16.c", "src\recomp\video.c", "src\recomp\audio.c", "src\recomp\enhancements.c", "src\recomp\file_dialog.c", "src\recomp\crash_report.c", "src\recomp\host_ui.c")
$srcs += Get-ChildItem "src\recomp\host\*.c" -ErrorAction SilentlyContinue | ForEach-Object { "src\recomp\host\" + $_.Name }
# All objects share build\obj, so two sources with one file name would overwrite each other.
$dup = $srcs | Split-Path -Leaf | Group-Object | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name }
if ($dup) { Write-Output "BUILD FAILED: duplicate source file names: $($dup -join ', ')"; exit 1 }
# Relative paths keep the cl command within cmd.exe's 8191-character limit.
$gen = Get-ChildItem "src\recomp\gen\recomp_*.c" -ErrorAction SilentlyContinue | ForEach-Object { "src\recomp\gen\" + $_.Name }
if (-not $gen) { Write-Output "no generated sources in src\recomp\gen; run py -3.14 tools\lift_simearth.py"; exit 1 }
if (-not (Test-Path "src\recomp\gen\recomp_symbols.h") -or -not (Test-Path "src\recomp\gen\recomp_symbols.c")) {
    Write-Output "no generated symbol metadata (src\recomp\gen\recomp_symbols.h/.c); run py -3.14 tools\lift_simearth.py"
    exit 1
}
$srcs += $gen
$opt = if ($Release) { "/O2" } else { "/Od" }
$opts = "/nologo /std:c11 /DRECOMP_MEM_HOOK /DRECOMP_TRACE /DRECOMP_IRQ $opt /W0 /wd4244 /wd4267 /wd4101 /wd4102 /wd4018 /wd4013 /wd4146 /wd4996 /I src /I src\recomp /I src\recomp\gen"
$sdlLib = ""
if (-not $Gdi) {
    $opts += " /DSIMEARTH_USE_SDL2 /DSDL_MAIN_HANDLED /I `"$Sdl\include`""
    $sdlLib = " `"$Sdl\lib\x64\SDL2.lib`""
}
$rc = "rc /nologo /I src\recomp /fo build\obj\lovelock.res src\recomp\host\lovelock.rc"
$cl = "cl $opts " + ($srcs -join " ") + " build\obj\lovelock.res /Fe:build\Lovelock.exe /Fo:build\obj\ /MP /link user32.lib gdi32.lib winmm.lib comdlg32.lib shell32.lib$sdlLib"
Remove-Item build\Lovelock.exe -Force -ErrorAction SilentlyContinue
if (Test-Path build\Lovelock.exe) {
    Write-Output "BUILD FAILED: build\Lovelock.exe is locked"
    exit 1
}
New-Item -ItemType File -Force build\build.log | Out-Null
cmd /c "`"$vcvars`" >nul 2>&1 && $rc && $cl" *> build\build.log
$ok = ($LASTEXITCODE -eq 0) -and (Test-Path build\Lovelock.exe)
if (-not $ok) {
    Write-Output "BUILD FAILED"
    (Get-Content build\build.log -Raw) -replace "`0","" -split "`r?`n" |
        Select-String -Pattern "error|fatal" | Select-Object -First 30
    exit 1
}
if (-not $Gdi) { Copy-Item "$Sdl\lib\x64\SDL2.dll" build -Force }
Write-Output "built build\Lovelock.exe ($(if ($Gdi) { 'Win32 GDI' } else { 'SDL2' }) window)"
