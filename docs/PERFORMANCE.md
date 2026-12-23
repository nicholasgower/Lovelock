# CPU performance

Where the time goes, how to measure it, and what to avoid in hot code.

## Measuring

`tools/perf_bench.py` plays a scripted New Planet game headlessly.  It uses a
virtual clock, so every build does exactly the same guest work.  It reports the
CPU time that work took and compares the final guest memory and picture:

```powershell
py -3.14 tools\perf_bench.py --game-dir "<SimEarth dir>" `
  --exe old\Lovelock.exe --exe build\Lovelock.exe --check
```

- `--check` must pass for any change that is only meant to be faster.
- `--speed fast` measures normal play instead of Uncapped.
- `--enter-poll 16` measures the polling rate players get.  The default of 1
  polls on every guest call, which older builds also did, so interrupts land at
  the same points and the results can be compared.
- Both builds need the virtual clock.  To measure a commit from before it was
  added, apply the clock to that commit first.

| Variable | Effect |
|---|---|
| `SIMEARTH_VCLOCK_NS=<n>` | Replace wall time with `n` ns per guest call or loop poll, plus every host sleep |
| `SIMEARTH_VCLOCK_LOOP_NS=<n>` | Different cost for a loop poll, which stands for 8,192 loop iterations (default: same as a call).  Tests use 400,000, about its real cost; the results below do not use it |
| `SIMEARTH_VCLOCK_END_MS=<ms>` | Exit cleanly at that virtual time |
| `SIMEARTH_ENTER_POLL=<n>` | Guest calls between interrupt and input polls (default 16) |

## Results (2026-12-22)

CPU time for the same 40 virtual seconds, polling on every guest call in both
builds.  Every pair ended in identical guest state.  "Before" is `main` at
5a367f6, which had already stopped calling `getenv()` on every guest call (#105).

| Build | Speed | Before | After | |
|---|---|---|---|---|
| MSVC `/O2` | Uncapped | 17.3 s | 6.6 s | 2.6x |
| MSVC `/O2` | Fast | 2.8 s | 1.2 s | 2.4x |
| Zig `-O1` (what players build) | Uncapped | 9.9 s | 3.0 s | 3.3x |
| Zig `-O1` (what players build) | Fast | 2.5 s | 0.95 s | 2.6x |

Players also get the lower polling rate, which took the MSVC Uncapped run from
6.6 s to 4.0 s.  The PC was busy with other work during these runs, so compare
builds within a row rather than times across rows.  Uncapped still uses a whole
core on purpose, but completes more simulation steps with it.  The Wii U build
compiled with these changes before they were rebased; its speed has not been
measured.

What was slow:

| Cost | Fix |
|---|---|
| `getenv()` on every guest call, once the largest single cost | Read once (#105) |
| About 20 name comparisons per guest call to find hooks | Each call site remembers whether its function is hooked |
| Two nested function calls for every byte of guest memory | Plain RAM is tested and accessed inline |
| x86 flags built by a series of separate updates | One store, with a 256-entry table for SF, ZF and PF |
| Clock, mouse and keyboard polled on every guest call | Every 16 calls, and always at hooked functions |
| Window events requested on every poll | At most every 0.25 ms |
| Frames converted pixel by pixel, 3.7 ms at 640x350 | Eight pixels at a time, under 0.5 ms |

## Why there is no GPU renderer

The game draws with the CPU by writing to emulated EGA memory, and it reads that
memory back, for example to restore what was under a window or the pointer.
That code is part of the lifted program, so a Vulkan or GX2 backend could not
take it over.  It is also only about a tenth of the remaining CPU time.

A GPU backend could take over only the last step, turning the finished frame
into window pixels.  The SDL2 build, including Wii U, already scales and presents
that frame on the GPU.  Converting it on the CPU now costs about 3% of a core at
60 Hz on the test PC.

## Why simulation functions are not cached

After these changes the profile is flat: no guest function takes more than about
12%.  The busiest ones do not suit result caching:

- `fn_00BDE` (biome) and `fn_023CE` (life) read map cells that change every step
  and also update counters, so a cached result would skip those updates.  A
  cache would have to read the same cells to find its key.
- `fn_06EA1` is the random number generator.  Every call must advance it.

The next sizable gain is probably in the lifter: not computing flags that no
later instruction reads.  Flag helpers are still about a fifth of the time.

## Rules for hot code

`recomp_enter_site()`, `runtime_service_polls()` and `platform_ui_poll()` run
millions of times per second.

- No `getenv()`, allocation, formatting or string comparison there.  Cache
  configuration in a static.
- A new hook that compares a guest function name must add it to `g_hooked_fns` in
  `src/recomp/runtime16.c`, or to `g_observed_fns` if it only reads.  `tools/check_hook_names.py` checks this in CI.
- Do not force inlining in `cpu.h`.  With `__forceinline` on the memory helpers,
  MSVC was still compiling after nine minutes instead of finishing in about 30
  seconds, and players compile this code on their own machines.
