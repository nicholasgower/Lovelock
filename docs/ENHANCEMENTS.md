# Opt-in enhancement and hook layer (Phase 6.1)

`src/recomp/enhancements.c/.h` is a host-owned, **default-off** extension
layer for Lovelock.  It lets optional host features and external
contributions observe or wrap curated runtime boundaries and named guest
functions without forking the lifted game, editing generated C under
`src/recomp/gen/`, or changing the authentic default run.

**Default-off contract:** when no feature is selected and no hook is registered
(`enhancements_enabled() == 0`), every dispatch helper returns immediately
before logging, allocating, touching guest/audio state or creating files.  The
normal no-option run is behavior-identical to the previous runtime: same guest
execution, same snapshots/saves, no `[ENH]` output, and `RECOMP_ENTER` simply
returns 0 so the lifted body runs unchanged.  `tools/runtime_selftest.c` asserts
this inert path directly; `tools/enhancements_test.py` checks it on a scripted
headless boot.

## Enabling features

Feature lists are comma/semicolon/space separated names; case is ignored and
`_` is equivalent to `-`.  `none`, `off` and `0` mean no features.

| Source | Value | Precedence |
|--------|-------|------------|
| CLI | `--enhance guest-trace,mute-focus` or `--enhance=...` | highest |
| CLI | `--no-enhance` (disables everything) | highest |
| Environment | `SIMEARTH_ENHANCE=guest-trace,mute-focus` | next |
| Host prefs | `enhance = guest-trace,mute-focus` (see [QOL.md](QOL.md)) | next |
| Built-in | none / off | default |

Precedence is **CLI > existing environment > host prefs > default off**.
Invalid feature names or malformed specs fail with a clear message and exit
code 2 **before** runtime/guest/guest-file init (no boot banner).  Host prefs
remain separate from `SIMEARTH.CFG`; no game file is ever modified.  The F9
settings overlay (`docs/OVERLAY.md`) exposes `enhance` among all host options;
changing it persists to prefs and is restart-required (configured on the next
launch/confirmed Restart game).

Telemetry/logging:

- `SIMEARTH_ENHANCE_TRACE=1` (or `SIMEARTH_TRACE=1`) enables generic
  `[ENH] fire hook=<name> event=<event> seq=<n> hook_fires=<n>` lines for each
  callback invocation.  The default-off path emits none.
- Feature-specific lines (`[ENH] guest ...`, `[ENH] mute-focus ...`) are
  emitted whenever that feature is enabled.
- When the layer is active, the runtime report (normal exit, DOS terminate or
  watchdog) prints `[ENH] summary features=... hooks=... dispatches=...
  hook_fires=...` and an `[ENH] events ...` counter line.  With `guest-trace`
  enabled in a headless boot this includes DOS/BIOS/input/audio/timer/
  checkpoint/overlay/guest counters; the exit summary is part of the pass
  criteria in `tools/enhancements_test.py`.

## Built-in pilot features (off by default)

### `guest-trace`

Registers named guest-function entry hooks resolved through the generated
semantic symbol metadata (`recomp_symbols.h/.c`).  Each enabled entry logs:

```
[ENH] guest id=<catalog-id> name=<semantic-name> lifted=<fn_/ovl name> linear=<hex> module=<module> overlay=<idx> cs=<seg> sp=<off>
```

Default curated target set (curated `safe_hook` lifecycle/UI/audio entries in
`analysis/semantic_symbols.toml`; hot per-tick/per-key ISRs are intentionally
left opt-in for noise reasons):

`mz_entry`, `overlay_manager_init`, `crt_startup`, `config_file_parser`,
`copyprotect_answer_compare`, `ui_quit_command`, `audio_play_start`,
`audio_mode_init`, `audio_mode_reset`.

Set `SIMEARTH_ENHANCE_GUEST=id_or_lifted_name,...` (only read while
`guest-trace` is enabled) to replace that list with any curated function ids
or lifted names from the generated metadata (for example
`config_file_parser,fn_2A0EF`).  Unknown names fail boot with exit 2 and a
`SIMEARTH_ENHANCE_GUEST` error.  Only curated functions are hookable by name;
uncurated `fn_XXXXX` bodies are intentionally not in the metadata table.

### `mute-focus`

Mutes the host audio output while the interactive window is unfocused.  It has its
own mute source ([AUDIO.md](AUDIO.md#mute-sources)), so it never changes the user's
mute:

- On **focus lost** (Win32 `WM_KILLFOCUS`/`WM_ACTIVATE(WA_INACTIVE)`, SDL2
  `SDL_WINDOWEVENT_FOCUS_LOST`), sets `AUDIO_MUTE_FOCUS`.
- On **focus gained** (`WM_SETFOCUS`/`WM_ACTIVATE` active, SDL2
  `SDL_WINDOWEVENT_FOCUS_GAINED`), clears it.  A user who is muted stays muted,
  also when they changed Mute while the window was unfocused.
- Duplicate focus-lost events are inert; transitions log
  `[ENH] mute-focus focus=lost muted=1 saved=<0|1>` and
  `[ENH] mute-focus focus=gained muted=<0|1>`.  `saved` is the user's mute;
  `muted` is whether the output is still silent, for any reason.
- Only the host master gain boundary in `audio.c` is touched: guest PIT/PIT
  ISRs, synth state and PCM samples are unchanged apart from the intended mute.
  Headless behavior is verified deterministically in
  `tools/runtime_selftest.c` with audio stubs, and real Win32/SDL2 window
  focus switches are covered by `tools/host_options_test.py --window`; existing focus-loss
  input-release behavior in `src/main.c` is unchanged either way.

### `menu-es` (research prototype)

Shows the menu bar and the File and Options menus in Spanish.  It hooks
`ui_menu_bar_draw` and points 21 menu labels at translated strings before the
guest lays the menu out.  If the font or any English label is not what it
expects, it changes nothing and logs `[ENH] menu-es kept English (<reason>)`.
See [GUEST_TEXT.md](GUEST_TEXT.md#6-the-menu-es-prototype).

### `reference-audio`

Selects a more accurate AdLib/OPL2, Covox AY8930 and Tandy SN76489 synth when
audio starts.  It registers no hooks and changes no guest state.  Off, audio
output is byte-identical to earlier versions.  Measurements and remaining gaps
are in [AUDIO.md](AUDIO.md#6-measured-comparison-and-the-reference-audio-option).

No feature edits generated C.

### `audio.pcm` hooks (live mixed-PCM boundary)

External hooks registered for `ENH_EVENT_AUDIO_PCM` are wired into the live
mixed output path: `audio.c` exposes `audio_set_pcm_hook(fn, user)` and calls
the installed hook once per rendered block after the source gains,
speaker/OPL2/AY/Tandy mixing, host master gain/mute, the limiter and int16
conversion, in that order.
The block is always mono: the host makes stereo from it afterwards, by applying
balance ([AUDIO.md](AUDIO.md#7-mixer)).  `EnhAudioEvent.pcm` points to the writable `int16_t` block (valid only
during the callback); the callback may observe or process it in place.  The
enhancement layer installs its bridge only while at least one
`ENH_EVENT_AUDIO_PCM` hook is registered and clears it otherwise, so
default-off runs never register a callback and output stays byte-identical.
Hooks run on the audio thread with `cpu == NULL` (`enhancements_dispatch_audio_pcm_buffer`),
must be real-time safe and must not touch guest/CPU state; shared counters
use atomic increments.  The active hook pointer is swapped atomically between
static slots; recursive filling from a callback skips the hook, and changing
the hook during a callback returns `-1`.  Register `audio.pcm` hooks before
audio starts (or when no audio callback is executing).  `audio.c` remains
standalone-linkable for `tools/audio_test.py`, which tests the low-level hook
directly; `tools/runtime_selftest.c` verifies the enhancement bridge sync,
writable buffer mutation, `cpu == NULL` and legacy `pcm == NULL` helper.

## API and hook points

Include `recomp/enhancements.h`.  The public surface lives in
`src/recomp/enhancements.h` and is implemented in
`src/recomp/enhancements.c`; all host build inputs compile it:

- `CMakeLists.txt` `RUNTIME_SOURCES`
- `scripts/build.ps1` `$srcs`
- `tools/run_runtime_selftest.py` (gcc and MSVC game-free builds)

Generated metadata stays gitignored under `src/recomp/gen/` and is regenerated
with `py -3.14 tools/lift_simearth.py`; the layer only reads its stable public
lookup API (`recomp_symbol_lookup_id`, `g_recomp_symbols`,
`recomp_symbol_module_name`) and constants.  The only runtime hook-macro change
is in `src/recomp/cpu.h`: `RECOMP_ENTER(name)` now expands to
`do { if (recomp_enter(name)) return; } while (0)` (under `RECOMP_TRACE`,
which all official builds define), allowing a named guest-function override to
skip the generated body after `recomp_enter` returns nonzero.  Generated C is
never hand-edited.

### `EnhEventKind` and typed payloads

`EnhEvent` carries `kind`, canonical `event_name`, a 1-based dispatch
`sequence`, and a typed union member `u`:

| Kind | Event name | Payload | Host boundary (`src/recomp/...`) |
|------|------------|---------|-----------------------------------|
| `ENH_EVENT_DOS_INT21` | `dos.int21` | `EnhDosEvent` (phase, AH, regs) | `dos_int21_impl` enter/exit |
| `ENH_EVENT_DOS_FILE` | `dos.file` | `EnhDosEvent` (file_op, path, handle, count, result, ok, mode) | create/open/close/read/write/delete/seek/chdir/find in `dos_int21_impl` |
| `ENH_EVENT_BIOS_INT10` | `bios.int10` | `EnhVideoEvent` (phase, AH/AL, regs) | `bios_int10_impl` enter/exit |
| `ENH_EVENT_VIDEO_MODE` | `video.mode` | `EnhVideoEvent` (old_mode, new_mode, planar) | `bios_int10_impl` AH=00 |
| `ENH_EVENT_VIDEO_PRESENT` | `video.present` | `EnhVideoEvent` (width, height, frame) | `sdl_present` / Win32 `ui_present` |
| `ENH_EVENT_BIOS_INT16` | `bios.int16` | `EnhInputEvent` (phase, AX..DX) | `bios_int16_impl` enter/exit |
| `ENH_EVENT_INPUT_KEYBOARD` | `input.keyboard` | `EnhInputEvent` (scan, ascii, make, source, vector) | `keyboard_deliver_event` before INT 09h IRQ |
| `ENH_EVENT_INPUT_MOUSE` | `input.mouse` | `EnhInputEvent` (event_mask, buttons, x/y, handler seg/off) | `mouse_poll_callbacks` before callback dispatch |
| `ENH_EVENT_INPUT_INT33` | `input.int33` | `EnhInputEvent` (phase, AX..DX) | `mouse_int33_impl` enter/exit |
| `ENH_EVENT_INPUT_FOCUS` | `input.focus` | `EnhInputEvent` (focused 0/1) | `ui_focus_changed` (Win32/SDL2 focus messages) |
| `ENH_EVENT_AUDIO_INIT` | `audio.init` | `EnhAudioEvent` | `main` after `audio_init` |
| `ENH_EVENT_AUDIO_PORT` | `audio.port` | `EnhAudioEvent` (port, value, speaker_on/freq, is_output, handled) | sound-card port handlers + speaker gate (`speaker_refresh`) |
| `ENH_EVENT_AUDIO_PCM` | `audio.pcm` | `EnhAudioEvent` (samples, muted, gain, writable `pcm` buffer or NULL) | `audio_fill` final mixed PCM boundary via `audio_set_pcm_hook` bridge (hook runs on audio thread, `cpu == NULL`); legacy `enhancements_dispatch_audio_pcm` helper has `pcm == NULL` |
| `ENH_EVENT_TIMER_TICK` | `timer.tick` | `EnhTimerEvent` (tick, host_ms) | `timer_irq_poll` per guest INT 08h tick |
| `ENH_EVENT_STATE_CHECKPOINT` | `state.checkpoint` | `EnhTimerEvent` (checkpoint name, host_ms) | `enhancements_checkpoint` (`boot`/`exit` + public API) |
| `ENH_EVENT_GUEST_FUNCTION` | `guest.function` | `EnhGuestEvent` (metadata pointer/id/name/lifted/linear/module/overlay/cs/sp) | `recomp_enter`/`RECOMP_ENTER` |
| `ENH_EVENT_OVERLAY_LOAD` | `overlay.load` | `EnhOverlayEvent` (index, name, segment, base_linear, code_len) | `overlay_load` after activation |

`EnhEvent` also has `u.dos.phase`, `u.video.phase`, `u.input.phase` for the
enter/exit pairs (`ENH_PHASE_ENTER`/`ENH_PHASE_EXIT`).  Payload string pointers
(path, checkpoint, source, overlay name) are valid only during the callback.
Event payloads are plain C structs; hooks may inspect them and may mutate
`CPU`/guest memory through the `CPU *` argument at safe boundaries (see
[GUEST_ABI.md](GUEST_ABI.md)); host queues/state must not be raced or mutated
from another thread.

### Registration and return values

```c
#include "recomp/enhancements.h"

static int on_file(void *user, CPU *cpu, const EnhEvent *ev)
{
    (void)user; (void)cpu;
    if (ev->kind == ENH_EVENT_DOS_FILE && ev->u.dos.ok)
        /* observe ev->u.dos.file_op / path / result */;
    return ENH_HOOK_CONTINUE;
}

EnhanceHookDesc h = {
    .name = "my-ext:file-observer",
    .kind = ENH_EVENT_DOS_FILE,
    .symbol = NULL,          /* must be set for ENH_EVENT_GUEST_FUNCTION */
    .fn = on_file,
    .user = NULL,
    .priority = 0,           /* lower runs first; ties keep registration order */
};
if (enhancements_register(&h) != 0)
    fprintf(stderr, "hook error: %s\n", enhancements_last_error());
```

- `enhancements_register` validates the hook name (unique, bounded), kind,
  callback and priority; any active hook makes `enhancements_enabled()` true.
  `enhancements_unregister(name)` removes a hook.
- For `ENH_EVENT_GUEST_FUNCTION`, `desc.symbol` must name a catalog id or
  lifted name that resolves to a generated-metadata function entry; data
  symbols or unknown names fail with an error.  For other kinds `symbol` must
  be `NULL`.
- Callbacks return `ENH_HOOK_CONTINUE` (0) normally.  Returning
  `ENH_HOOK_SKIP_DEFAULT` (1) requests an override.  For
  `ENH_EVENT_GUEST_FUNCTION` this is honored: `recomp_enter` returns 1,
  `RECOMP_ENTER` returns from the generated body before it executes, and the
  callback is responsible for setting return registers/memory **and for
  popping the return address** (`cpu->sp += 4` for a far function, `+= 2` for a
  near one), because the skipped body would have done that.  Leave arguments
  for the caller.  See [ADDING_FEATURES.md](ADDING_FEATURES.md) section 4.5.  At host
  boundaries the return value is currently advisory (observe/mutate through
  `cpu` or the event fields); future boundaries may honor skip explicitly.
- Callbacks must not register/unregister hooks re-entrantly during dispatch.
- Direct host extensions can register hooks independently of CLI features;
  `enhancements_configure(spec)` / `enhancements_enable_feature(name)` reset or
  enable the built-in features and remove their owned hooks.  Use
  `enhancements_reset()` in selftests to return to the completely inert state.

### Configuration, validation and telemetry API

| Function | Purpose |
|----------|---------|
| `enhancements_check_spec(spec)` | validate a feature list without mutating state (`-1` + `enhancements_last_error()` on error; empty/`none`/`off`/`0` valid) |
| `enhancements_configure(spec)` | reset and enable exactly the listed features; logs `[ENH] enabled features=...` when active |
| `enhancements_enable_feature(name)` / `enhancements_feature_enabled(name)` | enable/query one normalized feature name |
| `enhancements_reset()` | disable features, remove all hooks, clear counters/error/trace cache |
| `enhancements_enabled()` / `enhancements_last_error()` | active state / last validation error |
| `enhancements_set_trace(on)` / `enhancements_trace_enabled()` | override or query generic hook-fire telemetry (`on=-1` restores `SIMEARTH_ENHANCE_TRACE`/`SIMEARTH_TRACE` auto) |
| `enhancements_symbol_for_lifted(name)` | generated-metadata lookup by lifted function name |
| `enhancements_hook_fires(name)`, `enhancements_event_fires(kind)`, `enhancements_total_dispatches()`, `enhancements_total_hook_fires()`, `enhancements_hook_count()` | test/telemetry counters |
| `enhancements_dispatch(cpu, &event)` | generic typed dispatch for custom/state events |
| `enhancements_dispatch_audio_pcm_buffer(cpu, pcm, samples, muted, gain)` | live `audio.pcm` dispatch with writable PCM block (also used by the audio bridge); legacy `enhancements_dispatch_audio_pcm()` dispatches `pcm == NULL` |
| `enhancements_dispatch_*` / `enhancements_checkpoint` | typed helpers used by `runtime16.c`/`main.c` (all no-ops while inactive) |
| `enhancements_report(cpu)` | emit the active summary line from `runtime_report` |

## Adding a feature or hook

This section covers the enhancement layer only.  For the full guide, including
menu, input, dialog and host-option features, see
[ADDING_FEATURES.md](ADDING_FEATURES.md).

1. Pick the smallest existing event kind/boundary in the table above that
   observes the needed state; prefer DOS/BIOS/video/input/audio/port/guest
   boundaries over internal helpers or generated code.
2. Register a named hook during startup/feature enable and keep it inert until
   explicitly enabled.  Do not add logging, files, save changes or guest memory
   changes to the default-off path.
3. If a new event kind is required, add it to `enhancements.h/.c` with a typed
   payload struct, dispatch helper and a wiring call at the host boundary; keep
   the helper early-returning on `!g_enh_active` (or `enhancements_enabled()`).
4. For named guest functions use a catalog id/lifted name that exists in
   `analysis/semantic_symbols.toml`; no generated C edits are needed.  If a
   brand-new symbol is needed, add it to the curated catalog and regenerate via
   `tools/lift_simearth.py` (metadata stays gitignored).
5. Add off/on tests: game-free unit checks in `tools/runtime_selftest.c` and,
   when the feature crosses CLI/prefs/boot behavior, a headless scripted case
   in `tools/enhancements_test.py`.  Keep default-off output/saves identical.

## Verification and limitations

Commands:

```powershell
py -3.14 tools\run_runtime_selftest.py                 # game-free, gcc/msvc
py -3.14 tools\run_runtime_selftest.py --compiler msvc
py -3.14 tools\enhancements_test.py                    # CLI/prefs/env + scripted off/on boot
py -3.14 tools\host_options_test.py                    # existing QOL CLI/prefs unchanged
py -3.14 tools\host_options_test.py --window           # + real-window keymap/mute-focus/guest-trace checks
py -3.14 tools\smoke_test.py                           # default off smoke (no [ENH])
$env:SIMEARTH_ENHANCE='guest-trace'; $env:SIMEARTH_ENHANCE_TRACE='1'
py -3.14 tools\smoke_test.py                           # enabled smoke + [ENH] lines
py -3.14 tools\check_symbols.py --selftest
```

Coverage in this branch: `tools/runtime_selftest.c` adds 127 layer checks
covering default-off inertness, spec parsing, every event-kind
registration/typed payload, real DOS/BIOS/input/audio/timer boundaries,
generated-metadata guest observation, `RECOMP_ENTER` body override, mute-focus
state preservation, guest-trace custom symbol lists, dynamic stack INT thunk handling, and `audio.pcm` live bridge sync/writable buffer mutation/legacy NULL payload.  The current suite total is in [STATUS.md](STATUS.md).
`tools/enhancements_test.py` covers 18 cases: help/CLI/prefs/env validation
before boot, default-off boot with no `[ENH]` plus valid 640x350 snapshot,
`guest-trace` enabled via env with named entries and `[ENH] fire` lines,
`mute-focus` clean headless enable, CLI > env > prefs precedence,
`--no-enhance`, custom `SIMEARTH_ENHANCE_GUEST` selection and invalid custom
symbol rejection.  Real-window checks in `tools/host_options_test.py
--window` (both MSVC Win32 GDI and MSYS2 gcc/Ninja SDL2 builds) cover:
`--enhance mute-focus` with a real OS focus switch to a temporary Tk window and
back, tracing exactly one `focus=lost muted=1 saved=0` and
`focus=gained muted=0` per switch when unmuted, and `saved=1` /
`focus=gained muted=1` with `--mute` (prior user mute preserved); duplicate
Win32 `WM_KILLFOCUS`/`WM_ACTIVATE` events are deduplicated to one trace line.
They also cover `--enhance guest-trace` with `SIMEARTH_ENHANCE_TRACE=1` in a
real window (named boot entries, `[ENH] fire` telemetry, real OS Enter
make/break `[IRQ09]`, summary and event counters on clean `WM_CLOSE` exit 0),
while the default window run emits no `[ENH]` lines.  All tests are game-free
where possible; only the scripted boot/window cases require the user-supplied
game files.  The MSYS2 gcc + CMake/Ninja SDL2 build also compiles
`enhancements.c` and passes default smoke, enhanced smoke and the 18-case
`enhancements_test.py`.

Linux/WSLg follow-up (`tools/linux_window_smoke.py`, `host` 23 checks and `qol`
7 checks, all 8 scenarios passing on WSL2 Ubuntu 24.04 SDL2): `host` validates
CLI > env > prefs enhancement selection (prefs `enhance = guest-trace`, env
`SIMEARTH_ENHANCE=mute-focus`, CLI `--enhance guest-trace,mute-focus`,
`--no-enhance` override, invalid prefs/CLI rejected before boot) headlessly;
`qol` drives real X11 windows for `--enhance mute-focus` (synthetic X
`FocusIn`/`FocusOut` because rootless WSLg Xwayland has no OS focus/WM;
exactly one `focus=lost muted=1 saved=0`/`focus=gained muted=0` pair unmuted,
`saved=1`/`gained muted=1` with prior `--mute`, `[ENH] summary
features=mute-focus`, no guest hooks) and `--enhance guest-trace` (enabled,
named `mz_entry`/`overlay_manager_init` guest entries, `[ENH] fire
hook=guest-trace:mz_entry`, real X11 `XSendEvent` Enter `[IRQ09]`, summary and
`[ENH] events` counters on clean `WM_DELETE_WINDOW` exit 0).  Default-off
Linux `qol`/`flow` runs emit no `[ENH]` lines.  Fullscreen/F11 is not
validated on WSLg X11 (rootless Xwayland drops the X connection on SDL desktop
fullscreen), and physical Linux/macOS rendering remains unverified; see
`docs/TESTING.md`.

Intentional limits:

- Guest-function hooks are emitted at **entry** only (no automatic exit event)
  because no generated wrappers are emitted; a contributor needing exit
  observation can wrap at the host boundary or add an explicit hook wrapper in
  the lift driver later.  Overrides skip the whole void lifted body.
- Only cataloged generated-metadata functions can be hooked by name.  This is
  deliberate: no blanket naming of uncurated `fn_XXXXX` addresses.
- Host-boundary override/skip is only honored for guest function bodies today;
  other hooks observe/mutate CPU state before/after default behavior as
  documented above.  DOS/BIOS/file hooks run on the main thread; `audio.pcm`
  hooks run on the audio thread with `cpu == NULL` and a writable PCM buffer
  (must be real-time safe; no guest access).  Hooks are registered at startup;
  the hook table is not locked against concurrent registration while another
  thread dispatches (the active PCM hook pointer itself is atomic and
  reentrancy-guarded).  `audio.c` stays standalone-linkable for
  `tools/audio_test.py` via the low-level `audio_set_pcm_hook` API.
- `RECOMP_ENTER` hook dispatch requires `RECOMP_TRACE`, which all official
  builds define; a non-trace build keeps `RECOMP_ENTER` as a no-op and cannot
  use guest function hooks.
- No save-format or serialized-state changes are made by this layer; save
  files remain byte-identical when enhancements are off.
