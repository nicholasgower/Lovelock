# ARM64 builds

Lovelock builds and runs on ARM64 Linux.  A whole game played there writes the
same save file and draws the same picture as on x64, byte for byte.  There is
no ARM64 download yet; you build it yourself.

| Target | State |
|---|---|
| Linux ARM64 | Builds with GCC or Zig.  Selftests pass on real hardware in CI; the full game passes headless tests under QEMU.  Window, sound and physical devices have not been tried. |
| Windows on ARM64, release package | The x64 package runs through Windows' own emulation, with the SDL2 window.  Not tried on such a PC. |
| Windows ARM64, native | Compiles and links with Zig (`aarch64-windows-gnu`), with the Win32 GDI window.  Never run. |
| macOS ARM64 | Host code and `Lovelock.app` build with Apple Clang, and selftests pass, in CI.  The full program has only been linked with Zig (`aarch64-macos`), headless, and never run.  See [MACOS.md](MACOS.md). |
| ARM64 release archives | Not built.  See [Packaging](#packaging). |

## Build on ARM64 Linux

Needs GCC or Clang, CMake 3.21+, Ninja, Python 3.10+, `pkg-config`,
`libsdl2-dev`, a pcrecomp checkout (`PCRECOMP_HOME`) and your SimEarth files.

```sh
python3 tools/lift_simearth.py --game-dir <SimEarth dir>
cmake --preset linux-arm64
cmake --build --preset linux-arm64
python3 tools/smoke_test.py --exe build/linux-arm64/Lovelock --game-dir <SimEarth dir>
```

## Cross build with Zig

This makes a static, headless program for testing.  It works from Windows or
Linux on x64 and needs [Zig 0.15.1](https://ziglang.org/download/).

```powershell
$env:ZIG = "C:\path\to\zig.exe"
cmake --preset linux-arm64-cross
cmake --build --preset linux-arm64-cross
```

The result embeds lifted game code, like every built Lovelock.  Do not upload
or share it.

## Tests

| Test | Needs | Shows |
|---|---|---|
| `tools/arch_fixture_test.py` | A C compiler | CPU flags, BCD, memory access, EGA/VGA rendering, PNG files and all four sound chips give the values recorded on x64 |
| CI job `arm64` | GitHub ARM64 runner | The fixture (also under UBSan), the other game-free selftests, and an SDL2 compile of every host source |
| `tools/arm64_emu_test.py` | Zig, QEMU, game files | Smoke test, playtests and two whole games on emulated ARM64, compared with x64 |

```powershell
py -3.14 tools\arm64_emu_test.py --zig <zig.exe> `
  --qemu <qemu-system-aarch64.exe> --game-dir "<SimEarth dir>"
```

It boots Alpine Linux in memory, with no window and no network, and takes a few
minutes.  The two games start on Mars; one is paused before saving, the other
runs for about 40 more seconds.  They use a test-only build with
`tools/virtual_clock.c`, where time depends on how much the game has done and
not on the wall clock.  Without it, two runs at different speeds simulate a
different number of steps and their saves differ.

QEMU cannot show everything:

- An x86 PC does not reorder memory the way ARM64 does, so threading mistakes
  can stay hidden.
- Emulation is slow.  Playtests with tight click timing can fail for that
  reason alone, so only `title_main_help` and `view_icons` run by default.

## What was checked in the code

| Risk | Result |
|---|---|
| Threads (**fixed**) | The sound event queue in `audio.c` relied on x86 keeping memory writes in order.  ARM64 could have played a register write before it arrived.  It now uses real fences; on x64 they cost nothing. |
| Floating point (**fixed**) | GCC and Clang join `a*b+c` into one instruction on ARM64, which rounds differently and changes sound samples.  CMake now passes `-ffp-contract=off`. |
| Crash reports (**fixed**) | Windows ARM64 would have been reported as x64. |
| Unaligned access | None.  Guest memory is read and written one byte at a time. |
| `char` is unsigned on ARM Linux | No code depends on its sign.  The lifted C does not use `char`. |
| Byte order | ARM64 is little-endian like x64.  The register unions in `cpu.h` need that, and already handle big-endian hosts. |
| 16-bit arithmetic | The lifted C uses fixed-width types, masks shift counts and checks for zero before dividing, so it does not need x86 shift or divide-fault behavior. |
| Size of `long` | 64-bit on ARM64 Linux, as on x64 Linux.  Not used for guest values. |

No pcrecomp lifter change was needed.

## Packaging

The release archives carry their own compiler, Python and SDL2, all for x64.
ARM64 archives still need:

1. pinned ARM64 Zig and Python downloads in `scripts/package_builder.py`, and
   the `aarch64` Zig libc headers in its keep list;
2. an `aarch64-linux-gnu` build of SDL2: `scripts/build_sdl_linux.py` is x64 only
   (not musl, see [RELEASE.md](RELEASE.md#linux-programs-glibc-and-sdl2));
3. a target chosen by CPU in `src/setup/lovelock_setup.c`, which always uses
   `x86_64-windows-gnu` or `x86_64-linux-gnu.2.17`, plus `-ffp-contract=off` there;
4. an ARM64 AppImage tool, and an ARM64 icon object for Windows;
5. a test on real ARM64 hardware with a window and sound.

For Windows with MSVC, `scripts/build.ps1` is x64 only and the MSVC ARM64
tools are an extra Visual Studio component that has not been tried.  SDL2's official
MSVC package has no ARM64 library: use CMake with `-DSIMEARTH_USE_SDL2=OFF` for the GDI
window, or build SDL2 for ARM64 yourself and name it with `CMAKE_PREFIX_PATH`.  For macOS,
see [MACOS.md](MACOS.md); code signing and a bundled SDL2 are still open.
