# Lovelock — module and feature map

Phase 6.1 module and feature map.  This maps the game's feature areas to the
curated function/data metadata in
[`analysis/semantic_symbols.toml`](../analysis/semantic_symbols.toml) and to
existing host hook points; the named hooks and pilot features are implemented
in `src/recomp/enhancements.c/.h` (see [ENHANCEMENTS.md](ENHANCEMENTS.md)).
This document itself does **not** change runtime behavior or generated code.

To add a feature, start with [ADDING_FEATURES.md](ADDING_FEATURES.md).

Related docs: [ANATOMY.md](ANATOMY.md) (memory layout, startup, overlay format,
interrupt/port surface), [LIFT.md](LIFT.md) (lift driver, dispatch misses,
computed-ret), [DEBUGGING.md](DEBUGGING.md) (dispatch-miss/stack-corruption
diagnostics), [IRQ.md](IRQ.md) (virtual IVT/BDA, INT 08h/09h, mouse, IRQ
frames), [AUDIO.md](AUDIO.md) (sound modes, probes, ISRs, synthesis),
[VIDEO.md](VIDEO.md) (display modes and video HAL), [TESTING.md](TESTING.md)
and [PLAYTEST.md](PLAYTEST.md) (verified flows and promoted seeds),
[DEBUGGING.md](DEBUGGING.md) (guest stack model, long-run crash diagnosis and
stack-safe override patterns), [CONFORMANCE.md](CONFORMANCE.md),
[STATUS.md](STATUS.md), [ROADMAP.md](ROADMAP.md) Phase 6.1.

Validate the catalog against a fresh lift with:

```powershell
py -3.14 tools/lift_simearth.py
py -3.14 tools/check_symbols.py
py -3.14 tools/check_symbols.py --selftest   # game-free positive/negative drift cases
py -3.14 tools/check_docs.py                 # docs drift checks (+ --selftest)
```

`analysis/semantic_symbols.toml` is hand-curated.  The older auto-generated
`analysis/symbols.toml` (analyzer address ranges only) is left untouched.
The lift driver validates the catalog against the lift and emits deterministic
generated metadata under `src/recomp/gen/` (gitignored):
`recomp_symbols.h` (stable `SIMEARTH_SYM_*` constants, module/symbol enums and
`RecompSymbol`/`RecompSymbolModule` declarations) and `recomp_symbols.c`
(module/symbol tables plus `recomp_symbol_lookup_linear`,
`recomp_symbol_lookup_seg_off`, `recomp_symbol_lookup_overlay`,
`recomp_symbol_lookup_id` and module helpers).  `recomp_all.h` includes the
header, build globs compile the source with the lifted chunks, and
`src/recomp/runtime16.c` uses the generated constants for the MZ entry, overlay
descriptor table/count and copy-protection caller/compare identities with no
behavior change.  `check_symbols.py` validates both catalog entries and the
emitted metadata/runtime references; `docs/GUEST_ABI.md` describes the runtime
use/ownership.

## 1. Legend

### Catalog entry fields

| Field | Meaning |
|-------|---------|
| `id` / `name` | Stable catalog id and human semantic name |
| `linear` | Guest linear address (`segment*16 + offset`), the key used by lifted dispatch (`fn_XXXXX`, `ovlNN_XXXXX`) |
| `segment`, `offset` | Guest `CS:IP` for code; `segment:offset` for data/IVT/BDA |
| `overlay` | `-1` resident; `0..28` `.OVL` descriptor index (`GR` 0–3, `GLOBE` 4–9, `MAP` 10–17/24–26/28, `SIM` 18–23/27) |
| `lifted_name` | Generated C symbol (prototype in `src/recomp/gen/recomp_all.h`) |
| `size` | Lifted entry extent (`end - start` from `analysis/lift_report.txt`) where recorded; shared tail blocks can overlap, so this is not exact instruction length. Overlay sizes are omitted because the lift driver does not emit per-overlay extents. |
| `calling_convention` | Original guest ABI (described below); every lifted C body has host signature `void fn(CPU *cpu)` |
| `hook_safety` | `safe_hook` / `observe_only` / `internal_helper` (see below) |
| `confidence` | `high` (documented and verified in generated code/image bytes), `medium` (documented role or generated-code inference, partial contract), `low` (entry/grouping only; purpose still open) |
| `evidence` | Docs, generated files, lift report and image-byte checks supporting the entry |

### Hook safety

- **`safe_hook`** — documented entry or stable boundary with a clear guest
  contract.  Safe to observe/wrap from the host (preserve guest registers,
  stack and flags); *mutating* state follows the guest ABI contract in
  [GUEST_ABI.md](GUEST_ABI.md) and opt-in enhancement gating.  Examples:
  MZ/CRT entry, config parser,
  copy-protection compare, timer/keyboard/mouse handlers, sound init/ISRs,
  display driver mode entries (marked `observe_only` where contract is thin),
  host DOS/BIOS/video/audio boundaries.
- **`observe_only`** — reachable function entry with a known role but a weak or
  undocumented argument/return contract (often promoted dispatch misses or
  display driver companions).  Observe/log only; do not change behavior.
- **`internal_helper`** — internal CRT/DOS/library helper, overlay-manager
  continuation, switch/tail arm or tiny hardware wrapper.  Do not hook
  independently; observe at its public caller/boundary instead.

### Calling conventions (guest ABI summary)

- **Far MS C functions (`retf`)** — the dominant convention.  Arguments are on
  the guest stack, caller-cleaned (`add sp, N` after call), and normally
  addressed via `[bp+6]`, `[bp+8]`, ... after `push bp; mov bp, sp`.  Return
  values are in `AX`/`DX:AX`/`AL`; `DX:AX` far pointers are returned by
  `fn_26212` and similar.  The host C wrapper is always
  `void fn(CPU *cpu)`.
- **Near helpers (`ret` or pushed `0xFFFF` sentinel)** — same-segment CRT or
  library helpers; arguments still on stack.  Some special cases:
  `fn_2474E` pops its own far return into `DS:B654/B656` and far-jumps back;
  `fn_29976` uses `push continuation; ...; ret` into `fn_299AD`.
- **Interrupt handlers (`iret` / chain)** — installed in the virtual IVT
  (`0000:0000..03FF`).  Hardware IRQs are dispatched with a real guest frame
  (`FLAGS`, `CS`, `0xFFFF` sentinel IP) by `irq_invoke`; handlers either `iret`
  or far-jump/call the saved previous vector.  Software `INT nn` goes through
  `int_handler`; guest-installed vectors are dispatched to lifted code.
- **Overlay entries / thunks** — resident 10-byte thunks
  (`0x2AA14..0x2AD16`, 78 entries) call `overlay_load(cpu, idx)` then the
  overlay target.  Overlay dispatch is keyed by `(overlay_index, linear)`
  because several `.OVL` sections share base segments; the same linear address
  can appear in multiple overlays (e.g. MAP.OVL per-mode drivers).
- **Host boundaries** — DOS/BIOS/mouse/video/audio/port handlers in
  `src/recomp/runtime16.c`, `video.c`, `audio.c` use normal C calls with
  `CPU *cpu` and are wired to the typed opt-in enhancement hooks (default-off
  and inert; `docs/ENHANCEMENTS.md`).

### Memory ownership snapshot

- Flat 1 MB guest memory; image loaded at linear 0 (MZ header 0x5200,
  resident ceiling 0x2AD20).  DGROUP `DS = 0x5169` (linear base `0x51690`);
  the low 0x500 bytes are the virtual IVT/BDA backing store (`g_low` in
  `runtime16.c`), and video windows live at `0xA0000`/`0xB0000`/`0xB8000`
  (host HAL).  Overlay code is loaded into fixed base segments (`2AD2`,
  `2C6A`, `2D49`, `2D9C`, `2E55`, `2F5D`).  See [ANATOMY.md](ANATOMY.md)
  sections 1–2.

## 2. Feature module map

### 2.1 Bootstrap / MZ entry / CRT startup (`startup`)

| Catalog id | Lifted symbol | Linear / location | Role | Safety |
|---|---|---|---|---|
| `mz_entry` | `fn_2A0EF` | `29D9:035F` / `0x2A0EF` | MZ entry (`main.c` calls it): callback register, overlay-manager init, far-jump to CRT | `safe_hook` |
| `crt_startup` | `fn_24456` | `2444:0016` / `0x24456` | Microsoft C startup: heap, PSP/env, config/resources, video/vectors, game entry | `safe_hook` |
| `crt_chkstk` | `fn_24706` | `2444:02C6` / `0x24706` | `_chkstk` stack probe (`AX`=frame bytes, limit `DS:B652`) | `internal_helper` |
| `crt_psp_argv_setup` | `fn_2474E` | `2444:030E` / `0x2474E` | PSP/env/argv setup; popped far return at `DS:B654/B656` | `internal_helper` |
| `crt_env_args_parser` | `fn_248FC` | `2444:04BC` / `0x248FC` | Paired environment/argument parsing helper | `internal_helper` |
| `heap_init_22b0a` | `fn_22B0A` | `2143:16DA` / `0x22B0A` | CRT heap init helper | `internal_helper` |
| `heap_init_22b50` | `fn_22B50` | `2143:1720` / `0x22B50` | CRT heap init helper | `internal_helper` |
| `heap_init_214ae` | `fn_214AE` | `2143:007E` / `0x214AE` | CRT heap init helper | `internal_helper` |
| `heap_init_260be` | `fn_260BE` | `2444:1C7E` / `0x260BE` | CRT heap init helper | `internal_helper` |

Startup calls (in order): `fn_2A0EF` → `fn_29D1F` → `fn_2A132` → far jump
`fn_24456` → CRT helpers (`fn_24706`, `fn_2474E`, `fn_248FC`, heap helpers,
config parser) → title/splash.  See [ANATOMY.md](ANATOMY.md) section 3.

### 2.2 Overlay manager, descriptors and thunks (`overlay`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `overlay_manager_init` | `fn_2A132` | `29D9:03A2` / `0x2A132` | Probes DOS, parses descriptor count/table, builds overlay path/state | `safe_hook` |
| `overlay_callback_register` | `fn_29D1F` | `2991:040F` / `0x29D1F` | Appends far pointer to callback/cleanup slot table `2991:042C` | `internal_helper` |
| `overlay_manager_helper_29976` | `fn_29976` | `2991:0066` / `0x29976` | Overlay-manager helper with computed-ret into `fn_299AD` | `internal_helper` |
| `overlay_manager_continuation` | `fn_299AD` | `2991:009D` / `0x299AD` | Forced dispatch continuation for computed ret | `internal_helper` |
| `overlay_thunk_table` | data | `29D9:0C84` / `0x2AA14` size `0x30C` | 78 × 10-byte resident thunks; `overlay_load(idx)` + target | data |
| `overlay_descriptor_count` | data | `29D9:089E` / `0x2A62E` word | Value 30 (29 active descriptors) | data |
| `overlay_descriptor_table` | data | `29D9:08A2` / `0x2A632` 30×16 bytes | Descriptor fields: base seg, name off, file para, flags, code paras, reloc count, `0xFFFF`, priority | data |
| `overlay_alternate_stack_word` | data | `29D9:0894` / `0x2A624` word | Nonzero = switch stack during MZ entry (0 in reference config) | data |

**Host hook:** `overlay_load` (`src/recomp/runtime16.c`, `safe_hook`) is the
safe overlay boundary; it validates/loads `.OVL` sections, applies relocations
and marks the active overlay for its base range.  Note: ANATOMY.md's
`29D9:0043` for `fn_2A132` is the near-call displacement; the lifted entry is
`CS:IP 29D9:03A2` (linear `0x2A132`), confirmed by generated code and image
bytes.

### 2.3 Config and command-line parsing (`config`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `config_file_parser` | `fn_03BD3` | `0357:0663` / `0x03BD3` | Parses `SIMEARTH.CFG` Display/Sound Mode lines, writes globals/error exit | `safe_hook` |
| `config_token_helper_03ba9` | `fn_03BA9` | `0357:0639` / `0x03BA9` | Reads/skips N tokens from config stream into 30-byte buffer | `internal_helper` |
| `config_read_token` | `fn_03B33` | `0357:05C3` / `0x03B33` | Reads one NUL-terminated whitespace token | `internal_helper` |
| `cmdline_parser` | `fn_037E4` | `0357:0274` / `0x037E4` | Parses `/d`/`/s` switches using same letter mapping; USAGE at linear `0x5250C` | `safe_hook` |
| `display_mode_code` | data | `DS:9C65` (`0x5169:9C65` → `0x5B2F5`) byte | Display selector (0 E, 2 T, 3 H, 4 e, 5 M, 6 2, 7 m, 8 V) | data |
| `sound_library_segment_ptr` | data | `DS:C416` (`0x5DAA6`) word | Holds segment `0x22C9`; parsers write sound mode at `ES:0008` | data |

Display/sound mode tables and error strings are in [VIDEO.md](VIDEO.md)
section 1 and [AUDIO.md](AUDIO.md) section 1.  Host pre-validation
`sim_validate_resources` (`runtime16.c`, host hook `safe_hook`) rejects
overlong/oversized configs before guest boot; the guest parser remains
authoritative for normal config errors.  Command-line `/s`/`/d` parsing is not
exercised by normal runs because host PSP command tail is empty.

### 2.4 DOS / CRT helpers and low-memory handlers (`system_dos`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `dos_delete_wrapper` | `fn_26666` | `2444:2226` / `0x26666` | Far wrapper for INT 21h `AH=41h` delete; tail to `fn_24A24` | `observe_only` |
| `dos_find_dta_wrapper` | `fn_26676` | `2444:2236` / `0x26676` | Far wrapper for find-first/next (`4E/4F`) + DTA (`1A/2F`); returns flags via LAHF/SAHF | `observe_only` |
| `cli_retf_helper` | `fn_266B4` | `2444:2274` / `0x266B4` | `cli; retf` critical-section helper | `internal_helper` |
| `sti_retf_helper` | `fn_266B6` | `2444:2276` / `0x266B6` | `sti; retf` critical-section helper | `internal_helper` |
| `port_out16_helper` | `fn_26756` | `2444:2316` / `0x26756` | `out dx, ax` far helper (`[bp+6]`=port, `[bp+8]`=value) | `internal_helper` |
| `far_strrchr` | `fn_26212` | `2444:1DD2` / `0x26212` | Far `strrchr`-like reverse search (returns `DX:AX` pointer or NULL); reached on Save As OVERWRITE-No path | `internal_helper` |
| `ivt_int08_vector` | data | `0000:0020` / `0x20` dword | Virtual IVT vector 8 (timer IRQ) | data |
| `ivt_int09_vector` | data | `0000:0024` / `0x24` dword | Virtual IVT vector 9 (keyboard IRQ) | data |
| `bda_tick_count` | data | `0040:046C` / `0x86C` dword | BIOS tick count updated by host tick source | data |
| `crt_sprintf` | `fn_25F0A` | `2444:1ACA` / `0x25F0A` | Microsoft C sprintf for far strings. | `safe_hook` |

**Host DOS/INT/port boundaries** (`runtime16.c`, all `safe_hook`):
`recomp_enter`, `runtime_dispatch_builtin`, `int_handler`, `dos_int21_impl`,
`port_in8`, `port_out8`.  Low-memory IVT/BDA is virtualized through
`lowmem_read8`/`lowmem_write8` (not listed as separate host hooks; see
[IRQ.md](IRQ.md) section 1).  `bios_int10_impl` is listed under video,
`bios_int16_impl` under input.  Existing DOS behavior (cwd-only writes,
unbuffered file writes, close-all-on-termination, delete isolation) is
covered in [TESTING.md](TESTING.md).

### 2.5 Video / EGA and alternate display drivers (`video`)

| Catalog id | Lifted symbol | Overlay / location | Role | Safety |
|---|---|---|---|---|
| `video_gr_lores_ega_helper` | `ovl00_2C60D` | GR.OVL 0, `2AD2:18ED` / `0x2C60D` | Lores-EGA (`e`) helper, `lcegaIA` resources | `observe_only` |
| `video_gr_mono_hercules_mode_setters` | `ovl01_2AED4` | GR.OVL 1, `0x2AED4` | Mono/Hercules driver seed | `observe_only` |
| `video_gr_mono_2aebc` | `ovl01_2AEBC` | GR.OVL 1, `0x2AEBC` | Mono/Hercules driver seed | `observe_only` |
| `video_gr_mono_2b24a` | `ovl01_2B24A` | GR.OVL 1, `0x2B24A` | Mono/Hercules draw wrapper | `observe_only` |
| `video_gr_mono_2b4b2` | `ovl01_2B4B2` | GR.OVL 1, `0x2B4B2` | Mono/Hercules draw wrapper | `observe_only` |
| `video_gr_tandy_driver` | `ovl03_2AD20` | GR.OVL 3, `2AD2:0000` / `0x2AD20` | Tandy mode 09h driver/row table (`tdygaIA`) | `observe_only` |
| `globe_point_list_refresh` | `fn_048DC` | `048D:000C` / `0x048DC` | Rebuild the cached globe point list for the globe window rectangle, and update the related flag at DGROUP:8541. | `safe_hook` |
| `globe_point_list_build` | `fn_0E38E` | `0E08:030E` / `0x0E38E` | Create rtglobe.dat, the cached list of globe plane offsets, unless its file handle at DGROUP:1E92 is already set. | `observe_only` |
| `video_graphics_init` | `fn_17AC8` | `17AC:0008` / `0x17AC8` | Select the display driver and set the screen clip rectangle DGROUP:9C6A..9C70 from the canvas size. | `observe_only` |
| `video_gr_tile_draw` | `ovl00_2B3C1` | GR.OVL 0, `2AD2:06A1` / `0x2B3C1` | Draw a 16x16 tile from the off-screen cache, clipped to the rectangle list at DGROUP:9C7A. | `observe_only` |
| `video_gr_cache_write` | `ovl00_2C1D7` | GR.OVL 0, `2AD2:14B7` / `0x2C1D7` | Copy planar image data into the off-screen cache in EGA memory. | `observe_only` |
| `video_map_default_2d490` | `ovl11_2D490` | MAP.OVL 11, `2D49:0000` / `0x2D490` | Default EGA mode-10 MAP driver entry | `observe_only` |
| `video_map_default_2d583` | `ovl11_2D583` | MAP.OVL 11, `0x2D583` | Default EGA driver helper/tail target | `observe_only` |
| `video_map_default_2d6fc` | `ovl11_2D6FC` | MAP.OVL 11, `0x2D6FC` | Default EGA driver companion target | `observe_only` |
| `video_map_mcga_mono_entry` | `ovl12_2D490` | MAP.OVL 12, `0x2D490` | MCGA/VGA mono MAP driver | `observe_only` |
| `video_map_mcga_mono_2d549` | `ovl12_2D549` | MAP.OVL 12, `0x2D549` | MCGA/VGA mono companion | `observe_only` |
| `video_map_hercules_entry` | `ovl13_2D490` | MAP.OVL 13, `0x2D490` | Hercules MAP driver | `observe_only` |
| `video_map_hercules_2d56d` | `ovl13_2D56D` | MAP.OVL 13, `0x2D56D` | Hercules companion | `observe_only` |
| `video_map_mono_ega_entry` | `ovl14_2D490` | MAP.OVL 14, `0x2D490` | Mono EGA MAP driver | `observe_only` |
| `video_map_mono_ega_2d566` | `ovl14_2D566` | MAP.OVL 14, `0x2D566` | Mono EGA companion | `observe_only` |
| `video_map_vga_color_entry` | `ovl17_2D490` | MAP.OVL 17, `0x2D490` | VGA colour mode-12 MAP driver | `observe_only` |
| `video_map_vga_color_2d588` | `ovl17_2D588` | MAP.OVL 17, `0x2D588` | VGA colour mode-12 companion | `observe_only` |
| `ega_planar_window` | data | `A000:0000` / `0xA0000` 64 KB | Host planar framebuffer window (4 bitplanes in `video.c`) | data |

**Host video hooks** (`video.c`/`runtime16.c`, all `safe_hook`):
`bios_int10_impl`, `recomp_mem_read8`, `recomp_mem_write8`,
`video_port_in8`, `video_port_out8`, `video_snapshot`.  Display mode/resource
matrix and HAL details are in [VIDEO.md](VIDEO.md); note MAP.OVL overlays
12–17 reuse segment `0x2D49` and must be dispatched by overlay index.
Reference install lacks `lcegaIA`/`monoIA`/`tdygaIA` resources; alternate
modes are smoke-tested (with explicit `--substitute-resources` private-temp
fallback resources for `e`/`M`/`m`/`H`/`T`/`2`; fallback fonts/tile/palette are
embedded/blank placeholders, not authentic artwork), not full playthroughs.

### 2.6 Keyboard, mouse and cursor input (`input`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `int09_keyboard_hook` | `fn_1703A` | `1692:071A` / `0x1703A` | Guest INT 09h ISR: port `0x60` scancode → `fn_17089` → chain old vector; flush BDA ring on consumed hotkey | `safe_hook` |
| `int09_scancode_handler` | `fn_17089` | `1692:0769` / `0x17089` | Scancode/hotkey table lookup, shift update `CS:0137`, CF consumed status | `internal_helper` |
| `keyboard_hook_disable` | `fn_1736D` | `1692:0A4D` / `0x1736D` | Clears hook enabled flag and resets cursor/mouse deltas | `internal_helper` |
| `keyboard_table_reset` | `fn_17399` | `1692:0A79` / `0x17399` | Fills `DS:95C3` table with `0x80` (128 bytes) and enables hook | `internal_helper` |
| `mouse_event_callback` | `fn_16DA3` | `1692:0483` / `0x16DA3` | INT 33h function `0Ch` user handler (AX mask, BX buttons, CX/DX coords) | `safe_hook` |
| `cursor_draw_1763a` | `fn_1763A` | `1692:0D1A` / `0x1763A` | Cursor draw helper called on UI/input paths | `observe_only` |
| `game_old_int09_vector` | data | `1692:0119` / `0x16A39` dword | Saved old INT 09h vector chained by hook | data |
| `keyboard_hook_enable_flag` | data | `1692:0123` / `0x16A43` byte | Enables hook when nonzero | data |
| `keyboard_hook_reentrancy` | data | `1692:012B` / `0x16A4B` byte | Reentrancy guard | data |
| `scancode_hotkey_table` | data | `DS:95C3` / `0x5AC53` 0x80 bytes | Up (0x80) or down (0) state of each scancode | data |
| `hotkey_lookup_table` | data | `DS:9643` / `0x5ACD3` | 18 hotkey scancodes; modifiers are tested in the code | data |
| `menu_key_table` | data | `DS:1052` / `0x526E2` 0x80 bytes | Keys of the main event loop and the menu or command each posts | data |
| `hotkey_jump_table` | data | `DS:9654` / `0x5ACE4` | Hotkey jump table for lifted arms `0x1712E..0x172EF` | data |
| `bda_kbd_ring_head`, `bda_kbd_ring_tail` | data | `0040:001A` / `001C` | BDA ring head/tail | data |
| `bda_keyboard_ring_buffer` | data | `0040:001E` / `0x41E` 0x20 | 16-word BDA key ring | data |
| `bda_kbd_ring_bounds` | data | `0040:0080` / `0x480` 4 | Ring start/end offsets (0x1E/0x3E) | data |
| `bda_shift_flags` | data | `0040:0417` / `0x817` byte | Shift/modifier flags updated by built-in old INT 09h | data |
| `mouse_cursor_show` | `fn_16B08` | `1692:01E8` / `0x16B08` | Draw the software mouse cursor and increment the visible count at DGROUP:8571 when it was zero. | `safe_hook` |
| `mouse_cursor_hide` | `fn_16BC5` | `1692:02A5` / `0x16BC5` | Undraw the software mouse cursor and decrement the visible count at DGROUP:8571; does nothing when it is already hidden. | `safe_hook` |
| `mouse_driver_init` | `fn_16A7A` | `1692:015A` / `0x16A7A` | Reset the INT 33h driver and set its range to the canvas width and height (DGROUP:7FAA/7FAC) minus 4. | `observe_only` |
| `kbd_key_available` | `fn_1A28C` | `1A25:003C` / `0x1A28C` | Check for a waiting key through INT 16h AH=01h (or a pushed-back key at DGROUP:9BF8) without removing it. | `observe_only` |
| `kbd_drain` | `fn_1AF6E` | `1A60:096E` / `0x1AF6E` | Read and discard keys until kbd_key_available returns 0. | `observe_only` |

**Host input hooks** (`runtime16.c`, all `safe_hook`): `bios_int16_impl`,
`mouse_int33_impl`, `mouse_poll_callbacks`, `keyboard_irq_poll`.  Host
normalizes keys to `scan<<8|ascii` + break events and feeds port `0x60`;
games can be driven by `SIMEARTH_KEYS`/`SIMEARTH_MOUSE_SCRIPT` or real
Win32/SDL input.  See [IRQ.md](IRQ.md) sections 3–5.

### 2.7 Audio driver and synthesis (`audio`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `audio_play_start` | `fn_23780` | `22C9:0AF0` / `0x23780` | High-level play/start wrapper; early-out mode `0xFFFF`; store event stream; lazy init | `safe_hook` |
| `audio_mode_reset` | `fn_23015` | `22C9:0385` / `0x23015` | Mode reset/stop; restore IVT vector 8, silence PIT/speaker, reset channels | `safe_hook` |
| `audio_mode_init` | `fn_23650` | `22C9:09C0` / `0x23650` | Lazy mode init; install mode INT 08h handler in IVT `0000:0020/0022`; save old vector | `safe_hook` |
| `audio_isr_mode_i` | `fn_23103` | `22C9:0473` / `0x23103` | Sound Mode I PC-speaker timer ISR (PIT ch2/speaker gate) | `safe_hook` |
| `audio_isr_mode_ab` | `fn_23226` | `22C9:0596` / `0x23226` | Modes A/B OPL2 timer ISR | `safe_hook` |
| `audio_isr_mode_c` | `fn_23388` | `22C9:06F8` / `0x23388` | Mode C Covox AY timer ISR | `safe_hook` |
| `audio_isr_mode_t` | `fn_234D0` | `22C9:0840` / `0x234D0` | Mode T Tandy SN76489 timer ISR | `safe_hook` |
| `adlib_detect_init` | `fn_2391A` | `2391:000A` / `0x2391A` | AdLib detect/init entry (stores `DS:D038`, calls probe/init) | `safe_hook` |
| `opl_register_init` | `fn_2393C` | `2391:002C` / `0x2393C` | OPL2 register initialization (`1..0xF5`, global/rhythm, channels) | `observe_only` |
| `opl_detect_probe` | `fn_24272` | `2391:0962` / `0x24272` | OPL2 timer/status detection probe → AX 0/1 | `observe_only` |
| `opl_note_mapper` | `fn_24334` | `2433:0004` / `0x24334` | Channel/pitch/volume → OPL2 register value | `internal_helper` |
| `adlib_register_write` | `fn_24404` | `2440:0004` / `0x24404` | OPL2 register write primitive (index/data with status-read delays) | `internal_helper` |
| `status_port_read_helper` | `fn_26172` | `2444:1D32` / `0x26172` | `in al,dx` port-read helper used by probe | `internal_helper` |
| `covox_voice_init_a` | `fn_2941C` | `293B:006C` / `0x2941C` | Covox AY voice init (DS=0x3B2A workspace) | `observe_only` |
| `covox_voice_control_b` | `fn_2944D` | `293B:009D` / `0x2944D` | Covox AY mixer/noise bit control | `observe_only` |
| `covox_voice_tone_c` | `fn_2947C` | `293B:00CC` / `0x2947C` | Covox AY tone-period register write | `observe_only` |
| `covox_voice_volume_d` | `fn_294E4` | `294E:0004` / `0x294E4` | Covox AY8930 amplitude/envelope helper | `observe_only` |
| `covox_probe_base_ports` | `fn_298E6` | `294E:0406` / `0x298E6` | Probe candidate bases `0x220/240/280/2C0` | `internal_helper` |
| `covox_ay_write_reg` | `fn_298A5` | `294E:03C5` / `0x298A5` | AY register write/readback check (10 retries, CF status) | `internal_helper` |
| `covox_ay_init_sequence` | `fn_29818` | `294E:0338` / `0x29818` | AY register init sequence | `internal_helper` |
| `covox_ay_reset` | `fn_297FE` | `294E:031E` / `0x297FE` | AY reset helper (`DS:0020=0xF0` + init) | `internal_helper` |
| `sound_mode_word` | data | `22C9:0008` / `0x22C98` word | 0=I, 1=A/B, 2=C, 3=T, `0xFFFF`=N | data |
| `sound_old_int08_vector` | data | `22C9:000A` / `0x22C9A` dword | Saved old INT 08h vector (restored by reset) | data |
| `sound_event_stream_ptr` | data | `22C9:001A` / `0x22CAA` dword | Current sound event/note stream far pointer | data |
| `adlib_base_port` | data | `DS:D038` / `0x5E6C8` word | OPL2 base port (`0x388`) | data |
| `covox_candidate_base_ports` | data | `3B2A:0021` / `0x3B2C1` 8 bytes | Four candidate base ports (`0x220`..`0x2C0`) | data |

**Host audio hooks** (`audio.c`/`runtime16.c`, all `safe_hook`):
`audio_sound_port_in8`, `audio_sound_port_out8`, `audio_set_speaker` (plus
`port_in8`/`port_out8` routers).  Modes A/B/C/T have approximate synthesis;
see [AUDIO.md](AUDIO.md) section 5 for fidelity limitations and
`tools/audio_test.py` / `tools/audio_unit.c` for deterministic tests.
The four ISR lifted extents share tails to `0x23625`; dispatch is exact-entry.

### 2.8 Copy protection, New Planet/setup and UI (`newplanet_ui`)

| Catalog id | Lifted symbol | Overlay / location | Role | Safety |
|---|---|---|---|---|
| `copyprotect_question_builder` | `fn_1676C` | `1676:000C` / `0x1676C` | Builds one of ten Appendix C questions for New/Load Planet | `observe_only` |
| `copyprotect_answer_compare` | `fn_261CC` | `2444:1D8C` / `0x261CC` | Case-insensitive answer comparison; existing `recomp_enter` auto-answer hook | `safe_hook` |
| `new_planet_start_flow` | `fn_0BEF5` | `0BA9:0465` / `0x0BEF5` | New Planet/scenario-start flow: copy protection, dirty check, scenario selector/parameter block setup, calls `fn_159B9`/`fn_03D4C` | `observe_only` |
| `quit_save_prompt` | `fn_0C629` | `0BA9:0B99` / `0x0C629` | File > Quit: the Save Changes window, then the save writer, on to quit, or back | `observe_only` |
| `ui_enter_key_handler` | `fn_0BCE7` | `0BA9:0257` / `0x0BCE7` | Keyboard Enter handler on menu/dialog paths | `observe_only` |
| `ui_digit_key_handler` | `fn_0BE70` | `0BA9:03E0` / `0x0BE70` | Digit keyboard handler on text-entry paths | `observe_only` |
| `ui_atmosphere_tab_switch` | `fn_0B8E6` | `0862:32C6` / `0x0B8E6` | Atmosphere category tab switch handler | `observe_only` |
| `ui_atmosphere_diagram_animation` | `fn_27180` | `2444:2D40` / `0x27180` | Atmosphere Model diagram animation target | `observe_only` |
| `ui_right_panel_button_2bdbc` | `ovl00_2BDBC` | GR.OVL 0, `0x2BDBC` | Right-panel button handler | `observe_only` |
| `ui_right_panel_button_2bd45` | `ovl00_2BD45` | GR.OVL 0, `0x2BD45` | Right-panel button handler | `observe_only` |
| `ui_quit_command` | `fn_24ED8` | `2444:0A98` / `0x24ED8` | File → Quit wrapper (`AX=1` → `fn_24EE0` cleanup/exit) | `safe_hook` |
| `ui_dialog_cleanup_arm` | `fn_24A26` | `2444:05E6` / `0x24A26` | Dialog cleanup arm reached in UI scripts | `internal_helper` |
| `ui_event_loop` | `fn_04CA4` | `048D:03D4` / `0x04CA4` | Take queued UI events and dispatch them by the high byte of the target word to a window handler, ui_menu_command or ui_menu_title_click; then handle held arrow keys, edge scrolling, keys and per-window animation timers. | `observe_only` |
| `ui_item_set_word` | `fn_1C0D3` | `1B26:0E73` / `0x1C0D3` | Store one word in the value list of a window item, if the index is inside the list. | `observe_only` |
| `ui_menu_command` | `fn_0BBB5` | `0BA9:0125` / `0x0BBB5` | Run a menu command through the jump table at 0BA9:0152. | `safe_hook` |
| `ui_menu_marks_refresh` | `fn_0BA90` | `0BA9:0000` / `0x0BA90` | Rewrite the check marks for the Options, Speed and DataSound menus from the current settings. | `observe_only` |
| `ui_menu_mark_set` | `fn_0CDC8` | `0BA9:1338` / `0x0CDC8` | Write the mark byte to the first character of the item string for a command. | `safe_hook` |
| `ui_menu_mark_set_bool` | `fn_0C867` | `0BA9:0DD7` / `0x0C867` | Same as ui_menu_mark_set, with a boolean converted to 0x10 or 0x20. | `safe_hook` |
| `ui_menu_title_click` | `fn_0CF97` | `0BA9:1507` / `0x0CF97` | Highlight a menu title, run ui_menu_track, and move between titles with the left and right arrow keys. | `observe_only` |
| `ui_menu_track` | `fn_0D0F3` | `0BA9:1663` / `0x0D0F3` | Draw a drop-down list, track mouse and keys until a choice, restore the screen and post 0xFD00 + command. | `observe_only` |
| `ui_event_post` | `fn_16CC7` | `1692:03A7` / `0x16CC7` | Append an event to the UI queue through fn_16D23, which adds shift state and time.  Dropped if the queue is full. | `safe_hook` |
| `ui_events_pump` | `fn_1E2E9` | `1D56:0D89` / `0x1E2E9` | Move events from the queue to ui_current_event, add double-click bits and let ui_window_event_filter consume window-management events. | `observe_only` |
| `ui_event_take` | `fn_1E40D` | `1D56:0EAD` / `0x1E40D` | Copy ui_current_event to the caller and clear the waiting flag. | `observe_only` |
| `ui_window_event_filter` | `fn_1DBB2` | `1D56:0652` / `0x1DBB2` | Handle raise, close, move, resize, zoom, scrollbars, text selection, toggles and radio groups for ui_current_event. | `observe_only` |
| `ui_object_ptr` | `fn_1B268` | `1B26:0008` / `0x1B268` | Look up an object record through ui_window_table and the window's offset list. | `safe_hook` |
| `ui_window_open` | `fn_1B82E` | `1B26:05CE` / `0x1B82E` | Lay out a window, put it on top of ui_window_stack and draw it; bring it to front if already open. | `safe_hook` |
| `ui_desktop_repaint` | `fn_05258` | `048D:0988` / `0x05258` | Repaint every window inside the screen clip rectangle at DGROUP:9C6A. | `safe_hook` |
| `ui_clip_regions_rebuild` | `fn_1989A` | `194B:03EA` / `0x1989A` | Rebuild the visible clip rectangles of every open window from the window stack at DGROUP:992C. | `safe_hook` |
| `ui_window_layout` | `fn_1B331` | `1B26:00D1` / `0x1B331` | Resolve the anchors of every object in a window into screen rectangles. | `safe_hook` |
| `ui_object_rect_get` | `fn_1C09B` | `1B26:0E3B` / `0x1C09B` | Copy the resolved screen rectangle of a window object to the caller. | `safe_hook` |
| `ui_window_close` | `fn_1B9B4` | `1B26:0754` / `0x1B9B4` | Close an open window, remove it from ui_window_stack and redraw the windows below it. | `safe_hook` |
| `ui_window_to_front` | `fn_1BC1F` | `1B26:09BF` / `0x1BC1F` | Bring a window to the front, opening it if needed, and redraw the parts that were covered. | `safe_hook` |
| `ui_window_to_back` | `fn_1BDA0` | `1B26:0B40` / `0x1BDA0` | Send a window to the bottom of ui_window_stack and redraw its area. | `observe_only` |
| `ui_window_draw` | `fn_1B6EE` | `1B26:048E` / `0x1B6EE` | Draw every visible object of a window, then the frame boxes, then its draw callback. | `observe_only` |
| `ui_object_draw` | `fn_1CBBF` | `1C63:058F` / `0x1CBBF` | Draw one object according to its type byte at +0x21 (0..8). | `observe_only` |
| `ui_menu_load` | `fn_0C770` | `0BA9:0CE0` / `0x0C770` | Load the menu resource, store ui_menu_root_ptr, turn stored offsets into far pointers, draw the menu bar and register one FE00+index pointer zone per title. | `observe_only` |
| `ui_menu_bar_draw` | `fn_0CE0D` | `0BA9:137D` / `0x0CE0D` | Measure every menu title with strlen, compute the gap (1..3 columns), store title lengths and x positions, and draw the titles. | `safe_hook` |
| `ui_button_text_draw` | `fn_0CBE7` | `0BA9:1157` / `0x0CBE7` | Draw a message-box button label with its border and register its pointer zone from strlen. | `observe_only` |
| `text_draw` | `fn_177EC` | `1692:0ECC` / `0x177EC` | Lowest shared string draw: copy up to 79 characters, build a 1-bpp bitmap from the glyph table at text_font_ptr and blit it with fn_16962; stores the end position in DS:7F98/7F9A. | `observe_only` |
| `text_draw_chars` | `fn_16985` | `1692:0065` / `0x16985` | Per-character string draw used by Display Mode codes 2 and 6; stops at the right screen edge. | `observe_only` |
| `text_char_draw` | `fn_169EC` | `1692:00CC` / `0x169EC` | Draw one glyph through the driver vector at DS:CF94. | `observe_only` |
| `text_draw_next` | `fn_169D2` | `1692:00B2` / `0x169D2` | Continue drawing at the position where the previous text_draw ended. | `observe_only` |
| `text_printf_at` | `fn_17FC8` | `17AC:0508` / `0x17FC8` | Format into a 200-byte stack buffer with fn_25FBA and draw it with text_draw. | `observe_only` |
| `ui_message_measure` | `fn_1A606` | `1A60:0006` / `0x1A606` | Measure message text split at 0x0A. | `observe_only` |
| `ui_message_show` | `fn_1A836` | `1A60:0236` / `0x1A836` | Show a centred message box with a Continue button and restore the screen. | `observe_only` |
| `ui_message_lines_draw` | `fn_1AA64` | `1A60:0464` / `0x1AA64` | Draw message text line by line, each centred in the box. | `observe_only` |
| `ui_message_ask` | `fn_1AB70` | `1A60:0570` / `0x1AB70` | Show a centred question box with a row of buttons and wait for a click or key. | `observe_only` |
| `ui_message_error` | `fn_1A80D` | `1A60:020D` / `0x1A80D` | Modal error message with Continue. | `observe_only` |
| `ui_message_notice` | `fn_1A821` | `1A60:0221` / `0x1A821` | Modal notice with Continue, such as `Saved correctly`. | `observe_only` |
| `ui_text_colors_set` | `fn_1C730` | `1C63:0100` / `0x1C730` | Set text foreground and background through the driver vector at DS:CF68, with a monochrome mapping for some modes. | `observe_only` |
| `ui_text_measure` | `fn_1C798` | `1C63:0168` / `0x1C798` | Measure one line: strlen * character width by line height.  A leading 0x7D selects the 8x8 font for that string. | `observe_only` |
| `ui_text_draw` | `fn_1C7F1` | `1C63:01C1` / `0x1C7F1` | Draw one line through text_printf_at, handling the 0x7D small-font prefix. | `observe_only` |
| `ui_text_line_draw` | `fn_1CA28` | `1C63:03F8` / `0x1CA28` | Draw one text-pane line cut to the pane width and fill the rest with background.  Bit 0 of the first byte selects highlighted colors and is drawn as a space. | `observe_only` |
| `ui_text_lines_draw` | `fn_1E5EC` | `1E46:018C` / `0x1E5EC` | Redraw a range of rows in a text pane. | `observe_only` |
| `ui_status_row_draw` | `fn_1364F` | `1239:12BF` / `0x1364F` | Clear and draw one Report window row: picture, label, then value directly after it. | `observe_only` |
| `ui_text_max_line` | `fn_1EA87` | `1E46:0627` / `0x1EA87` | Return the largest valid first line of a text pane, or 0xFFFF when all lines fit. | `safe_hook` |
| `ui_text_set_line` | `fn_1E6E3` | `1E46:0283` / `0x1E6E3` | Set a text pane's first visible line, redraw it and update linked scrollbars. | `observe_only` |
| `ui_scrollbar_set_line` | `fn_1ED68` | `1ECC:00A8` / `0x1ED68` | Clamp and store a scrollbar position, redraw the thumb and scroll the linked text pane. | `safe_hook` |
| `ui_events_flush` | `fn_0D80E` | `0BA9:1D7E` / `0x0D80E` | Take and discard queued UI events until the queue is empty. | `observe_only` |
| `ui_window_set_rect` | `fn_1BE62` | `1B26:0C02` / `0x1BE62` | Apply a new rectangle to the top window, lay it out again, call the move or resize callback and repaint what changed. | `safe_hook` |
| `ui_outline_draw` | `fn_1C858` | `1C63:0228` / `0x1C858` | XOR a rectangle outline as four lines through the far pointer at DGROUP:CF7C; a second call erases it. | `safe_hook` |
| `ui_drag_track` | `fn_1D564` | `1D56:0004` / `0x1D564` | Track the pointer while the button is held, snapping and limiting the delta and moving an outline. | `observe_only` |
| `ui_hover_update` | `fn_1D950` | `1D56:03F0` / `0x1D950` | Find the object of the top window under the pointer and pass its index to fn_1D8EC, which highlights it. | `observe_only` |
| `ui_menu_root_ptr` | data | `5169:A394` / `0x5BA24` dword far ptr | Far pointer to the loaded menu root (titles, then seven item lists). | data |
| `ui_open_menu_index` | data | `5169:A3DA` / `0x5BA6A` word | Index of the open menu title, or 0xFFFF. | data |
| `ui_window_table` | data | `4B2D:0800` / `0x4BAD0` table | 35 window records, stride 0x1D. | data |
| `ui_window_stack` | data | `5169:992C` / `0x5AFBC` word array | Open window ids, topmost first, ended by 0x8000. | data |
| `ui_current_event` | data | `4B2D:0C47` / `0x4BF17` structure | Current UI event (buttons, position, target word). | data |
| `ui_event_queue_count` | data | `5169:A320` / `0x5B9B0` word | Number of queued UI events. | data |
| `ui_event_waiting_flag` | data | `5169:A424` / `0x5BAB4` byte | Nonzero while ui_current_event holds an event that has not been taken. | data |
| `mouse_buttons_held` | data | `5169:CF60` / `0x5E5F0` byte | Mouse buttons held: bit 0 left, bit 1 right. | data |
| `edit_compress_flag` | data | `5169:0D21` / `0x523B1` byte | Edit window map scale: 0 draws one map cell per tile, 1 (Compress Edit Screen) draws two cells per tile in each direction. | data |
| `update_background_flag` | data | `5169:0D1E` / `0x523AE` byte | Options -> Update Background: windows that are not in front keep redrawing. | data |
| `ui_line_height` | data | `5169:7FD4` / `0x59664` byte | Text line height in pixels (14 in Mode E). | data |
| `text_font_ptr` | data | `5169:7FCE` / `0x5965E` far_ptr | Far pointer to the active glyph table, indexed by character code. | data |
| `text_font_stride` | data | `5169:7FD2` / `0x59662` word | Bytes per glyph in the active table. | data |
| `text_char_width` | data | `5169:7FD6` / `0x59666` byte | Character cell width in pixels (8, or 4 in small-font modes). | data |
| `ui_menu_title_lengths` | data | `5169:CD3C` / `0x5E3CC` word_array | Length in characters of each menu title. | data |
| `ui_menu_title_x` | data | `5169:CD50` / `0x5E3E0` word_array | Pixel x of each menu title. | data |
| `ui_screen_size` | data | `5169:7FAA` / `0x5963A` word pair | Screen width and height in pixels (640, 350 in Mode E). | data |

Window, object, event and menu layouts are in [GUEST_UI.md](GUEST_UI.md).

Copy-protection runtime hook lives in `runtime16.c`:
`copyprotect_autofill` is called from `recomp_enter` when entering
`fn_261CC`, filling the guest answer buffer from the public Venus/Earth/Mars
fact table (`g_copyprot_answers`).  It is keyed to the `fn_1676C -> fn_261CC`
comparison and works with the patched and unmodified EXE; see
[PLAYTEST.md](PLAYTEST.md) and [STATUS.md](STATUS.md).  New Planet choices,
8 built-in scenario planets, difficulty/Experimental toggles, Dawn of Gaia
intro and menus are verified in [PLAYTEST.md](PLAYTEST.md) and
[TESTING.md](TESTING.md).

### 2.9 Save / Load / Snapshot (`save_load_snapshot` + helpers)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `filename_wildcard_match` | `fn_122BB` | `1199:092B` / `0x122BB` | Wildcard filename matching for Load/file enumeration dialogs | `observe_only` |
| `save_header_template` | data | `5169:6B5C` (`0x581EC`) 128 B | Chunk 0 save header template (name at `+0x02`, `CITYMCRP` at `+0x41`) | data |
| `save_chunk_table` | data | `5169:6BDC` (`0x5826C`) 100×8 B | Fixed 100-record `(off, seg, count, elem)` save chunk table | data |
| `save_planet_writer` | `ovl24_2E747` | MAP.OVL 24, `2E55:01F7` / `0x2E747` | Save writer: sums chunk table, copies 22-byte name to header, writes each slice via `fn_2578A`, clears dirty flag, shows `Saved correctly` | `observe_only` |
| `crt_open` | `fn_254DA` | `2444:109A` / `0x254DA` | C library open; host saves and loads answer it from memory | `observe_only` |
| `crt_read` | `fn_2568C` | `2444:124C` / `0x2568C` | C library read; the load reader needs the full count | `observe_only` |
| `crt_write` | `fn_2578A` | `2444:134A` / `0x2578A` | C library write; the save writer checks only for -1 | `observe_only` |
| `windows_refresh_all` | `fn_094B3` | `0862:0E93` / `0x094B3` | Refresh the open windows after a load or a new planet | `observe_only` |
| `load_planet_reader` | `ovl24_2E550` | MAP.OVL 24, `2E55:0000` / `0x2E550` | Load reader: copy protection, `0x8000` open, reads table slices via `fn_2568C`, copies name back, calls `fn_159B9` | `observe_only` |
| `save_load_path_dialog` | `ovl24_2E937` | MAP.OVL 24, `2E55:03E7` / `0x2E937` | Save/load filename/path and `File list` dialog helper (DS:6F67/6F69/6F6E/6F78, DS:7030) | `observe_only` |
| `save_filename_normalize` | `ovl24_2F22A` | MAP.OVL 24, `2E55:0CDA` / `0x2F22A` | In-place filename normalize (spaces->`_`, max 8 then `.pla` from DS:7040) | `observe_only` |
| `snapshot_dialog_flow` | `ovl25_2E550` | MAP.OVL 25, `2E55:0000` / `0x2E550` | File -> Snapshot modal event loop dispatching one/four-file choices | `observe_only` |
| `snapshot_write_single_pcx` | `ovl25_2E5E3` | MAP.OVL 25, `2E55:0093` / `0x2E5E3` | One-file snapshot: `snapN.pcx`/`snapNa.pcx` probes, geometry selection, calls `ovl25_2F000` | `observe_only` |
| `snapshot_write_four_pcx` | `ovl25_2E70C` | MAP.OVL 25, `2E55:01BC` / `0x2E70C` | Four-file snapshot: probes/collision checks, a..d quadrant loop calling `ovl25_2F000` | `observe_only` |
| `snapshot_pcx_writer` | `ovl25_2F000` | MAP.OVL 25, `2E55:0AB0` / `0x2F000` | PCX writer core: header/palette, EGA plane reads via `fn_266B4`/`fn_26756`, scanline RLE | `observe_only` |
| `pcx_rle_encode` | `ovl25_2E8E5` | MAP.OVL 25, `2E55:0395` / `0x2E8E5` | Internal PCX RLE scanline encoder (runs up to 63; returns encoded length) | `internal_helper` |
| `snapshot_map_function_2e977` | `ovl25_2E977` | MAP.OVL 25, `2E55:0427` / `0x2E977` | MAP.OVL coarse-layer color decoder (switch on `DGROUP:0D16` to chunks 7/8/9/4/3/5; catalog name `map_layer_color_decode_2e977`) | `observe_only` |
| `snapshot_map_tail_2e9f3` | `ovl25_2E9F3` | MAP.OVL 25, `0x2E9F3` | Fallback/tail arm for D16 outside 1..6 in the coarse-layer decoder (catalog name `map_layer_color_decode_tail_2e9f3`) | `internal_helper` |
| `far_strrchr` | `fn_26212` | `2444:1DD2` / `0x26212` | Far `strrchr` helper reached on Save As OVERWRITE-No path | `internal_helper` |
| `dos_delete_wrapper` | `fn_26666` | `2444:2226` / `0x26666` | INT 21h `AH=41h` delete wrapper used by snapshot collision handling | `observe_only` |
| `dos_find_dta_wrapper` | `fn_26676` | `2444:2236` / `0x26676` | Find-first/next + DTA wrapper for `.PLA` listing | `observe_only` |
| `cli_retf_helper`, `sti_retf_helper` | `fn_266B4` / `fn_266B6` | `2444:2274/2276` | Critical-section helpers promoted on snapshot path | `internal_helper` |
| `port_out16_helper` | `fn_26756` | `2444:2316` / `0x26756` | Port-output helper promoted on snapshot path | `internal_helper` |
| `crt_close` | `fn_25426` | `2444:0FE6` / `0x25426` | Microsoft C close: INT 21h AH=3Eh, then clear the handle flags. | `safe_hook` |

**Verified save/snapshot contract** (`[save_format]` in catalog):

- Save Planet / Save As write a complete 40,987-byte `.pla` file consisting of
  100 table records (128-byte header + 99 body records, record 32 zero-length)
  through guest INT 21h create/open/write.  Runtime file handles are unbuffered
  and all closed on guest termination so tail bytes survive
  ([TESTING.md](TESTING.md), [PLAYTEST.md](PLAYTEST.md)).  Files resolve in
  process cwd only; writes/deletes never touch the game dir.
- The writer/loader functions are now isolated (`save_planet_writer`,
  `load_planet_reader`, `save_load_path_dialog`, `save_filename_normalize`) and
  the header/table/planet parameter block/load-time mirror field layout is
  documented in [SAVE_FORMAT.md](SAVE_FORMAT.md) and
  [GUEST_ABI.md](GUEST_ABI.md) section 2A.
- Save As Cancel leaves no file; OVERWRITE No preserves sentinel; OVERWRITE
  Yes replaces with complete 40,987-byte save and `Saved correctly` modal;
  Load enumerates `*.PLA`, opens and resumes simulation.
- Snapshot one-file writes 1024×512 PCX (`snap1.pcx`, 151,560 bytes typical,
  PCX 5/1bpp planar 4 planes); four-file writes 512×256 quadrants
  `snap1a..d.pcx`; cancellation/auto-number/collision-delete (INT 21h `41h`)
  are scripted in `snapshot_edges`.  Snapshot dialog/one/four/PCX/RLE functions
  are listed above.

Grid structure (including chunk 4 refresh by `ovl27_31C18`), map-layer
selection, status counters and PRNG state are now
documented (see section 2.11 and [SAVE_FORMAT.md](SAVE_FORMAT.md)); remaining
open questions are the physical meaning of individual coarse layers and most
scalar/flag chunks (catalog `[[open_questions]]` `save_chunk_field_semantics`).

### 2.10 Simulation timer ticks and scenarios (`simulation`)

The step order, phase schedules, state per stage and hook points are in
[SIMULATION.md](SIMULATION.md).

| Catalog id | Lifted symbol / data | Overlay / location | Role | Safety |
|---|---|---|---|---|
| `int08_timer_hook` | `fn_16F10` | `1692:05F0` / `0x16F10` | Game INT 08h timer tick: timer words, animation/simulation updates, chain old vector | `safe_hook` |
| `scenario_arm_ovl21_2dbe0` | `ovl21_2DBE0` | SIM.OVL 21, `0x2DBE0` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl21_2dbec` | `ovl21_2DBEC` | SIM.OVL 21, `0x2DBEC` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl21_2dbf3` | `ovl21_2DBF3` | SIM.OVL 21, `0x2DBF3` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl21_2dbfa` | `ovl21_2DBFA` | SIM.OVL 21, `0x2DBFA` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl23_2ec56` | `ovl23_2EC56` | SIM.OVL 23, `0x2EC56` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl23_2ec6f` | `ovl23_2EC6F` | SIM.OVL 23, `0x2EC6F` | Scenario init/switch arm | `internal_helper` |
| `scenario_arm_ovl23_2ec87` | `ovl23_2EC87` | SIM.OVL 23, `0x2EC87` | Scenario init/switch arm | `internal_helper` |
| `prng_next_06ea1` | `fn_06EA1` | `068B:05F1` / `0x06EA1` | Bounded random helper mutating the 5-word PRNG state (`prng_state` / chunk 11) | `observe_only` |
| `game_old_int08_vector` | data | `1692:011D` / `0x16A3D` dword | Old timer vector chained by `fn_16F10` | data |
| `game_timer_ticks` | data | `1692:0121` / `0x16A41` word | Unconditional tick counter | data |
| `game_timer_enable_flag` | data | `1692:0126` / `0x16A46` byte | Bit0 gates `0127/0129` increment | data |
| `game_timer_tick_lo`, `game_timer_tick_hi` | data | `1692:0127` / `0129` words | Gated tick counter pair | data |
| `game_timer_reentrancy` | data | `1692:0136` / `0x16A56` byte | Alternate-stack/reentrancy guard | data |
| `main_loop` | `fn_0D850` | `0D85:0000` / `0x0D850` | Main loop: when a planet is running and not paused, run one simulation step (fn_0D93F), then call ui_event_loop until elapsed_ticks_due reports the next step. | `observe_only` |
| `sim_state_words_set` | `fn_037C3` | `0357:0253` / `0x037C3` | Set 12 words at 6EC9 in the segment named by DS:C408 to 1, for a new or changed simulation state. | `observe_only` |
| `elapsed_ticks_due` | `fn_1AF13` | `1A60:0913` / `0x1AF13` | Return 1 and store the current game timer in *saved when at least delay ticks have passed (or the timer went backwards); otherwise return 0. | `safe_hook` |
| `sim_periodic_step` | `ovl27_2F5D0` | `2F5D:0000` / `0x2F5D0` | Run the SIM.OVL periodic update helpers, using step mod 16 and the activity table at DGROUP:00AE to pick which layer scans run. | `observe_only` |
| `sim_cell_chain_scan` | `ovl27_2FA98` | `2F5D:04C8` / `0x2FA98` | Clear bit 3 of the 128x64 word grid at 3B2D:76E1, then start sim_cell_chain_step on each active unvisited cell. | `observe_only` |
| `sim_cell_chain_step` | `ovl27_2FE6E` | `2F5D:089E` / `0x2FE6E` | Mark a cell, follow one neighbor direction recursively, and merge low-5-bit elevations in the primary grid on unwind. | `safe_hook` |
| `sim_step` | `fn_0D93F` | `0D85:00EF` / `0x0D93F` | Run one simulation step: increment sim_step_counter, run the notice selector, then dispatch on scenario_selector_word to one of five step functions. | `safe_hook` |
| `sim_geologic_step` | `ovl18_2D9C0` | `2D9C:0000` / `0x2D9C0` | Step for selector 1: advance 7,500,000 years, then run one arm of a 20-step schedule. | `safe_hook` |
| `sim_evolution_step` | `ovl19_2D9C0` | `2D9C:0000` / `0x2D9C0` | Step for selector 2: advance 250,000 years, then run one arm of an 18-step schedule. | `safe_hook` |
| `sim_civilized_step` | `ovl20_2D9C0` | `2D9C:0000` / `0x2D9C0` | Step for selector 3: advance 10 years, sweep a quarter of the cells for civilization, and run a climate stage on odd steps of a 16-step schedule. | `safe_hook` |
| `sim_technology_step` | `ovl21_2D9C0` | `2D9C:0000` / `0x2D9C0` | Step for selectors 4 and 6: advance a tenth of a year, sweep a quarter of the cells for civilization, and run a climate stage on even steps of a 16-step schedule. | `safe_hook` |
| `sim_daisyworld_step` | `ovl22_2D9C0` | `2D9C:0000` / `0x2D9C0` | Step for selector 5: advance 250,000 years, sweep a quarter of the cells, and update temperature on odd steps. | `safe_hook` |
| `climate_air_temperature_update` | `ovl27_3121C` | `3121:000C` / `0x3121C` | Recompute the air temperature layer (chunk 7) and store the mean air and sea temperatures. | `observe_only` |
| `climate_air_temperature_update_tech` | `ovl27_31483` | `3121:0273` / `0x31483` | Technology-step version of climate_air_temperature_update, with an extra slow oscillation at DGROUP:05CA. | `observe_only` |
| `climate_heat_transport_update` | `ovl27_3192F` | `3121:071F` / `0x3192F` | Move sea temperature (chunk 3) by 4 toward air temperature on ocean cells, zero it on land, then carry air temperature (chunk 7) along the air currents. | `observe_only` |
| `climate_air_currents_update` | `ovl27_31AAA` | `3121:089A` / `0x31AAA` | Every second call, rebuild the air current directions (chunk 9) from neighboring air temperatures. | `observe_only` |
| `climate_ocean_currents_update` | `ovl27_31C18` | `3121:0A08` / `0x31C18` | When the terrain dirty flag (chunk 19) is set, rebuild the ocean current directions (chunk 4) from sea depth. | `observe_only` |
| `climate_rainfall_update` | `ovl27_31F91` | `3121:0D81` / `0x31F91` | Recompute the rainfall layer (chunk 8) from sea temperature, air currents, land count and the rainfall parameter, and store its mean. | `safe_hook` |
| `climate_latitude_bands_reset` | `ovl18_2DCE7` | `2D9C:0327` / `0x2DCE7` | Refill sea temperature, air temperature and rainfall with latitude bands from the parameters and planet age. | `observe_only` |
| `daisyworld_temperature_update` | `ovl22_2E10A` | `2D9C:074A` / `0x2E10A` | Recompute air and sea temperature from latitude, planet age, the solar parameter and each cell's class. | `observe_only` |
| `evolution_cell_pass` | `ovl19_2DB85` | `2D9C:01C5` / `0x2DB85` | Visit every other row and column: classify the biome, update life, and count biomes and civilization classes. | `observe_only` |
| `geologic_life_pass` | `ovl18_2DA75` | `2D9C:00B5` / `0x2DA75` | Update life on half of the cells; argument 1 also samples history. Before life exists, look for a place to start it. | `observe_only` |
| `cell_biome_classify` | `fn_00BDE` | `00BD:000E` / `0x00BDE` | Pick a cell's biome from its air temperature, rainfall and height above sea level, or detect frozen ocean. | `safe_hook` |
| `cell_life_update` | `fn_023CE` | `023C:000E` / `0x023CE` | Update the life byte of one cell (chunk 2) and count its class in chunk 36. | `safe_hook` |
| `cell_life_update_geologic` | `fn_0278B` | `023C:03CB` / `0x0278B` | Geologic-step version of cell_life_update. | `safe_hook` |
| `planet_history_update` | `fn_00000` | `0000:0000` / `0x00000` | Update the atmosphere, sample every history graph row, and roll the per-class counters. | `safe_hook` |
| `atmosphere_gas_update` | `fn_007E8` | `0000:07E8` / `0x007E8` | Update the six gas amounts (chunk 49), their total (chunk 50) and the rainfall offset (chunk 34). | `observe_only` |
| `ice_sea_level_offset_update` | `fn_00AFB` | `0000:0AFB` / `0x00AFB` | Set the sea level offset (chunk 31) to +1, 0 or -1 from the frozen ocean count (chunk 30), then clear the count. | `observe_only` |
| `map_event_start` | `fn_00F08` | `00F0:0008` / `0x00F08` | Start an event on a coarse cell when none is active there: store type*16+4 in chunk 6, apply its first effect and play its sound. | `safe_hook` |
| `map_events_update` | `fn_0194F` | `00F0:0A4F` / `0x0194F` | Advance every active map event in chunk 6: move or age it and apply its effect to terrain, life, rainfall, temperature or gases. | `safe_hook` |
| `terraform_complete_check` | `fn_02311` | `0205:02C1` / `0x02311` | On selector 6, switch to selector 3 or 4 once BioMass exceeds 25,000 and Population exceeds 1,000. | `observe_only` |
| `advisor_notice_show` | `fn_022D1` | `0205:0281` / `0x022D1` | Show one notice from the far-pointer table at 3B2D:EBB1. | `safe_hook` |
| `notice_picture_box` | `fn_11992` | `1199:0002` / `0x11992` | Show a picture with a name and a text, such as a life-form that has evolved. Does nothing while Messages (5169:1390) is off. | `safe_hook` |
| `technology_advance_box` | `fn_11A4F` | `1199:00BF` / `0x11A4F` | Show the Technology Advances box. Does nothing while Messages (5169:1390) is off. | `safe_hook` |
| `notice_text_box` | `fn_11C88` | `1199:02F8` / `0x11C88` | Show three lines of text, such as the collapse of a civilization. | `safe_hook` |
| `story_page_show` | `fn_11FA4` | `1199:0614` / `0x11FA4` | Show a story page: the title is text n and the body texts n+1 to n+5 of the far pointer table at offset FD26 in the segment held at 5169:C78C. Ignores the Messages option. | `safe_hook` |
| `war_box` | `fn_12152` | `1199:07C2` / `0x12152` | Show that a World War or Nuclear War begins or ends. Does nothing while Messages (5169:1390) is off. | `safe_hook` |
| `timescale_to_evolution` | `ovl23_2E5FE` | `2E55:00AE` / `0x2E5FE` | Set selector 2 and restart the step counter. | `safe_hook` |
| `timescale_to_civilized` | `ovl23_2E720` | `2E55:01D0` / `0x2E720` | Set selector 3, set Population to 1 and restart the step counter. | `safe_hook` |
| `timescale_to_technology` | `ovl23_2E925` | `2E55:03D5` / `0x2E925` | Set selector 4. | `safe_hook` |
| `timescale_to_geologic` | `ovl23_2E97A` | `2E55:042A` / `0x2E97A` | Set selector 1 after an extinction and remove advanced life. | `safe_hook` |
| `fuel_reserve_update` | `ovl27_2F6C6` | `2F5D:00F6` / `0x2F6C6` | Add BioMass / 4 to the Fossils reserve and the land count to the Atomic reserve, then multiply both by 31/32. | `observe_only` |
| `omega_readout_refresh` | `fn_055DD` | `054B:012D` / `0x055DD` | Redraw the available OMEGA energy text when its window is visible. | `safe_hook` |
| `sim_yield_to_ui` | `fn_04C51` | `048D:0381` / `0x04C51` | When at least 2 timer ticks have passed, run ui_event_loop in the middle of a simulation stage. | `observe_only` |
| `sim_step_counter` | data | `5169:0AC0` / `0x52150` word | Simulation step counter (save chunk 24); each step function takes it modulo its schedule length. | data |
| `map_event_counts` | data | `3B2D:B6E6` / `0x469B6` word_array | Number of active map events per type; rebuilt by map_events_update. | data |
| `map_event_names` | data | `3B2D:FE82` / `0x4B152` table | Far pointers to the names of map event types 0..15. | data |
| `mean_rainfall` | data | `3B2D:05F0` / `0x3B8C0` dword | Mean of the rainfall layer; feeds the Rainfall graph row. | data |
| `mean_sea_temperature` | data | `3B2D:05F4` / `0x3B8C4` dword | Mean of the sea temperature layer; feeds the Sea Temperature graph row. | data |
| `mean_air_temperature` | data | `3B2D:05F8` / `0x3B8C8` dword | Mean of the air temperature layer; feeds the Air Temperature graph row. | data |
| `rainfall_param` | data | `3B2D:FCEB` / `0x4AFBB` word | Rainfall parameter (save chunk 74), copied from planet parameter word 14. | data |
| `solar_param` | data | `3B2D:ECE3` / `0x49FB3` word | Heat input parameter (save chunk 70), copied from planet parameter word 10; higher values raise air and sea temperature. | data |
| `speed_mode` | data | `5169:0D32` / `0x523C2` word | Speed: 0 Fast, 1 Moderate, 2 Slow, 3 Pause; the host adds 4 Ultra Fast and 5 Uncapped. | data |
| `sim_pause_flag` | data | `5169:0D23` / `0x523B3` byte | 1 while paused; main_loop skips simulation steps. | data |
| `speed_delay_table` | data | `5169:1C72` / `0x53302` word array | Game timer ticks per simulation step, indexed by speed_mode: 3, 20, 50, 80, 200. | data |
| `relative_date_flag` | data | `5169:1B54` / `0x531E4` byte | 1 for Relative Date, 0 for Absolute Date. | data |

**Host simulation/timer hook:** `timer_irq_poll` (`runtime16.c`, `safe_hook`)
dispatches guest INT 08h at 18.2 Hz from `recomp_enter`, guarded by
`g_timer_irq_busy` and scaled by `SIMEARTH_TIME_SCALE`.  The chain is
sound mode ISR (`fn_23103` etc.) → old vector saved in `CS:000A` (`fn_16F10`)
→ old built-in `F000:E008`.  `int08_timer_hook` runs on its own alternate
stack `DS:95B2` while updating game state, saving/restoring `SS:SP` at
`CS:0131/0133`.

**Speed/date controls and host-added Ultra Fast/Uncapped:** full reverse-engineering
notes, memory tables, command ids and host hook details are in
[MENU_SPEED.md](MENU_SPEED.md).  Summary: the main loop `fn_0D850`
(`0D85:...`) reads the speed mode word `DGROUP:0D32` (`0` Fast, `1` Moderate,
`2` Slow, `3` Pause), the pause byte `DGROUP:0D23` (`1` = paused), and the
timer delay table `DGROUP:1C72` (`03 00 14 00 32 00 50 00 C8 00` = 3, 20, 50,
80, 200 game ticks; entry 4 is unused by the original menu).  Timer ticks come
from `fn_16ECB` (`1692:05AB`, returning `CS:0127/0129`); `fn_1AF13`
(`1A60:0913`) compares the current 32-bit tick count against the saved tick
plus delay and reports when a simulation step is due.  Speed menu strings are
loaded by `fn_0C770` into heap memory pointed to by `DGROUP:A394`; root entry
6 (`root+0x18`) is the Speed submenu far-pointer table.  Menu command ids are
packed as `((menu_index-1)<<4)|item_index`, so with the original Speed menu
(menu index 6) Fast..Pause are commands `0x50..0x53`, `--` `0x54`, Relative
`0x55`, Absolute `0x56`.  `fn_0BBB5` dispatches commands through the jump
table at `0BA9:0152`; `fn_0BA90` (and its per-screen copies) refreshes check
marks by calling `fn_0CDC8(cmd, 0x10|0x20)` for `0x50..0x53`, where `0x10`
prefixes the selected item string.  The host extension in `runtime16.c`
rebuilds the Speed pointer table in unused high conventional memory
(`E000:0`), inserts `" Uncapped"` and `" Ultra Fast"` at the top (indices
0/1, new commands `0x50`/`0x51`) so speed options are displayed
fastest-first, and shifts the original Fast..Absolute commands to
`0x52..0x58`.  At `fn_0BBB5` entry Uncapped/Ultra Fast perform their host
speed-code actions and are dispatched as the original separator no-op
`0x54`; shifted commands `0x52..0x58` translate back to `0x50..0x56`.  The
`fn_0CDC8` check-mark hook mirrors all six speed marks (item 0 = speed 5,
item 1 = speed 4, items 2..5 = original speeds 0..3) and translates the
original `0x50..0x53` mark loop to shifted rows `0x52..0x55`; the
`fn_0C867` hook similarly maps Relative/Absolute mark commands `0x55/0x56`
to shifted rows `0x57/0x58`.  Speed code
`4` paces `fn_1AF13` calls from the main loop at 1.5 raw ticks per step
(alternating 1/2-tick gaps) instead of Fast's 3 ticks, i.e. twice Fast's
simulation rate.  Speed code `5` (Uncapped) makes main-loop `fn_1AF13`
always due and bypasses the host idle-throttle sleeps, running the loop at
host speed on the main thread.  The original 18.2 Hz game timer and guest
audio/input timing are unchanged.  Playtest `menu_titles` asserts the
rendered Speed menu row order is Uncapped, Ultra Fast, Fast, Moderate,
Slow, Pause; `uncapped_long_run` runs past 5 billion simulated years and
asserts the periodic SIM.OVL cell-chain recursion `ovl27_2F5D0 ->
ovl27_2FA98 -> ovl27_2FE6E` no longer overflows the guest stack (host
iterative override in `stack_safe_fe6e_enter`, `[STACK]` main-stack headroom
report; details in [MENU_SPEED.md](MENU_SPEED.md)).

**Open questions:** core simulation rules (planet tick, climate/biology/
civilization update functions), exact scenario-arm-to-scenario mapping, and
much of the in-memory planet/UI state layout are not yet mapped.  The save
parameter block and load-time mirrors are covered in section 2.11.
Most overlay functions are uncurated; only verified
entry points above are curated.  Candidate follow-up after a deterministic
seeded New-Planet scenario is available: trace one simulation tick and
document the call tree and state globals in `docs/GUEST_ABI.md`.

### 2.11 Planet parameter block, scenario setup and save-state mirrors (`planet_state`)

| Catalog id | Lifted symbol / data | Location | Role | Safety |
|---|---|---|---|---|
| `new_planet_start_flow` | `fn_0BEF5` | `0BA9:0465` / `0x0BEF5` | Scenario-start flow: copy protection, dirty prompt, scenario selector/parameters, calls `fn_159B9`/`fn_03D4C` | `observe_only` |
| `planet_state_load_sync` | `fn_159B9` | `14BF:0DC9` / `0x159B9` | Rebuilds runtime mirrors/derived chunks from `3B2D:FF97` parameter block | `safe_hook` |
| `scenario_state_init` | `fn_03D4C` | `03D4:000C` / `0x03D4C` | Stores two 32-bit args into `5169:0CFC`/`0CF8`, resets `3B2D:FF26`/`FF3B` | `observe_only` |
| `planet_name_field` | data | `3B2D:FF3D` (`0x4B20D`) 22 B | Planet name copied to/from save header `+0x02` | data |
| `planet_parameter_block` | data | `3B2D:FF97` (`0x4B267`) 40 words | Per-planet parameter block (save chunk 10); fields feed mirrors and derived arrays | data |
| `planet_param_scaled_mirror` | data | `3B2D:EC6D` (`0x49F3D`) 5 words | Derived `2 * words 30..34`; save chunk 82 | data |
| `planet_param_permille_mirror` | data | `3B2D:EC61` (`0x49F31`) 5 words | Derived per-mille weights of words 35..39; save chunk 83 | data |
| `scenario_selector_word` | data | `5169:0ABE` (`0x5214E`) word | Scenario/scene selector (chunk 23; Random=1, Mars=6 observed) | data |
| `world_dirty_flag` | data | `5169:138E` (`0x52A1E`) byte | Unsaved-planet flag (runtime-only; cleared on save/new planet) | data |
| `scenario_grid_reset_2eb49` | `ovl23_2EB49` | SIM.OVL 23, `2E55:05F9` / `0x2EB49` | Scenario/planet grid initializer: clears primary/byte/coarse arrays and slot tables, fills latitude-like bands | `observe_only` |
| `map_layer_mode_handler` | `fn_063DF` | `054B:0F2F` / `0x063DF` | Map command handler: toggles `DGROUP:0D14` hide-ocean, maps command IDs `0x10..0x15` to `DGROUP:0D16` modes 1..6 | `observe_only` |
| `graph_view_title_setter` | `fn_08888` | `0862:0268` / `0x08888` | Stores graph view index `DGROUP:0D2C`, copies title from `DGROUP:19D6` table into `3B2D:FF65` | `observe_only` |
| `status_panel_render_128c1` | `fn_128C1` | `1239:0531` / `0x128C1` | Status panel text renderer (BioMass/Population/tech/life labels and cached values) | `observe_only` |
| `scenario_tick_state_init` | `ovl27_3015C` | SIM.OVL 27, `0x3015C` | Initializes chunk 48 table row and chunks 84..89 from scenario argument; sets map tile base chunk 89 | `observe_only` |
| `scenario_periodic_update` | `ovl27_3029D` | SIM.OVL 27, `0x3029D` | Periodic scenario/civilization update: chunks 20/21 events, counters 51/52/53/58/60, chunks 84..88, history samples | `observe_only` |
| `scenario_cell_event_update` | `ovl27_30C02` | SIM.OVL 27, `0x30C02` | Per-cell event/technology update using chunk1 bits, PRNG rolls and chunks 59/60/62/84..88 | `observe_only` |
| `mean_elevation_update` | `ovl27_300DE` | SIM.OVL 27, `0x300DE` | Recomputes chunk 27 cached mean low-5-bit elevation over 8192 cells with +/-1 hysteresis | `observe_only` |
| `sea_level_recompute` | `ovl27_2FF85` | SIM.OVL 27, `0x2FF85` | Computes chunk39 from chunks38/31/27, copies chunk40, updates chunk1 flags/chunk3/chunk55/chunk19 | `observe_only` |
| `omega_energy_spend` | `ovl26_2E626` | MAP.OVL 26, `0x2E626` | Adds cost to chunk95, compares chunk96 budget, refuses with energy-budget message or returns accepted | `observe_only` |
| `edit_tool_stroke` | `ovl26_2E7CB` | MAP.OVL 26, `0x2E7CB` | One stroke with the selected Edit tool, button down to up; `map_undo.c` wraps it while undo is on ([MAP_UNDO.md](MAP_UNDO.md)) | `observe_only` |
| `edit_raise_cell` | `ovl26_2E550` | MAP.OVL 26, `0x2E550` | Raises one cell one level and clears its life and biome | `observe_only` |
| `edit_lower_cell` | `ovl26_2E5BB` | MAP.OVL 26, `0x2E5BB` | Lowers one cell one level and clears its life and biome | `observe_only` |
| `edit_tool_select` | `fn_10A90` | `10A9:0000` / `0x10A90` | Selects an Edit tool, its item, icon and cost | `observe_only` |
| `scenario_event_notice_select` | `fn_02052` | `0205:0002` / `0x02052` | Selects scenario event/notice index from chunk62/84..88 and counters | `observe_only` |
| `scenario_time_update_format` | `fn_03D96` | `03D4:0056` / `0x03D96` | Advances chunk93/94 clock with 1,000,000 rollover and chunk92 digit; formats date / planet-dead-age message | `observe_only` |
| `history_sample_shift` | `fn_0D9A2` | `0D9A:0002` / `0x0D9A2` | Shifts chunk99 row left, appends scaled/clamped sample, updates chunk98 count | `observe_only` |
| `planet_primary_cell_grid` | data | `3B2D:06BD` (`0x3B98D`) 8192 words | Primary 128x64 per-cell word grid (chunk 1) | data |
| `planet_cell_byte_grid` | data | `3B2D:BF08` (`0x471D8`) 8192 B | 128x64 per-cell byte grid (chunk 2) | data |
| `planet_coarse_grid_4ec2` | data | `3B2D:4EC2` (`0x40192`) 2048 B | 64x32 coarse layer (chunk 3): sea temperature, D16 mode 5 | data |
| `planet_coarse_grid_df08` | data | `3B2D:DF08` (`0x491D8`) 2048 B | 64x32 coarse layer (chunk 4): ocean currents, D16 mode 4 | data |
| `planet_coarse_grid_6ee1` | data | `3B2D:6EE1` (`0x421B1`) 2048 B | 64x32 coarse layer (chunk 5): continental drift, D16 mode 6 | data |
| `planet_coarse_grid_b706` | data | `3B2D:B706` (`0x469D6`) 2048 B | 64x32 coarse layer (chunk 6): map events, map/tool helper state | data |
| `planet_coarse_grid_56c2` | data | `3B2D:56C2` (`0x40992`) 2048 B | 64x32 coarse layer (chunk 7): air temperature, D16 mode 1 | data |
| `planet_coarse_grid_46c2` | data | `3B2D:46C2` (`0x3F992`) 2048 B | 64x32 coarse layer (chunk 8): rainfall, D16 mode 2 | data |
| `planet_coarse_grid_f4eb` | data | `3B2D:F4EB` (`0x4A7BB`) 2048 B | 64x32 coarse layer (chunk 9): air currents, D16 mode 3 | data |
| `map_layer_selector_word` | data | `5169:0D16` (`0x523A6`) word | Current MAP.OVL coarse-layer mode 1..6 (runtime UI state) | data |
| `map_hide_ocean_flag` | data | `5169:0D14` (`0x523A4`) word | Hide-ocean toggle (runtime UI state) | data |
| `sea_level_word` | data | `5169:0ACE` (`0x5215E`) word | Sea-level/elevation threshold (chunk 39) | data |
| `graph_view_index_word` | data | `5169:0D2C` (`0x523BC`) word | Current graph/view index 0..11 (runtime UI state) | data |
| `graph_view_title_table` | data | `5169:19D6` (`0x53066`) 12x4 B | Far-pointer table of view titles (Terrain Map ... Life) | data |
| `map_layer_draw` | `fn_09CA6` | `0862:1686` / `0x09CA6` | Draws the Map window for the current layer | `observe_only` |
| `map_event_icons_draw` | `fn_0928D` | `0862:0C6D` / `0x0928D` | Draws event icons over the Events layer | `observe_only` |
| `map_tiles_draw` | `fn_0F8EA` | `0F51:03DA` / `0x0F8EA` | Copies map tiles to the screen | `observe_only` |
| `map_tables_load` | `fn_08913` | `0862:02F3` / `0x08913` | Color tables and event icons for the display mode | `observe_only` |
| `edit_view_draw` | `fn_0589F` | `054B:03EF` / `0x0589F` | Draws the Edit view; picks the tile function by `edit_compress_flag` | `observe_only` |
| `edit_window_redraw` | `fn_05845` | `054B:0395` / `0x05845` | Redraws the Edit map and the energy readout if the window is open | `observe_only` |
| `map_window_redraw` | `fn_09F95` | `0862:1975` / `0x09F95` | Redraws the Map window's map and the globe if they are open | `observe_only` |
| `edit_view_tile_draw_compressed` | `fn_05CA7` | `054B:07F7` / `0x05CA7` | One Edit view tile standing for 2x2 cells | `observe_only` |
| `edit_view_tiles_update` | `fn_06022` | `054B:0B72` / `0x06022` | One Edit view tile at normal scale | `observe_only` |
| `cell_readout_draw` | `fn_077AE` | `068B:0EFE` / `0x077AE` | Inspect tool's cell popup: every cell value with its unit | `observe_only` |
| `map_tile_height_word` | data | `5169:67E0` (`0x57E70`) 2 B | Map tile height in px | data |
| `edit_view_origin_row_word` | data | `5169:0D2E` (`0x523BE`) 2 B | Edit view left edge, 0..127 | data |
| `edit_view_origin_col_word` | data | `5169:0D30` (`0x523C0`) 2 B | Edit view top edge, 0..63 | data |
| `edit_tile_height_word` | data | `5169:1388` (`0x52A18`) 2 B | Edit tile height in px | data |
| `edit_tile_width_word` | data | `5169:138A` (`0x52A1A`) 2 B | Edit tile width in px | data |
| `map_color_tables` | data | `5169:15EA` (`0x52C7A`) 498 B | Map window fill patterns | data |
| `biome_name_table` | data | `3B2D:FF02` (`0x4B1D2`) 32 B | Biome names | data |
| `life_class_name_table` | data | `3B2D:0644` (`0x3B914`) 64 B | Life class names | data |
| `tech_level_name_table` | data | `3B2D:FE3E` (`0x4B10E`) 32 B | Technology level names | data |
| `map_event_name_table` | data | `3B2D:FE82` (`0x4B152`) 64 B | Map event names | data |
| `sapient_species_name_table` | data | `3B2D:FEC2` (`0x4B192`) 64 B | Singular life class names | data |
| `sapient_species_word` | data | `3B2D:EC5F` (`0x49F2F`) 2 B | Life class of the sapient species | data |
| `terraformer_name_table` | data | `5169:1238` (`0x528C8`) 32 B | Terraformer names | data |
| `map_event_icon_index_table` | data | `5169:1A08` (`0x53098`) 16 B | Icon number per event type | data |
| `map_event_icon_table` | data | `4B2D:1E87` (`0x4D157`) 44 B | Event icon bitmaps | data |
| `prng_state` | data | `5169:0AB4` (`0x52144`) 5 words | PRNG state mutated by `fn_06EA1` (chunk 11) | data |
| `population_counter` | data | `3B2D:05E4` (`0x3B8B4`) dword | Population status counter (chunk 54), printed by `fn_128C1` | data |
| `biomass_counter` | data | `3B2D:05FC` (`0x3B8CC`) dword | BioMass status counter (chunk 56), printed by `fn_128C1` | data |
| `status_slot_table_0694` | data | `3B2D:0694` (`0x3B964`) 16 words | Scenario-reset per-category slot table (chunk 36) | data |
| `grouped_table_0460` | data | `3B2D:0460` (`0x3B730`) 80 words | Scenario-reset 16 slots x 5 16-bit history entries (chunk 37) | data |
| `slot_dword_array_05c8` | data | `3B2D:05C8` (`0x3B898`) 6 dwords | Scenario-reset 32-bit slot array read by fn_10DFC against chunk50 total (chunk 49) | data |
| `sea_level_base_word` | data | `5169:0ACC` (`0x5215C`) word | Signed sea-level base offset/reset seed (chunk 38) | data |
| `sea_level_offset_word` | data | `3B2D:46BE` (`0x3F98E`) word | Signed additive sea-level offset (chunk 31) | data |
| `sea_mean_elevation_word` | data | `3B2D:B6E4` (`0x469B4`) word | Cached mean chunk1 elevation /8192 (chunk 27) | data |
| `displayed_sea_level_word` | data | `5169:0AD0` (`0x52160`) word | Active/displayed sea-level threshold copied from chunk39 or 0xFFFF (chunk 40) | data |
| `terrain_layer_dirty_flag` | data | `3B2D:B6E3` (`0x469B3`) byte | Terrain/coarse-layer dirty flag consumed by ovl27_31C18 (chunk 19) | data |
| `land_cell_count` | data | `3B2D:05A2` (`0x3B872`) dword | Land-cell count 0..8192 above active sea level (chunk 55) | data |
| `fossils_counter` | data | `3B2D:05EC` (`0x3B8BC`) dword | Fossils series counter sampled to history row 12 (chunk 51) | data |
| `atomic_fuel_counter` | data | `3B2D:05E8` (`0x3B8B8`) dword | Atomic fuel series counter sampled to history row 13 (chunk 52) | data |
| `food_counter` | data | `3B2D:05E0` (`0x3B8B0`) dword | Food series counter computed in ovl27_3029D and sampled to row 14 (chunk 53) | data |
| `scenario_id_word` | data | `5169:0CF4` (`0x52384`) word | Scenario ID word 4..11 observed for Random/Aquarium/Stag/Earth/Daisy/Mars/Venus (chunk 90) | data |
| `new_planet_mode` | data | `5169:0CF6` (`0x52386`) word | Mode chosen in New Planet, 0..3 (chunk 91) | data |
| `scenario_time_digit` | data | `3B2D:FF26` (`0x4B1F6`) word | Clock sub-digit 0..9 with carry into chunk93 (chunk 92) | data |
| `scenario_time_fraction` | data | `5169:0CF8` (`0x52388`) dword | Clock fractional accumulator with 1,000,000 rollover into chunk94 (chunk 93) | data |
| `scenario_time_age` | data | `5169:0CFC` (`0x5238C`) dword | Clock whole-age/time counter; >10000 triggers planet-dead-of-old-age (chunk 94) | data |
| `omega_energy_used` | data | `5169:0D00` (`0x52390`) dword | OMEGA energy spent/accumulated counter (chunk 95) | data |
| `omega_energy_budget` | data | `5169:0D04` (`0x52394`) dword | OMEGA energy budget/cap 0xFFFF/5000/2000 (chunk 96) | data |
| `edit_tool_word` | data | `5169:138C` word | Selected Edit tool: 4 place, 5 altitude, 6 event, 7 move, 8 paint, 9 examine | data |
| `edit_tool_item_word` | data | `5169:0D2A` word | What the tool places, starts or paints | data |
| `edit_tool_icon_word` | data | `5169:0D1A` word | Tool icon; 8E raises, 8F lowers | data |
| `edit_tool_cost_word` | data | `5169:0D18` word | Energy per stroke | data |
| `history_sample_count` | data | `4B2D:1F2B` (`0x4D1FB`) word | Signed history sample count/window, at most 31 (chunk 98) | data |
| `history_sample_buffer` | data | `3B2D:E731` (`0x49A01`) 576 words | 18x32 history sample buffer with row shift/scale (chunk 99) | data |
| `history_category_rows` | data | `5169:1D34` (`0x533C4`) 15 words | Category->history row mapping table for graph labels | data |

Detailed layout tables, source->destination transforms and the verified
derived-array equations are in [GUEST_ABI.md](GUEST_ABI.md) section 2A and
[SAVE_FORMAT.md](SAVE_FORMAT.md) section 3.  Chunks 63..83 mirrors, the
sea-level formula, history buffer mapping, scenario clock, OMEGA energy and
status/history counters are validated by `tools/save_format.py` and
`tools/check_symbols.py`; individual parameter units, chunks 25/47, header
opaque bytes and several flag/counter identities remain explicitly unclassified.
Current catalog counts are in [STATUS.md](STATUS.md#current-numbers).

## 3. Host hook points (safe extension boundaries)

These are **existing host runtime boundaries**, not lifted functions.  The
catalog lists them under `[[host_hooks]]`; `tools/check_symbols.py` verifies
that each named symbol still appears in the given source file.  All are
`safe_hook` seams now wired to the default-off opt-in extension layer
`src/recomp/enhancements.c/.h` (see [ENHANCEMENTS.md](ENHANCEMENTS.md));
default-off behavior and save output are unchanged.

| Host symbol | File | Module | Purpose |
|---|---|---|---|
| `recomp_enter` | `src/recomp/runtime16.c` | system_dos | Per-lifted-function entry boundary; UI/keyboard/timer polls, built-in guest hooks (menu, copy protection, file dialogs, speed, stack-safe scan), then enhancement hooks |
| `overlay_load` | `src/recomp/runtime16.c` | overlay | Generated thunk target; loads/relocates `.OVL` section |
| `runtime_dispatch_builtin` | `src/recomp/runtime16.c` | system_dos | Intercepts built-in old ROM vectors (`F000:E0xx`) during dispatch |
| `int_handler` | `src/recomp/runtime16.c` | system_dos | Software `INT nn` dispatch (virtual IVT / built-ins) |
| `dos_int21_impl` | `src/recomp/runtime16.c` | system_dos | INT 21h DOS services and file/delete isolation |
| `bios_int10_impl` | `src/recomp/runtime16.c` | video | INT 10h mode/chargen/cursor/palette services |
| `bios_int16_impl` | `src/recomp/runtime16.c` | input | INT 16h read/peek/shift from BDA ring |
| `mouse_int33_impl` | `src/recomp/runtime16.c` | input | INT 33h mouse services and event handler registration |
| `mouse_poll_callbacks` | `src/recomp/runtime16.c` | input | Delivers mouse events to registered INT 33h user handler |
| `keyboard_irq_poll` | `src/recomp/runtime16.c` | input | Injects queued keys as INT 09h make/break IRQs |
| `timer_irq_poll` | `src/recomp/runtime16.c` | simulation | Dispatches INT 08h timer ticks (18.2 Hz) |
| `port_in8` / `port_out8` | `src/recomp/runtime16.c` | system_dos | x86 port I/O routers (video/audio/keyboard/PIT/PIC) |
| `audio_sound_port_in8` / `audio_sound_port_out8` | `src/recomp/audio.c` | audio | OPL2/AY/SN76489 port models + ordered synth event queue |
| `audio_set_speaker` | `src/recomp/audio.c` | audio | Mode I PC-speaker square-wave update |
| `recomp_mem_read8` / `recomp_mem_write8` | `src/recomp/video.c` | video | Planar/linear video memory hooks (latches/planes/modes) |
| `video_port_in8` / `video_port_out8` | `src/recomp/video.c` | video | EGA/VGA/Tandy/Hercules/CGA register model |
| `video_snapshot` | `src/recomp/video.c` | video | Host BMP snapshot rendering |
| `sim_validate_resources` | `src/recomp/runtime16.c` | config | Pre-boot config/overlay/resource validation |

Host hook notes:

- `recomp_enter` is called extremely often; any named-symbol observation hook
  there must be cheap and must not clobber guest state.  Existing copy-protect
  behavior is the template for exact-entry hooks.
- Prefer host boundaries (DOS/BIOS/video/port/audio) over guest internal
  helpers for new behavior; guest entry hooks should observe names from the
  catalog and stay default-inert.
- Generated `recomp_symbols.h/.c` metadata now provides named constants and
  lookup for curated entries (see the intro); the opt-in enhancement layer
  (`src/recomp/enhancements.c/.h`) resolves named guest-function hook targets
  through that metadata and uses `RECOMP_ENTER` skip semantics for overrides
  (no generated hook wrappers or hand-edited generated C).  See
  [ENHANCEMENTS.md](ENHANCEMENTS.md).

## 4. Safe hook points vs internal helpers (cheat sheet)

- **Safe observe/wrap guest entries:** `fn_2A0EF` (`mz_entry`), `fn_24456`
  (`crt_startup`), `fn_2A132` (`overlay_manager_init`), `fn_03BD3`
  (`config_file_parser`), `fn_037E4` (`cmdline_parser`), `fn_261CC`
  (`copyprotect_answer_compare`), `fn_24ED8` (`ui_quit_command`), `fn_16F10`
  (`int08_timer_hook`), `fn_1703A` (`int09_keyboard_hook`), `fn_16DA3`
  (`mouse_event_callback`), `fn_23780` (`audio_play_start`), `fn_23015`
  (`audio_mode_reset`), `fn_23650` (`audio_mode_init`), all four sound timer
  ISRs (`fn_23103`, `fn_23226`, `fn_23388`, `fn_234D0`), `fn_2391A`
  (`adlib_detect_init`).
- **Observe only (contract thin):** copy-protect question builder, UI
  handlers/tab/diagram/cursor, right-panel buttons, display driver entries
  (`ovl00`, `ovl01`, `ovl03`, `ovl11`–`ovl17`), snapshot/PCX helpers,
  `fn_122BB` wildcard match, DOS delete/find wrappers, sound probe/channel
  helpers.
- **Internal helpers (do not hook independently):** `_chkstk`, heap/PSP CRT
  helpers, overlay-manager continuation/helper, scancode table/disable/reset
  helpers, OPL register write/note mapper/status-read helper, Covox/AY
  register/probe/reset helpers, `cli/sti/out16` helpers, `far_strrchr`,
  `fn_24A26` cleanup arm, scenario switch arms, snapshot tail arm.
- **Host boundaries:** section 3 above are the safest extension seams.

## 5. Open questions and next Phase 6.1 work

Catalog `[[open_questions]]` entries mirror these:

1. **Save chunk field semantics (writer/loader + state roles isolated):** the
   main save/load/snapshot functions, header/table layout, planet parameter
   block and chunks 63..83 mirrors, primary/byte/coarse grid geometry + D16
   layer mapping, sea-level derivation (chunks 38/31/27/39/40), PRNG state,
   scenario clock/ID/mode (chunks 90..94), OMEGA energy (95/96), history
   buffer/count and category mapping (98/99 + DGROUP:1D34), history-series
   counters (51..57), event flags/counters/tables (20..22, 36/37, 49/50,
   58..62, 84..89), last-edit coordinates (41..46) and Population/BioMass/land
   counters are documented; exact units/identities of parameter words,
   chunks 25/47, coarse-layer physical identities, per-cell bitfields, slot
   labels and many flag meanings remain unclassified and must be preserved
   byte-for-byte.
2. **Planet/UI/save in-memory layout (partial):** the
   3B2D/4B2D/DGROUP segment roles, save anchors, parameter mirrors, 128x64 and
   64x32 grid indexing, DGROUP:0D14/0D16/0D2C display state and view-title
   table are mapped; full climate/biology/civ structs, per-cell bitfield
   meanings and UI widget state remain open.
3. **UI/scenario seed mapping**: exact semantics and arm-to-scenario mapping
   for remaining address-only seeds (`0BCC4`, `023CE`, `0D989..0D99B`,
   `2EC56/2EC6F/2EC87`, etc.) before naming them; `new_planet_start_flow` is
   curated at a high level only.
4. **Overlay manager internals**: full command branches/table field meanings
   of `fn_29976`/`fn_299AD` helpers; host `overlay_load` already owns loading,
   so this is only needed for deeper overlay-manager instrumentation.
5. **Lift metadata emission (implemented):** `tools/lift_simearth.py` validates
   the catalog and emits `recomp_symbols.h/.c` (stable constants + module/
   symbol metadata lookup API) into `src/recomp/gen/`; runtime code refers to
   generated constants rather than literals, and `tools/check_symbols.py`
   validates the emitted metadata, runtime-referenced symbols, save-format
   contract and docs reference drift (`--selftest` negative cases).
6. **Opt-in hook layer / pilot enhancements (implemented) / drift checks:** 
   `src/recomp/enhancements.c/.h` and `docs/ENHANCEMENTS.md` implement the
   default-off typed hook layer plus `guest-trace` and `mute-focus` pilot
   features; `tools/check_docs.py` adds docs drift checks with
   `--selftest`; deeper catalog/serializer layouts remain.

## 6. Catalog coverage snapshot

Run `py -3.14 tools/check_symbols.py` for live counts (validated against the
current lift).  Current curated set covers bootstrap/CRT, overlay
manager/thunks/descriptors, config/CLI, DOS/CRT helpers, virtual IVT/BDA and
game timer/keyboard globals, display drivers and video HAL, keyboard/mouse/cursor,
all four audio timer ISRs plus init/probe helpers and sound globals, copy
protection/New Planet/UI helpers, save/load/snapshot writers/readers/helpers,
planet parameter block and load-time mirror globals (chunks 63..83), grid/layer
geometry, map-layer selector, sea-level derivation and land count, PRNG state,
scenario clock/ID/mode/OMEGA energy, history buffer/category mapping and
series counters, status counters and simulation timer/scenario/event update
arms.  It deliberately leaves speculative blanket naming of the remaining
lifted functions (especially GLOBE.OVL and most SIM.OVL/MAP.OVL
internals) and the explicitly open save field meanings to evidence-driven
follow-up.
