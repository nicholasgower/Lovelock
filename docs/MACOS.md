# macOS builds

Lovelock builds on a Mac as `Lovelock.app`, with SDL2 for the window, keyboard,
mouse and sound, and the normal macOS panels for saving and loading planets.
You build it yourself; there is no macOS download.

**The game itself has not been run on a Mac yet.**  No Mac with the game files
was available, so if you have one, please run [the checks below](#check-your-build)
and post the results on
[issue #71](https://github.com/nicholasgower/Lovelock/issues/71).

| Part | State |
|---|---|
| Host sources, `Lovelock.app`, icon | Compiled and linked on Apple Silicon in CI, with a stand-in for the game code |
| Game-free selftests | Pass on Apple Silicon in CI |
| Save and open panels | Opened and answered by a test program in CI, outside the game |
| Lifted game code on macOS | Not compiled with Apple Clang, never run |
| Game window, keyboard, mouse, fullscreen, sound | Never tried |
| Intel Macs | Never built |

## Build

You need a macOS version that Homebrew supports and your own SimEarth DOS files.

```sh
xcode-select --install                       # compiler, if not installed yet
brew install cmake ninja sdl2 python         # https://brew.sh
git clone https://github.com/nicholasgower/Lovelock.git
git clone https://github.com/sp00nznet/pcrecomp.git
cd Lovelock

python3 -m venv .venv && . .venv/bin/activate
python3 -m pip install capstone unicorn
export PCRECOMP_HOME="$PWD/../pcrecomp"
export SIMEARTH_DIR="$HOME/Games/SimEarth"   # your game files

python3 tools/lift_simearth.py
cmake --preset macos
cmake --build --preset macos
```

The result is `build/macos/Lovelock.app`.  It contains code made from your copy
of the game, so do not share it.  It also uses Homebrew's SDL2, so it only works
on a Mac that has SDL2 installed in the same place.

For a program without a window, sound or panels, for testing only:

```sh
cmake -S . -B build/macos-headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIMEARTH_USE_SDL2=OFF
cmake --build build/macos-headless
```

## Run

From a terminal:

```sh
build/macos/Lovelock.app/Contents/MacOS/Lovelock --game-dir "$SIMEARTH_DIR"
```

To start it from Finder, first set the game folder in
`~/.config/lovelock/host.ini`.  The first start creates that file; until the
folder is set, the game stops with an error.

```ini
game_dir = /Users/you/Games/SimEarth
```

| Started from | Saves, screenshots and logs go to |
|---|---|
| A terminal | The current folder; Lovelock asks for another if it is the game folder |
| Finder | `~/Library/Application Support/Lovelock` |

Planets saved through the macOS panel go wherever you choose, except the game
folder.  macOS may ask for permission if the game files are in Documents,
Desktop or Downloads.

## Check your build

```sh
APP=build/macos/Lovelock.app
EXE=$APP/Contents/MacOS/Lovelock

# No window: the app bundle, then the game itself
python3 tools/macos_app_test.py
python3 tools/smoke_test.py --exe "$EXE" --game-dir "$SIMEARTH_DIR"
python3 tools/playtest.py --exe "$EXE" --game-dir "$SIMEARTH_DIR" --only title_main_help,view_icons
```

`smoke_test.py` must end with `SMOKE OK`.  Then try it by hand:

1. Start the app from a terminal.  The title screen moves and you hear music.
2. Open menus with the mouse, and start a new planet.
3. File -> Save Planet shows a macOS save panel.  Cancel returns to the game;
   saving creates a 40,987-byte `.pla` file.
4. Save over the same file.  macOS asks before replacing it.
5. File -> Load Planet shows an open panel and loads that file.  Text typed in
   a panel must not reach the game.
6. Fullscreen works with Option+Return and F11 (Fn+F11 on most keyboards; macOS
   may use F11 for Show Desktop).  Resize the window too.
7. Press F9, change a setting that needs a restart, and choose **Restart game**.
8. Quit with File -> Quit, and again with Command+Q.
9. Start it from Finder and save a planet.

Include your macOS version, Mac model and `work/smoke.log` in the report.  The
log has the path of your game folder in it.

## Differences from Windows and Linux

- Ctrl+F12 cannot copy a screenshot, because SDL2 only copies text.  F12 and
  Shift+F12 (show in Finder) are there.
- Copy and paste in the settings overlay use Control, not Command.
- The open panel lists every file, not only `.pla`.
- Over SSH there is no desktop, so the game's own file window is used.
- The app is not signed or notarized, does not include SDL2, and has no setup
  program or RecompLauncher support.

## How it is built

`CMakeLists.txt` makes the app when it finds SDL2 on macOS.  It then defines
`LOVELOCK_MAC_APP` and adds `src/recomp/host/mac_app.m`, which has the panels
and the Finder start folder.  The panels plug into the same provider as the
Windows and Linux dialogs ([QOL.md](QOL.md)), so the game code is the same on
every system.

The CI job `macos` (`main` and manual runs, not pull requests) runs `tools/macos_app_test.py --stub --modal` and the
game-free selftests.  GitHub's runners never receive game files or lifted code.
