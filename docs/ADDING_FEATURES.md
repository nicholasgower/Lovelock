# Adding a feature

Start here when you want Lovelock to do something new.  This guide tells you
which layer to use, which files to edit, which shipped feature to copy and
which tests to add.  The reference docs it links to hold the details.

## 1. Find your starting point

| I want to... | Recipe | Copy from |
|---|---|---|
| Add a setting (CLI, env, prefs, F9 overlay) | [4.1](#41-host-option) | `save_backups` (live), `substitute_resources` (restart) |
| Add a keyboard shortcut | [4.9](#49-host-shortcut) | `g_ui_actions` in `src/main.c` |
| Add or change a menu item | [4.2](#42-menu-item-or-command) | Uncapped / Ultra Fast |
| React to mouse or keyboard input | [4.3](#43-mouse-or-keyboard-behavior) | Mouse wheel (`host/guest_wheel.c`) |
| Replace a guest dialog | [4.4](#44-replacing-a-guest-dialog) | Native save/load dialogs |
| Change what a guest function does | [4.5](#45-overriding-a-guest-function) | `stack_safe_fe6e_enter` |
| Run guest code from the host | [4.6](#46-calling-a-guest-function) | `call_guest` in `host/guest_wheel.c` |
| Add an optional, off-by-default behavior | [4.7](#47-opt-in-enhancement) | `mute-focus` |
| Change the F9 overlay itself | [OVERLAY.md](OVERLAY.md) | `src/recomp/host_ui.c` |
| Add an overlay page or HUD | [OVERLAY.md](OVERLAY.md#building-an-overlay-page) | `src/recomp/host_ui.c` on `src/recomp/host/` |
| Make a page or message readable aloud | [SPEECH.md](SPEECH.md#new-pages) | `hw_say()` in `src/recomp/host/page_dashboard.c` |
| Add text to a page, or translate it | [LOCALIZATION.md](LOCALIZATION.md#adding-text-to-lovelock) | `host_text()` in any `src/recomp/host/page_*.c` |
| Change audio output | [AUDIO.md](AUDIO.md), or an `audio.pcm` hook ([4.7](#47-opt-in-enhancement)) | `audio_set_pcm_hook` users |
| Change scaling, aspect or a screen filter | [VIDEO.md](VIDEO.md) section 6 | `src/recomp/host/host_present.c` |
| Change video or a display mode | [VIDEO.md](VIDEO.md) | `src/recomp/video.c` |
| Read guest state consistently, between steps | `runtime_set_main_loop_hook()` in `runtime16.h` | `src/recomp/host/page_dashboard.c`, `page_mapview.c` |
| Know when the game tells the player something | [EVENT_LOG.md](EVENT_LOG.md#for-other-features) | `ui_events_poll` in `src/main.c` |
| Show help beside the running game, or remember what the player has seen | [GUIDE.md](GUIDE.md#for-other-features) | `src/recomp/host/guide_checklist.c` |
| Load a planet file by path, or list recent planets | [OPEN_FILES.md](OPEN_FILES.md#the-list) | `open_request_submit`, `recents.h` |
| Let players share something as a file | [EXTENSION_PACKS.md](EXTENSION_PACKS.md#adding-to-the-format) | `src/recomp/host/extension_packs.c` |
| Know whether an assist is on | [ASSISTS.md](ASSISTS.md#for-other-features) | `assist_active()` |
| Read or edit save files | [SAVE_FORMAT.md](SAVE_FORMAT.md) | `tools/save_format.py`, `src/recomp/host/pla_file.c` |
| Write a save, a copy of one, or a file the player names | [SAVE_FORMAT.md](SAVE_FORMAT.md#atomic-host-writes) | `src/recomp/host/save_paths.h`, `save_txn.h`, `save_backup.h`, `host_path.h` |
| List, copy, rename or remove save files | [SAVE_MANAGER.md](SAVE_MANAGER.md#code) | `src/recomp/host/save_catalog.h`, `save_files.h` |
| List or clean up autosaves and backups | [AUTOSAVE.md](AUTOSAVE.md#listing-autosaves-and-backups) | `src/recomp/host/save_archive.h`, `save_retention.h` |
| Notice a crash of an earlier run | [RECOVERY.md](RECOVERY.md#how-lovelock-knows) | `src/recomp/host/save_session.h` |
| Put saves into one file, or take them out | [SAVE_BUNDLES.md](SAVE_BUNDLES.md) | `src/recomp/host/save_bundle.h` |
| Change simulation rules | [SIMULATION.md](SIMULATION.md) section 6, then [4.5](#45-overriding-a-guest-function) | Rainfall example in [SIMULATION.md](SIMULATION.md#example-scale-rainfall) |

## 2. Pick the layer

Use the first one that can do the job:

1. **Host only** (`src/main.c`, `host_ui.c`, `audio.c`, `video.c`).  The feature
   does not change the game.  Examples: scaling, volume, F12.  A host option
   may set one documented guest variable, but anything that must intercept guest
   code belongs in layer 2 or 3.
2. **Enhancement layer** (`src/recomp/enhancements.c`).  The feature is optional,
   off by default, and fits an existing typed event.  Turning it on needs a
   restart; if it must switch live, make it a host option instead.  See
   [ENHANCEMENTS.md](ENHANCEMENTS.md).
3. **Direct hook in `recomp_enter`** (`src/recomp/runtime16.c`).  The feature is
   always available and must intercept a named guest function.  Uncapped speed,
   the native file dialogs and copy-protection auto-fill work this way.

Never edit `src/recomp/gen/`.  It is generated, gitignored and overwritten by
the next lift.

### What runs at a guest function entry

Every lifted function starts with `RECOMP_ENTER("fn_XXXXX")`, which calls
`recomp_enter_site()`.  In order, it:

1. records the guest stack pointer and, every 16 calls and always for hooked
   functions, services timer, mouse, keyboard and window polling;
2. runs the observe-only hooks (sticky menu clicks, copy-protection answers);
3. runs the hooks that may replace the body: `stack_safe_fe6e_enter`,
   `file_dialog_guest_enter`, then `ultra_guest_enter`;
4. runs the idle throttle and then any enhancement-layer guest hook.

A step 3 hook that returns 1 ends the sequence, so an enhancement hook on that
same function does not fire for that call.  This code runs on every guest
call, so compare the function name first and return quickly.  Add the name to
`g_hooked_fns` in `runtime16.c`, or steps 2 and 3 are skipped for that function;
`tools/check_hook_names.py` checks this.  A hook that only reads guest
memory can use `g_observed_fns` instead, which adds no polling and so leaves the
game's timing alone.  See [PERFORMANCE.md](PERFORMANCE.md)
for other rules about code that runs this often.

## 3. Find the guest function and state

1. Search [MODULES.md](MODULES.md) for the feature area, then
   `analysis/semantic_symbols.toml` for arguments, evidence and hook safety.
2. Check the topic docs: [MENU_SPEED.md](MENU_SPEED.md) for menus and speed,
   [GUEST_UI.md](GUEST_UI.md) for windows, objects, events and commands,
   [GUEST_ABI.md](GUEST_ABI.md) section 2A for planet state,
   [IRQ.md](IRQ.md) for input and timers.
3. If it is not documented, trace it:

   ```powershell
   # headless run with tracing on; output goes to work/debug/<name>/run
   py -3.14 tools\debug_run.py --name <name> --seconds 10 --memdump `
     --mouse "ms:x:y:buttons;..." --keys "ms:hex;..."
   ```

   The script clears inherited `SIMEARTH_*` variables; pass extra ones with
   `--env KEY=VALUE`.  `--memdump` writes the first 640 KB to `work/mem.bin`
   only if the game exits cleanly, so end the script with File -> Quit.  A run
   stopped by `--seconds` leaves just `work/dgroup.bin`.

   Then read the function in `src/recomp/gen/`.  Each generated line carries
   the original instruction as a comment.
4. Record what you learned in `analysis/semantic_symbols.toml` with evidence.
   Mark anything you did not verify as `medium` or `low` confidence.

Addresses: `linear = segment * 16 + offset`.  `fn_1ED68` is resident code at
linear `0x1ED68`.  `ovl24_2E937` is overlay 24 at linear `0x2E937`; overlays
share addresses, so always keep the overlay number.

## 4. Recipes

### 4.1 Host option

A setting is one row in `g_settings[]` in `src/recomp/host/host_settings.c`, plus
a callback if changing it must do something at once.

1. Add an id to `HostUiSettingId` in `host_settings.h`.  Its position decides the
   order in the overlay tab, in `--help` and in the generated prefs file.
2. Add the row.  Copy the closest one:

   | Like | Copy |
   |---|---|
   | On/off, applied live | `mute` |
   | On/off, read by the runtime from the environment | `save_backups` |
   | A choice of words | `screenshot_format` |
   | A number | `volume` |
   | Needs a restart | `substitute_resources` |
   | A file or folder | `keymap` |

3. For a live setting, write `int host_apply_<name>(const HostSettingValue *v,
   char *err, size_t errsz)` in `src/main.c`, name it in the row's `.apply`, and
   add it to `HOST_SETTING_APPLY_LIST` in `host_settings.h`.  Use `.validate` and
   `HOST_SETTING_VALIDATE_LIST` for a check that the type cannot express.
   Under `--safe-mode` a row uses its `.def`, whatever the prefs file and
   environment say, so most rows need nothing.  Set `.safe` if the default itself
   could make the game unusable, as `scale` does.  Add the `HOST_SET_SAFE_KEEP`
   flag only if the game cannot start without the user's value.
   Settings kept outside the table, such as a window position or a shortcut
   file, get none of this by themselves.  Their code must check
   `g_host_settings.safe_mode`: when it is set, use the built-in values, do not
   read the file, and do not write it unless the player saves a reset.  If a
   broken file of that kind can stop a normal start, a saved reset must also deal
   with it, or Restart game leads back to the same problem.
4. If `main()` needs the value at startup, read
   `val[HOST_UI_SET_<NAME>]` after `host_settings_export_env()`.
5. Optional: add it to the launcher in `recomplauncher.json`.

The row gives you the prefs key, command line option, environment variable,
precedence, error messages, `--help` text, prefs template line, overlay row with
its description, reset to default, and restart safety.  Restart safety means
that a variable exported with `HOST_SET_EXPORT` is put back before **Restart
game**, so the new process does not mistake it for one the user set.

`tools/host_tests/host_settings_test.c` checks every row for missing texts,
duplicate names, a default that parses, and a description that fits.  Then:

- Add the key, tab and restart class to `expect[]` in `tools/host_ui_test.c`.
- `tools/settings_golden_test.py` will fail on `help` and the generated prefs
  file, which is expected.  Check that only your lines differ, then run it with
  `--capture`.
- Test the effect itself in `tools/host_options_test.py` or a playtest.
- Describe the option in [QOL.md](QOL.md) and add its row to
  [OVERLAY.md](OVERLAY.md#settings).

### 4.2 Menu item or command

Read [MENU_SPEED.md](MENU_SPEED.md) first; it documents the menu tables.

1. Find the menu root through the far pointer at `DGROUP:A394`.  It lives on the
   guest heap, so never hardcode the address it points to.
2. Build a new item pointer table and strings, then point the root entry at it.
   `ultra_patch_menu()` uses `E000:0000..0059`; choose a different offset.
3. Commands are `((menu_index - 1) << 4) | item_index`, so inserting an item
   shifts every command below it.  Appending at the end shifts nothing, so prefer
   that.  If you must insert, translate shifted commands back to the originals at
   `fn_0BBB5` entry.
4. Handle the new command at `fn_0BBB5`, then rewrite the event to a command
   that does nothing.
5. Keep check marks right at `fn_0CDC8` and `fn_0C867`, which write them.

To run an existing command from host code instead, use `guest_command_submit()`;
see [GUEST_UI.md](GUEST_UI.md#running-a-menu-command-from-the-host).  To pause or
change the speed, use `guest_speed.h`
([MENU_SPEED.md](MENU_SPEED.md#speed-control-from-the-host)).

Tests: `menu_titles` and `speed_dates` in `tools/playtest.py` show how to check
row order and effect.  Moving rows also changes the click coordinates in
`playtest.py` and `conformance.py`.

### 4.3 Mouse or keyboard behavior

The mouse wheel shows the full path:

1. **Collect** in `src/main.c`: Win32 and SDL2 events and the scripted test
   input all feed one queue.
2. **Notify** the runtime with a cheap flag (`runtime_wheel_notify()`).
3. **Deliver** at a safe point.  `mouse_wheel_poll()` runs from the guest's
   INT 16h keyboard poll.  Do not start guest drawing from an arbitrary
   function entry, because the guest may be in the middle of its own drawing.
4. **Hit-test** against the guest's window stack so covered windows do not react.
   [GUEST_UI.md](GUEST_UI.md) lists the window IDs, object types and which windows
   have scrollbars.
5. **Act** by calling the guest's own function ([4.6](#46-calling-a-guest-function))
   or posting one of its menu commands.  `src/recomp/host/guest_wheel.c` does both.

Ignore input while the F9 overlay is open.  For a keyboard shortcut use
[4.9](#49-host-shortcut) instead.  Implement both the Win32 and SDL2 backends.

`g_window` in `src/main.c` holds whether the host window is focused and minimized.
React to a change in `ui_window_changed()`, which drops repeated reports.  Headless tests send all four with
`SIMEARTH_UI_SCRIPT` (`window:blur`, `focus`, `minimize`, `restore`).

To silence the game for a new reason, add an `AUDIO_MUTE_*` source to
`audio_mixer.h`; never change the user's mute ([AUDIO.md](AUDIO.md#mute-sources)).

Tests: `test_help_mousewheel` and `test_guest_wheel_*` in
`tools/runtime_selftest.c` build fake window memory and need no game files.
`help_wheel` and `wheel_windows` in `tools/playtest.py` test the real game and
match the `[HOST] ... wheel` trace text, so keep that text or update the tests.

### 4.4 Replacing a guest dialog

Copy `src/recomp/file_dialog.c`:

1. Intercept the function that shows the dialog (`ovl24_2E937`), not the menu
   command that led to it.
2. Read its arguments from the guest stack.
3. Show the host version through a provider that tests can replace.
4. Write the result where the guest expects it, within the guest buffer's size.
5. Return through a helper such as `fd_skip_retf()`, which sets `AX` and pops
   the return address.
6. If the host version is unavailable, return 0 so the original dialog runs.

Tests: `tools/file_dialog_test.py`.

### 4.5 Overriding a guest function

On entry to a lifted far function, before its body runs, the guest stack is:

| Address | Contents |
|---|---|
| `SS:SP` | return IP, normally the sentinel `0xFFFF` |
| `SS:SP+2` | caller's `CS` |
| `SS:SP+4` | first argument word (`[bp+6]` inside the body) |
| `SS:SP+6` | second argument word (`[bp+8]`) |

To replace the body:

1. Match the exact function name.  If only some callers should be affected, also
   check the return IP and `CS`.
2. Do the work, keeping `SI`, `DI`, `BP` and `DS` intact.
3. Set the result in `AX` or `DX:AX`.
4. **Pop the return address:** `cpu->sp += 4` for a far function (`retf`), or
   `+= 2` for a near one (`ret`).  Leave the arguments for the caller.
5. Return 1 from a direct hook, or `ENH_HOOK_SKIP_DEFAULT` from an enhancement.

Skipping step 4 leaves the stack off by a few bytes, and the crash appears
somewhere unrelated.  If the return IP is not `0xFFFF` or 0, it is a real
address to continue at; `fd_skip_retf()` handles both cases.

A near `call` preceded by `push cs` still targets a far function.  Check whether
the body ends in `retf` or `ret`.

To change only the inputs, edit the argument words and return 0.  More detail is
in [DEBUGGING.md](DEBUGGING.md) section 8.

### 4.6 Calling a guest function

`call_guest()` in `src/recomp/host/guest_wheel.c` is a complete example:

1. Save the whole `CPU` struct.
2. Set `DS` to DGROUP (`0x5169`) and clear the direction flag.
3. Push the arguments last to first, then the segment, then `0xFFFF`.
4. Call `recomp_dispatch()`, then `recomp_run_tail()`.
5. Restore the saved `CPU`.

For anything longer than a redraw, let `guest_command_submit_call()` do steps 1, 2
and 5 and pick the moment.  Otherwise do this only from a safe point ([4.3](#43-mouse-or-keyboard-behavior)), and
block nested polling while it runs, as `mouse_wheel_poll()` does.  For an
overlay function, make sure its overlay is loaded or go through its resident
thunk.

### 4.7 Opt-in enhancement

1. Choose an event from the table in [ENHANCEMENTS.md](ENHANCEMENTS.md).
2. Write the callback plus `feature_enable_*` and, if it holds state,
   `feature_disable_*` functions in `enhancements.c`.
3. Add a row to `g_features[]`.  CLI, env, prefs and overlay selection then work
   without further changes.  Also add its name to the `enhance` row's help texts in
   `src/recomp/host/host_settings.c`.
4. For guest functions, name a function in `analysis/semantic_symbols.toml`.
   Uncatalogued functions cannot be hooked by name.

With the feature off there must be no output, files or state changes.  Test both
states in `tools/runtime_selftest.c` and `tools/enhancements_test.py`.

### 4.8 Playtest scenario

1. Write `scenario_<name>(args, verbose)` in `tools/playtest.py`.  Build input
   with `click_events`, `drag_events`, `keys_script` and `snaps_script`;
   `new_world_flow_mouse()` gets you to a running planet.
2. Call `run_scenario()`, then `common_boot_checks()`, which catches dispatch
   misses, guest errors and unhandled services.
3. Assert on a `[HOST]` trace line and on pixels, so the test proves that the
   feature ran and that it changed the screen.
4. Register it in `SCENARIOS` and run it alone:

   ```powershell
   py -3.14 tools\playtest.py --only <name> --verbose
   ```

5. Playtests run on a [virtual clock](TESTING.md#virtual-clock), so long waits in
   a script are cheap; heavy simulation is not.  Add a scenario that takes more
   than about 10 s to `RELEASE_ONLY`.
6. Run `py -3.14 tools\check_docs.py`; it tells you to update the scenario count
   in the [STATUS.md](STATUS.md#current-numbers) numbers table.

### 4.9 Host shortcut

Register an action; do not test for keys in the window code.

```c
static void pause_press(void *user) { ... }

static const HostActionDef g_pause = {
    .id = "pause", .label = "Pause or resume", .def = "Pause",
    .press = pause_press,
};
host_action_register(&g_pause, err, sizeof err);
```

1. Pick a permanent `id`; it is what the player's shortcuts file stores.
2. Pick a default, or `""` for none.  It must not be another action's default or
   a key the game uses: `hotkey_lookup_table` (interrupt handler) and
   `menu_key_table` (event loop, F2 to F8 among them).  `host_actions_test` checks
   `g_ui_actions` against both.  Leave
   `.overrides_keymap` at 0, so that the new default does not take a key from a
   player's `--keymap`.
3. Add it to `g_ui_actions` in `src/main.c`, or register it after
   `ui_actions_init()`.
4. In `press` and `release` only set a request.  They run inside the input pump,
   possibly in the middle of guest code, so they must not call guest code, change
   guest memory or wait.  Act on the request at a safe point, as described in
   [4.3](#43-mouse-or-keyboard-behavior).
5. Set `.release` for something that lasts while the key is down.  It runs once for
   every press, also when the window loses focus or the overlay opens.  If the
   player holds both shortcuts of the action, `press` runs for the first key down and
   `release` for the last key up.
6. Describe it in the reference ([OVERLAY.md](OVERLAY.md#reference-page)).

Both backends, the Keyboard shortcuts page, conflict checks, profiles and the file
then work without further changes.  Actions do not run while the overlay is open,
except the one that closes it.  The API is `src/recomp/host/host_actions.h`.

Tests: `run_shortcut_cases` in `tools/host_ui_test.py` presses keys with
`press:F11` and checks the `[HOST] action id=` trace.  Add the default to the table in
[QOL.md](QOL.md#host-shortcuts).

## 5. New source files

Put a new host module in `src/recomp/host/`.  Every `.c` file there is built
automatically by CMake, `build.ps1` and the player build.  Its file name must not
match any other source file, because `build.ps1` puts all objects in one folder.

A new `.c` file anywhere else has to be added to every build:

- `CMakeLists.txt` (`RUNTIME_SOURCES`)
- `scripts/build.ps1` (`$srcs`)
- `src/setup/lovelock_setup.c` (the compile list used on players' machines)
- `tools/run_runtime_selftest.py`, if `runtime16.c` calls into it
- the `host-test-sources:` comment of any `tools/host_tests/*_test.c` that links it

Missing the third one breaks only release builds, so it is easy to overlook.

## 6. Before you open a pull request

- [ ] The default run is unchanged, unless changing it is the point.
- [ ] Nothing under `src/recomp/gen/` was edited, and no game files were added.
- [ ] Win32 and SDL2 both support the feature, or the gap is documented.
- [ ] A game-free test covers the logic, and a headless scenario covers the game.
- [ ] New guest facts are in the catalog or a topic doc, with evidence.
- [ ] `CHANGELOG.md` and the relevant topic doc are updated.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Release
py -3.14 tools\run_runtime_selftest.py
py -3.14 tools\smoke_test.py
py -3.14 tools\playtest.py --only <name> --verbose
py -3.14 tools\check_symbols.py
py -3.14 tools\check_docs.py
```

Agents must run headless tests only; see [TESTING.md](TESTING.md).
