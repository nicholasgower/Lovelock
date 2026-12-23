# Guest ABI and memory contract

This document records the lifted 16-bit guest ABI as implemented by the host
runtime at the Phase 6.1 documentation-contract baseline.  It is derived from
`src/recomp/cpu.h`, `src/recomp/runtime16.c`, `src/recomp/video.c`,
`src/recomp/audio.c`, `src/main.c`, the generated lift in
`src/recomp/gen/` (`tools/lift_simearth.py`), and the observed startup/runtime
behaviour documented in `docs/ANATOMY.md`, `docs/LIFT.md`, `docs/IRQ.md` and
`docs/VIDEO.md`.  The save/load file contract is in
[`docs/SAVE_FORMAT.md`](SAVE_FORMAT.md).

Addresses are linear guest addresses unless written `SSSS:OOOO`.  The guest
image is the 1990 DOS release of SimEarth; checksum/version differences between
EXE revisions can move addresses and shrink/extend the symbolic lift.

## 1. CPU state model

`CPU` (`src/recomp/cpu.h`) is a single struct passed by pointer to every lifted
function (`void fn_XXXXX(CPU *cpu)`; overlay bodies are named
`ovlNN_XXXXX(CPU *cpu)`):

| Field | Meaning |
|-------|---------|
| `ax..dx`, `al/ah` etc. | 16-bit general registers with low/high byte aliases (and 32-bit union aliases `eax..edx`). |
| `si/di/bp/sp` (`esi/edi/ebp/esp`) | 16-bit index/pointer registers with 32-bit operand-size aliases; `sp` is a 16-bit offset into `ss` and wraps as such for 16-bit stack ops. |
| `cs`, `ds`, `es`, `ss`, `fs`, `gs` | Real-mode segment registers.  `fs/gs` exist for the 386 prefix decoder; the DOS game does not rely on protected-mode selectors. |
| `ip` | Decoder/entry offset used for diagnostics.  Generated C does **not** update `ip` on every instruction; it is set on divide-error faults and is stale during normal execution. |
| `flags` | x86 flags using `FLAG_CF/PF/AF/ZF/SF/TF/IF/DF/OF` masks (`cpu.h`).  Bit 1 is kept set in `pushf`/initial state; arithmetic helpers update flags exactly. |
| `mem` | Pointer to the host flat guest-memory allocation (`MEM_SIZE = 1 MB + 64 KB`). |
| `dir` | Unused legacy field; string operations consume `FLAG_DF` through `df(cpu)`. |
| `halted` | Set by HLT / DOS terminate paths; checked by polling loops to stop dispatch. |
| `ret_ip` | Offset popped by a lifted `iret` (see IRQ section). |

`cpu_init()` zeroes the struct and sets `flags = 0x0002`.  `cpu_alloc_mem()`
`calloc`s `MEM_SIZE` bytes.  Segment:offset translation is
`SEG_OFF(seg, off) = (uint16_t(seg) << 4) + uint16_t(off)`; there is no A20
mask, and the extra 64 KB of backing store absorbs offsets that cross the
nominal 1 MB boundary.  Byte/word/dword helpers (`mem_read8/16/32`,
`mem_write8/16/32`, `ds_read*`) wrap the 16-bit offset per byte, so a word or
dword access at `0xFFFF` wraps within the 64 KB segment rather than crossing
into the next segment.  `ADDR32`/`mem_*_32` truncate 32-bit `[edi]`-style
addresses to 16 bits as a 16-bit real-mode segment would.

### Memory hooks

All official builds define `RECOMP_MEM_HOOK` and `RECOMP_TRACE`
(`CMakeLists.txt`; `scripts/build.ps1`).  With `RECOMP_MEM_HOOK`, every
`mem_read8`/`mem_write8` goes through:

```c
int recomp_mem_read8(CPU *cpu, uint32_t addr, uint8_t *out);  /* 1 = handled */
int recomp_mem_write8(CPU *cpu, uint32_t addr, uint8_t val);   /* 1 = handled */
```

implemented in `src/recomp/video.c`:

1. `lowmem_read8` / `lowmem_write8` handle `addr < 0x500` through the separate
   0x500-byte `g_low[]` backing store (virtual IVT `0x000..0x3FF` and BDA
   `0x400..0x4FF`).
2. Addresses in the VGA window (`0xA0000 <= addr < 0xB0000`) are handled by
   the video model when the active display mode is planar; chained/linear modes
   fall back to flat `cpu->mem`.
3. Everything else reads/writes `cpu->mem[addr]` directly.

Important consequence: for low memory and planar VGA, **raw host access to
`cpu->mem[addr]` bypasses the guest-visible device**.  Use
`lowmem_read8`/`lowmem_write8` or the `mem_*` helpers for guest-visible state.
`mem_read16`/`write16` under the hook decompose into two byte hook calls.
Direct host reads of `cpu->mem` are still useful for inspecting normal RAM.

## 2. Guest memory map and ownership

| Linear range | Owner / contents |
|--------------|------------------|
| `0x00000..0x004FF` | **Virtualized by host** (`g_low`): 256-entry IVT + BDA; `cpu->mem` bytes there are the original MZ image and are not guest-visible through `mem_*`. |
| `0x00000..0x5E149` | Original MZ image loaded flat at linear 0 from file offset `0x5200` (385,354 bytes): resident code, data/strings, overlay-manager descriptors, CRT data/BSS, resident thunks.  File `e_cparhdr = 0x520`, 5,115 relocations validated but zero-adjusted because load segment is 0. |
| `0x29D90..0x2A811` | Overlay descriptor block in segment `0x29D9` (`OVL_DESC_SEG`): count at `0x29D9:089E` (linear `0x2A62E`), 16-byte descriptors from `0x29D9:08A2` (linear `0x2A632`), 30 slots / 29 active (through `0x2A811`). |
| `0x2AA14..0x2AD20` | 78 ten-byte resident overlay thunks; lifted as `overlay_load(cpu, idx); ovlNN_XXXXX(cpu);`. |
| `0x2AD20..0x321C0` | Overlay load window (zero in the EXE image).  `overlay_load()` copies a section's code here at `seg*16`, zero-pads short tails, and records the active overlay for the segment range.  Overlays sharing a base segment overwrite each other. |
| `0x321C0..0x5168F` | Resident initialized data/structures and large BSS/zero gaps (see `docs/ANATOMY.md`). |
| `0x51690..0x6168F` | `DGROUP = 0x5169` (64 KB): initialized globals, strings, save header template at `DGROUP:6B5C` (linear `0x581EC`), save chunk table at `DGROUP:6BDC` (linear `0x5826C`, terminator `DGROUP:6EFC`). |
| `0x3B98D..0x4D1FB` | Far data segment `0x3B2D` (base `0x3B2D0`) holding long-lived simulation/planet state: the bulk of save chunks (`3B2D:0500..FF97`), plus one word in segment `0x4B2D` (`4B2D:1F2B`, linear `0x4D1FB`). |
| Stack | Initial `SS:SP = 0x5E8D:0x1400`, top linear `0x5FCD0`; grows downward.  Startup may switch stacks only if `29D9:0894` is nonzero (it is zero in the reference image). |
| `0x5FD00..0x9FFFF` | DOS far-heap allocation region handed out by INT 21h `48h` from `g_alloc_next = 0x5FD0` up to `TOP_SEG = 0xA000`; CRT allocates from it during startup. |
| `0xA0000..0xAFFFF` | VGA/EGA aperture at `A000:0000`; planar modes are modelled in four host planes (`video.c`), other modes use flat `cpu->mem` or banked host models. |
| `0xC0000..0xC2FFF` | Embedded IBM VGA ROM font tables (8x16 at `C000:0000`, 8x14 at `C100:0000`, 8x8 at `C200:0000`) exposed via `INT 10h AH=11h AL=30h`. |
| `0xF0000..0xF03FF` | Crafted DOS environment block (`ENV_SEG=0xF000`: `COMSPEC`, `PATH`, `PROMPT`, program path). |
| `0xFFF00..0xFFFFF` | PSP at `PSP_SEG=0xFFF0` (`INT 21h/20h` stub, top segment `A000` at `+0x02`, env segment at `+0x2C`, empty command tail at `+0x80`). |

Overlay descriptor sections and fixed base segments in the reference image
(`overlay_load()` loads each index into its base segment; sections sharing a
base overwrite each other and only the last loaded is active):

| Descriptor indices | File | Base segment | Base linear |
|--------------------|------|--------------|-------------|
| 0..3 | `GR.OVL` | `0x2AD2` | `0x2AD20` |
| 4..9 | `GLOBE.OVL` | `0x2C6A` | `0x2C6A0` |
| 10..17 | `MAP.OVL` | `0x2D49` | `0x2D490` |
| 18..22 | `SIM.OVL` | `0x2D9C` | `0x2D9C0` |
| 23, 24..26 | `SIM.OVL`, `MAP.OVL` | `0x2E55` | `0x2E550` |
| 27, 28 | `SIM.OVL`, `MAP.OVL` | `0x2F5D` | `0x2F5D0` |

Resident lifted C lives in the host binary (`src/recomp/gen/`), not in guest
memory; guest writes to resident image addresses can therefore change data seen
by lifted code, but never change executed instructions.  Likewise the raw
overlay code bytes copied into the overlay window are guest-owned data for
relocation/self-inspection; execution dispatches to compiled overlay functions
keyed by `(overlay index, linear address)`, not by fetching those bytes.  The
host generates one dispatch table for resident functions plus one lookup for
the currently active overlay range (`recomp_overlay_active`).

### Ownership summary

- **Host-owned / runtime state:** `CPU` struct, `g_low` IVT/BDA, VGA
  planes/registers/palette, audio synthesis state/ring, DOS file-handle table
  (`MAXFH 40`, handles 5..39), find-first state, platform key/mouse queues,
  overlay descriptor cache/file buffers, and the generated dispatch tables.
  Guest-visible I/O and DOS services are mediated by `runtime16.c`, `video.c`
  and `audio.c`.
- **Guest-owned state:** everything else in `cpu->mem` — PSP/env, stack,
  DGROUP globals, resident data/BSS, DOS heap, overlay window bytes, and the
  `0x3B2D`/`0x4B2D` simulation structures.  Treat this as live game state:
  mutate it only deliberately, at safe boundaries, while preserving fields you
  do not understand.
- **Files/resources:** `SIMEARTH_DIR` game files are read-only inputs resolved
  by `open_game_file()`; writes/deletes are restricted to the process cwd
  (drive/absolute/traversal names are reduced to a cwd basename).  Saves and
  PCX snapshots therefore never overwrite original game files.

### Memory safe for host/enhancement changes

- **Safe to read at any lifted-function entry/exit:** all `cpu->mem`, CPU
  registers/flags, `g_low` via `lowmem_read8`/IVT helpers, video state through
  the video API, DOS/log state.
- **Safe to write (with care):** plain RAM named by the save chunk table and
  documented game globals, new cloned buffers in unused DOS heap space, and
  virtual low memory through `lowmem_write8`/`runtime_set_bda_ticks` (never
  raw `cpu->mem[0..0x4FF]`).  Prefer using `mem_write8/16/32` so hooks stay
  consistent.
- **Do not write casually:** resident/overlay code bytes (no execution effect,
  but may be data tables read by the game), the overlay descriptor table after
  `overlays_parse()` has cached it (edits do not reload descriptors), live
  guest stack frames or PSP/env while the guest is running, VGA memory bytes
  directly in planar modes (write via port/memory API or `video_*`), or the
  host-owned input/audio queues.
- **Persistence:** the authoritative way to save an enhancement's state is to
  update the documented live guest memory/fields and let the guest's own
  Save Planet path write the fixed chunk table, or to write a file with the
  exact `docs/SAVE_FORMAT.md` layout.  Do not change save size/chunk layout or
  header signature for the reference EXE.

### Generated symbol metadata (host-owned, no behavior change)

`tools/lift_simearth.py` validates `analysis/semantic_symbols.toml` against
the lifted resident/overlay entry maps and emits deterministic gitignored
metadata under `src/recomp/gen/`:

- `recomp_symbols.h` — stable `SIMEARTH_SYM_<ID>_LINEAR/SEGMENT/OFFSET/SIZE`
  constants (plus `_OVERLAY`, `_LIFTED_NAME`, `_OVERLAY_NAME` for functions),
  `RECOMP_SYM_ID_*` / `RECOMP_SYM_MODULE_*` enums, `RecompSymbol` /
  `RecompSymbolModule` structs and lookup declarations.
- `recomp_symbols.c` — module and symbol tables plus
  `recomp_symbol_lookup_linear`, `recomp_symbol_lookup_seg_off`,
  `recomp_symbol_lookup_overlay`, `recomp_symbol_lookup_id`,
  `recomp_symbol_module_at`, `recomp_symbol_module_lookup` and
  `recomp_symbol_module_name`.  Lookup is exact; overlay functions can share a
  linear address, so use `recomp_symbol_lookup_overlay(overlay, linear)` when
  the overlay index matters.

`recomp_all.h` includes the header and the generated metadata source compiles
with the lifted chunks.  `runtime16.c` uses the generated constants for the
lifted MZ entry (`29D9:035F`), the overlay descriptor count/table
(`29D9:089E`/`08A2`), and copy-protection identity (caller segment `0x1676` and
lifted compare name `fn_261CC`), plus its game-free selftest asserts the
generated values and copy-protection behavior match the previous literals.
The metadata itself is host-owned declarative state: reading it never touches
guest memory, and `tools/check_symbols.py` (with game-free `--selftest` drift
cases) verifies emitted IDs/addresses/modules/sizes and runtime-referenced
symbols still match the tracked catalog.

## 2A. Planet, UI and save-state layout (verified subset)

This section records the planet/scenario/save in-memory layouts that have been
verified from the lifted writer/reader/setup functions
(`src/recomp/gen/recomp_003.c`, `recomp_005.c`, `recomp_019.c`) and concrete
saves in `work/` (Random World, built-in Mars from DOSBox and the recomp, and
the real-window save).  Unclassified fields are explicitly marked unknown; the
byte layout and `.pla` file offsets are in [`docs/SAVE_FORMAT.md`](SAVE_FORMAT.md).

### Segment roles and segment-alias words

- `DS = 0x5169` (DGROUP) holds configuration/UI globals, the save header
  template at `5169:6B5C`, and the chunk table at `5169:6BDC`.
- `0x3B2D` (base `0x3B2D0`) is the main long-lived **planet/save-state
  segment**: it contains the planet-name field (`FF3D`), the 40-word planet
  parameter block (`FF97..FFE6`), the bulk of save chunks, scenario flags and
  derived mirror arrays.  Most of it is zero/BSS in the EXE and initialized at
  runtime by scenario setup/load.
- `0x4B2D` (base `0x4B2D0`) is an auxiliary far-data segment (one saved word at
  `4B2D:1F2B` = chunk 98; also holds runtime buffers such as `4B2D:5D84`).
- The large-model compiler accesses far data through **segment-alias words**
  stored in DGROUP (`DS:Cxxx`).  Lifted code loads them with `mov es,
  word ds:[Cxxx]`; for example `DS:C792`/`C56E`/`C570`/`C574` hold `0x5169`,
  `DS:C796`/`C798`/`C80C`/`C83E`/`C840` hold `0x3B2D`.  These alias words are
  not themselves save fields; they map C-level segment references to the three
  far data segments above.

### Planet grid geometry and map-layer state

The main planet arrays live in segment `0x3B2D` and are saved as chunks 1..9
(see [SAVE_FORMAT.md](SAVE_FORMAT.md) section 3 and `tools/save_format.py`
`PRIMARY_GRID`/`CELL_BYTE_GRID`/`COARSE_GRID`/`MAP_LAYER_CHUNKS`):

| Location | Shape | Indexing / role |
|----------|-------|-----------------|
| `3B2D:06BD` (chunk 1, 8192 words) | 128x64 primary cell grid | `word[row*64 + col]` (`row` 0..127, `col` 0..63); low 5 bits elevation-like value (1..30 in fresh saves), high-byte bit 7 toggled against sea-level threshold by `ovl27_2FF85`, low-byte bits 5..7 and high-byte bits 0..5 used as flags/category/level fields; reset by `ovl23_2EB49` (`scenario_grid_reset_2eb49`). |
| `3B2D:BF08` (chunk 2, 8192 bytes) | 128x64 per-cell byte grid | same `row*64 + col`; cleared by `ovl23_2EB49`, read/written by map/tool helpers; high nibble recorded as chunk41 (last-edited cell class) and used by model overlays, exact per-byte semantics open. |
| chunks 3..9 (`4EC2, DF08, 6EE1, B706, 56C2, 46C2, F4EB`, each 2048 bytes) | 64x32 coarse byte layers | `byte[(row >> 1)*32 + (col >> 1)]`; chunks 3/4/5/6/7/8/9 are selected by MAP.OVL `DGROUP:0D16` modes 5/4/6/--/1/2/3 respectively (mode 6 -> chunk 6? verified modes: 1->7, 2->8, 3->9, 4->4, 5->3, 6->5; chunk 6 is not a direct D16 input). |
| runtime scratch `3B2D:76E1..B6E0` and `3B2D:ECE9..F4E8` | 128x64 words / 64x32 bytes | **not saved**; cleared/used by `ovl23_2EB49`/`ovl27_31C18`/`ovl23_2E720`. |

`DGROUP:0D16` (`map_layer_selector_word`) stores the active coarse-layer mode
(1..6); `DGROUP:0D14` (`map_hide_ocean_flag`) is the hide-ocean toggle tested by
the MAP.OVL layer decoders (`ovl25_2E977`, `fn_05CA7`, `fn_06022`); `fn_063DF`
updates both from UI commands.  `DGROUP:0D2C` (`graph_view_index_word`) holds
the current graph/view index 0..11; `fn_08888` copies the matching 12-entry
far-pointer title from `DGROUP:19D6` (`graph_view_title_table`: Terrain Map,
Global Events, Continental Drift, empty placeholder, Ocean Temperature, Ocean
Currents, Air Temperature, Rainfall, Air Currents, Civilization, Biomes, Life)
to `3B2D:FF65` and triggers redraw helpers.  `DGROUP:0AB4..0ABD` (`prng_state`,
chunk 11) is the 5-word PRNG state mutated by `fn_06EA1`.

**Verified sea-level derivation:** `ovl27_2FF85` computes chunk39
(`DGROUP:0ACE`) as `clamp(chunk38 + chunk31 + chunk27, 0, 31)` using signed
16-bit inputs: `DGROUP:0ACC` base/seed chunk38, `3B2D:46BE` signed offset
chunk31, and `3B2D:B6E4` cached mean low-5-bit chunk1 elevation chunk27
(computed by `ovl27_300DE` as `sum/8192` with +/-1 hysteresis).  It also copies
chunk39 into displayed chunk40 (`DGROUP:0AD0`) when `DGROUP:0D0C` is nonzero
(`fn_063DF` writes chunk39 or `0xFFFF` sentinel), updates chunk1 high-bit
coast/flag state, refreshes chunk3 from chunk7 bands for flagged cells, counts
land cells into chunk55 (`3B2D:05A2`, 0..8192), and sets dirty flag chunk19
(`3B2D:B6E3`).  All nine concrete saves satisfy the formula and
`chunk40 == chunk39`.

**Verified history buffer:** chunk99 (`3B2D:E731..EBB0`, 576 words) is 18 rows
x 32 words (64-byte row stride) of scaled history samples clamped `0..0xEF`;
`fn_0D9A2`/`fn_0D850` shift a row left and append the new sample, and chunk98
(`4B2D:1F2B`) is the signed sample count/window (reset 31, decremented on row
`0xA`, also below 0 after 31 samples).  `DGROUP:1D34` (`history_category_rows`, 15 words =
`[15,16,17,4,6,7,9,10,11,12,13,14,1,2,3]`) maps graph categories
`CO2, O2, CH4, Sea Temperature, Air Temperature, Rainfall, Population,
BioMass, Diversity, Fossils, Atomic fuel, Food, War, Plague, Pollution`
(short/full label strings at `DGROUP:1C98`/`1CD5`) to chunk99 rows.  The
history-series counters are chunk51 Fossils -> row12, chunk52 Atomic fuel ->
row13, chunk53 Food -> row14, chunk54 Population -> row9, chunk56 BioMass ->
row10, and transient chunk57 `sum(chunk36[2..14])` -> row11 (cleared after the
history update, so no persistent save invariant).

**Verified scenario clock/ID/OMEGA state:** chunk94 (`5169:0CFC`) is the whole
scenario-clock/age counter (initialized from scenario arg1 by `fn_03D4C`, >10000
triggers `Planet dead of old age`), chunk93 (`5169:0CF8`) is the fractional
counter (initialized from arg2, rollover `1,000,000` carries into chunk94), and
chunk92 (`3B2D:FF26`) is the 0..9 sub-digit wrapping with carry into chunk93
(`fn_03D96` advances/formats them).  Chunk90 (`5169:0CF4`) is the scenario ID
word observed 4..11 for Random/Aquarium/Stag/Earth Cambrian/Earth Modern/Mars/
Venus/Daisy, and chunk91 (`5169:0CF6`) is the Random-World selection flag 1/0.
Chunk95 (`5169:0D00`) is OMEGA energy spent/accumulated and chunk96
(`5169:0D04`) is the budget cap (`0xFFFFFFFF`/5000/2000); `ovl26_2E626` adds cost
and refuses above chunk96 with the energy-budget message, while `fn_0D850`
regenerates/decays it.

The verified status counters in `0x3B2D` are `3B2D:05E4` (dword Population,
chunk 54), `3B2D:05FC` (dword BioMass, chunk 56) and `3B2D:05A2` (dword
land-cell count, chunk 55), plus history-series counters chunk51/52/53; all are
formatted/used by `fn_128C1` status-panel and simulation code.  Structural
tables reset by `ovl23_2EB49` include `3B2D:0694` (16-word slot table, chunk
36), `3B2D:0460` (80-word/160-byte 16 slots x 5 word history ring, chunk 37)
and `3B2D:05C8` (6-dword slot array read by `fn_10DFC` against chunk50 total,
chunk 49); their slot/field identities remain open.  Physical identities of
coarse layers 3..9 and the remaining scalar/flag chunks are explicitly
**unclassified**; preserve bytes unless a future trace names a field.

### Save-state anchors (runtime-only unless also in chunk table)

| Location | Catalog id | Role / status |
|----------|------------|---------------|
| `5169:6B5C` (`0x581EC`) 128 B | `save_header_template` | Chunk 0 header template; only `+0x02..+0x17` name is mutated. |
| `5169:6BDC` (`0x5826C`) 100×8 B | `save_chunk_table` | Chunk descriptors `(off, seg, count, elem)`; terminator count=0 at `5169:6EFC`. |
| `3B2D:FF3D` (`0x4B20D`) 22 B | `planet_name_field` | Planet name copied to/from header `+0x02`; loader clears byte `3B2D:FF53` after copying. |
| `5169:0ABE` (`0x5214E`) word | `scenario_selector_word` | Scenario/scene selector (chunk 23): observed `1` in Random World and `6` in Mars; setup writes literals `2`/`6` in branches; loader clears it to 0 before reading the file. 0 means no game in progress; 1..6 pick the timescale ([SIMULATION.md](SIMULATION.md#2-step-functions)). |
| `5169:138E` (`0x52A1E`) byte | `world_dirty_flag` | Unsaved-planet flag: checked before new-planet prompt, cleared after successful save/new-planet setup. Not saved in `.pla`. |
| `5169:0CFC`/`0CF8` dwords | `scenario_time_age`, `scenario_time_fraction` | Chunks 94/93: whole scenario clock/age and fractional accumulator; `fn_03D4C` initializes from scenario args (e.g. arg1 3000/4200/4500, arg2 0x7C6=1990), `fn_03D96` adds delta with 1,000,000 rollover into chunk94 and formats date (`>10000` triggers planet-dead-of-old-age). |
| `3B2D:FF26` word | `scenario_time_digit` | Chunk 92: 0..9 clock sub-digit reset 0 by `fn_03D4C`, incremented/wrapped by `fn_03D96` with carry into chunk93. |
| `3B2D:FF3B` word | (documented only) | Reset to `0xFFFF` by `fn_03D4C`; not in the save chunk table. |
| `5169:0CF4` word | `scenario_id_word` | Chunk 90: scenario ID observed 4..11 (Random/Aquarium/Stag/Earth Cambrian/Earth Modern/Mars/Venus/Daisy); set from menu result in `fn_0BEF5`. |
| `5169:0CF6` word | `random_world_flag` | Chunk 91: 1 for Random World/long run, 0 built-in scenarios; copied from New Planet UI choice in `fn_0BEF5`, tested by `fn_05603`. |
| `5169:0ACC`/`0AD0` words | `sea_level_base_word`, `displayed_sea_level_word` | Chunks 38/40: signed sea-level base seed and active/displayed threshold (copied from chunk39 or 0xFFFF sentinel). |
| `3B2D:46BE`/`B6E4` words | `sea_level_offset_word`, `sea_mean_elevation_word` | Chunks 31/27: signed sea-level offset and cached mean chunk1 elevation /8192. |
| `3B2D:B6E3` byte | `terrain_layer_dirty_flag` | Chunk 19: coarse-layer dirty flag set by `ovl27_2FF85`/`ovl26_*` and cleared by `ovl27_31C18` refreshing chunk4. |
| `3B2D:05A2` dword | `land_cell_count` | Chunk 55: 0..8192 land-cell count above active sea level. |
| `3B2D:05EC`/`05E8`/`05E0` dwords | `fossils_counter`, `atomic_fuel_counter`, `food_counter` | Chunks 51/52/53: history-series counters sampled to rows 12/13/14; exact units open. |
| `5169:0D00`/`0D04` dwords | `omega_energy_used`, `omega_energy_budget` | Chunks 95/96: OMEGA energy spent/accumulated and budget cap (`0xFFFFFFFF`/5000/2000); `ovl26_2E626` enforces spend, `fn_0D850` regenerates. |
| `4B2D:1F2B` word | `history_sample_count` | Chunk 98: signed sample count/window reset 31, decremented on row `0xA` (also below 0), bounds graph plotting. |
| `3B2D:E731` 576 words | `history_sample_buffer` | Chunk 99: 18x32 history sample buffer with row shift/scale; rows mapped via `DGROUP:1D34`. Host reader: `host/guest_history.h`. |
| `5169:1D34` 15 words | `history_category_rows` | Category->row table `[15,16,17,4,6,7,9,10,11,12,13,14,1,2,3]` for CO2..Pollution labels. |
| `5169:0D16` word | `map_layer_selector_word` | Runtime MAP.OVL coarse-layer mode 1..6 (see grid section); not saved. |
| `5169:0D14` word | `map_hide_ocean_flag` | Runtime hide-ocean toggle toggled by `fn_063DF`; not saved. |
| `5169:0D2C` word | `graph_view_index_word` | Runtime graph/view index 0..11; not saved. |
| `5169:19D6` 12x4 B | `graph_view_title_table` | Far-pointer table of view titles consumed by `fn_08888`; static EXE template. |
| `5169:0ACE` word | `sea_level_word` | Sea-level/elevation threshold (chunk 39); compared with chunk 1 height in terrain code. |
| `5169:0AB4` 5 words | `prng_state` | PRNG state mutated by `fn_06EA1` (chunk 11). |
| `3B2D:05E4` dword | `population_counter` | Population status counter (chunk 54), printed by `fn_128C1`. |
| `3B2D:05FC` dword | `biomass_counter` | BioMass status counter (chunk 56), printed by `fn_128C1`. |

### Date text

`fn_03D96` builds the title bar date from the clock fields.  With `age` =
chunk 94, `years` = chunk 93 and `digit` = chunk 92, all divisions truncating:

| `relative_date_flag` | Selector | Text |
|---|---|---|
| 0 | any | `age/1000,age%1000,years/1000,years%1000.digit Years`; the first group is left out when 0 |
| 1 | 1 | `age/1000 . (age/100)%10 Billion Years` |
| 1 | 2, 5 | `age%1000 . years/100000 Million Years` |
| 1 | 3 | `years/1000 . (years/100)%10 Thousand Years` |
| 1 | 4, 6 | `years%1000 . digit Years` |

Evidence: the jump table at `03D4:01C4` (selectors 1..6), the format strings at
`DGROUP:0E0A..0E2F` and the unit pointers at `DGROUP:0E44` (4 bytes per
selector).  The geologic arm is the separately lifted `03D4:01D0`.

### Host snapshot (`guest_state`)

`guest_state_read()` in `src/recomp/host/guest_state.h` is the shared read-only
view of this state for host features.  It reads guest RAM directly, so it runs
no guest code and does not trigger memory hooks.

| Field | Catalog id |
|---|---|
| `planet_loaded`, `timescale` | `scenario_selector_word` (loaded when 1..6) |
| `planet_name` | `planet_name_field` (raw CP437) |
| `scenario_id` | `scenario_id_word` |
| `time_age`, `time_fraction`, `time_digit` | `scenario_time_age`, `scenario_time_fraction`, `scenario_time_digit` |
| `relative_date` | `relative_date_flag` |
| `speed_mode` | `speed_mode` |
| `paused` | `sim_pause_flag` |

A snapshot taken while Load Planet is still reading the file can mix old and new
fields.  Poll again rather than acting on a single one.

### Planet parameter block and load-time derived mirrors

`planet_parameter_block` at `3B2D:FF97..FFE6` (40 words, save chunk 10) is the
central per-planet parameter record.  `fn_0BEF5` (New Planet/scenario start)
writes scenario-specific words (`FF97`, `FF99`, `FF9B`, `FFAB`, `FFAF`,
`FFB3`; e.g. Mars has words 0=0, 1=1, 10=1, 12=1, 14=10 versus all-8 in the
Random World save), then calls `planet_state_load_sync` (`fn_159B9`).  The load
reader `ovl24_2E550` calls the same sync function after reading the file.  The
verified transforms are:

| Source word(s) in `3B2D:FF97+` | Transform | Runtime destination |
|---|---|---|
| `FF97`, `FF99`, `FF9B`, `FF9D`, `FF9F`, `FFA1`, `FFA3` | direct copy | `3B2D:5EC2`, `05A0`, `5EC7`, `5EC4`, `B6E1`, `BF06`, `F4E9` |
| `FFAB` | direct | `3B2D:ECE3` |
| `FFAD` | `<< 4` | `3B2D:ECE5` |
| `FFAF` | direct | `3B2D:ECE7` |
| `FFB1` | `+ 1` | `3B2D:FD01` |
| `FFB3`, `FFB5` | direct | `3B2D:FCEB`, `FD1E` |
| `FFB7` | signed truncation toward zero of `v/4` (`cwd; xor/sub; mov cx,2; sar ax,cl; xor/sub`) | `3B2D:ECE1` |
| `FFBF`, `FFC1` | direct | `3B2D:FCF3`, `05A6` |
| `FFC3`, `FFC5`, `FFC7` | `8 - signed_trunc_toward_zero(v/2)` (`cwd; sub dx; sar 1; sub 8; neg`) | `3B2D:FCF1`, `FCEF`, `FCED` |
| `FFD3..FFDB` (5 words, words 30..34) | `value * 2` | `3B2D:EC6D..EC77` (save chunk 82, `planet_param_scaled_mirror`) |
| `FFDD..FFE5` (5 words, words 35..39) | per-mille `1000*w / sum` (0 if sum=0), 16-bit division | `3B2D:EC61..EC6B` (save chunk 83, `planet_param_permille_mirror`) |

Chunks 63..81 are the per-word runtime mirrors of chunk10 words
0..6,10..14,16,17,19,20,22..24 (see the table above and `docs/SAVE_FORMAT.md`),
and the full set of transforms was checked against nine concrete saves
(Aquarium, DaisyWorld, Earth Cambrian/Modern, long simulation, Mars, Stag
Nation, Venus and Random World): all satisfy
`chunk82 == tuple(2*w for w in chunk10[30:35])`,
`chunk83 == tuple(1000*w//sum for w in chunk10[35:40])`, and every
chunk63..81 relation (`div4` and `8 - trunc(v/2)` included).  Concrete saves
for example show chunk76 = `2` for word17=`8` and chunk71 = `128` for
word11=`8`, matching the code transforms.  The semantic names/units of the
individual parameters are still unknown and must not be inferred from these
values.

### Observed scalar chunk differences and unknowns

Comparing nine concrete saves (Aquarium, DaisyWorld, Earth Cambrian/Modern,
long simulation, Mars, Stag Nation, Venus and Random World) shows which chunks
are scenario/runtime-sensitive rather than fixed template data:

- Template/derived relations: header bytes outside name match the EXE
  template; chunk table order/size fixed; chunks 63..83 are derived mirrors of
  chunk10 and satisfy the verified transforms on every save; sea-level
  relation chunk39=clamp(chunk38+31+27,0,31) and `chunk40 == chunk39` hold on
  every save; chunk55 land count is in 0..8192 and chunk98,
  a signed word, is at most 31.
- Scenario-driven values include: chunk 12 (Earth Cambrian `5EC6=1` only),
  chunk 14 (`FD03`), chunk 15 (`0684`, 16 first-seen bytes), chunk 18 (`46BD`:
  1 in most scenarios/Random, 0 in Mars/Venus), chunk 23 (`0ABE`: duplicate
  IDs 2 for Aquarium/Earth Cambrian and 6 for Mars/Venus), chunk 48
  (`[0,0,2,0,3,2,2,1]` for Earth Modern/Mars/Stag/Venus, zero for others),
  chunk 62 (five equal dwords: 0/1/47/856), chunks 84..88 (init 1024/4/16/
  512/… for modern scenarios vs zero in others), chunk 90 (scenario ID
  4..11), chunk 91 (Random/long flag 1), chunk 97 (1 only Mars/Venus), and
  chunk 96 (OMEGA budget `-1` unlimited vs 5000).
- Runtime/RNG/timing-varying fields include: chunk 11 PRNG state, chunk 13,
  chunks 16/17 change flags, chunk 19 dirty flag, chunks 20/21/22 event
  latches, chunks 24..35 counters/selectors/status scalars, chunks 41..46
  last-edit coordinates/work counter, chunks 49..61 counters/history series/
  rings (chunks 51/52/53 = Fossils/Atomic fuel/Food series; chunk 54 =
  Population; chunk 56 = BioMass; chunk 58/59/60 counters; chunk 61 8x5 ring),
  chunks 84..88 dynamic updates, chunk 92..94 clock values and chunk 99
  sparse history samples.  Except for the verified roles above, exact
  parameter units, slot identities and flag meanings remain **unclassified**;
  preserve bytes byte-for-byte in external tools.

Save/load/snapshot function contracts now in the catalog:
`save_planet_writer` (`ovl24_2E747`), `load_planet_reader` (`ovl24_2E550`),
`save_load_path_dialog` (`ovl24_2E937`), `save_filename_normalize`
(`ovl24_2F22A`), `snapshot_dialog_flow` (`ovl25_2E550`),
`snapshot_write_single_pcx` (`ovl25_2E5E3`), `snapshot_write_four_pcx`
(`ovl25_2E70C`), `snapshot_pcx_writer` (`ovl25_2F000`) and internal
`pcx_rle_encode` (`ovl25_2E8E5`).  All are observe-only except the internal RLE
helper; default behavior/saves are unchanged.

### Planet/UI state safety notes

- Planet state is live guest memory in `0x3B2D`/`0x4B2D`/DGROUP; the save table
  covers only a subset (100 fixed descriptors).  Fields not in the table
  (derived mirrors, UI state, dirty flag, `FF3B`) are rebuilt or reset on load.
- `fn_159B9` reads/writes fixed globals and is safe to observe/wrap; executing
  it recomputes mirrors from the parameter block.  `fn_0BEF5`/`fn_0C1B6` are
  complex scenario/UI flows with copy-protection and state side effects — treat
  as observe-only until their full scenario switch mapping is documented.
- Grid geometry/indexing, map-layer selectors, sea-level derivation, history
  buffer mapping, scenario clock/ID/OMEGA state and the main status/series
  counters are mapped (above), but the physical identity of the coarse
  climate/biology/civilization layers, full per-cell bitfields, UI/widget
  structs and many flag/counter meanings are not yet mapped; treat those bytes
  as opaque until traced.

## 3. Entry, dispatch and calling conventions

### Entry from the host

`main()` initializes a stack `CPU`, calls `cpu_alloc_mem`, `sim_load_image`
(MZ+relocations, PSP/env, lowmem, fonts, initial CS:IP=`29D9:035F`,
SS:SP=`5E8D:1400`, DS=ES=`0xFFF0`), `sim_validate_resources`, platform/audio
init, then calls the lifted MZ entry directly inside `setjmp(exit_buf)`:

```c
fn_2A0EF(&cpu);
```

`fn_2A0EF` runs the lifted overlay-manager initialization, switches CS through
far jump to the lifted Microsoft C CRT (`fn_24456`), and eventually enters the
game loop.  `sim_terminate(code)` records the exit code, closes all DOS file
handles, and `longjmp`s to `exit_buf` (or sets `halted` when no jump buffer is
installed).  `main()` then writes `work/exit.bmp`, reports statistics/misses,
and returns the guest DOS exit code as process status.

### Lifted function body conventions

- Every generated entry starts with `cpu->cs = SEG_XXXX;` followed by
  `RECOMP_ENTER("fn_...");` (under `RECOMP_TRACE`, which all official builds
  enable).  Because each body sets `cpu->cs` to its own segment and return
  paths do not restore a caller's `cs`, code that cares about CS uses literal
  segment constants or saved values; a host hook that calls a lifted function
  should save/restore the full `CPU` when it needs to preserve context.
- Control flow within a function is native C `goto`/`switch`; near/far direct
  calls are native C calls to other lifted functions.  Global guest state is
  always the `CPU *cpu` parameter and guest memory.
- The compiler is large-model Microsoft C (cdecl-style arguments on the guest
  stack, caller pops arguments).  Arguments are pushed left-to-right in the
  source expression reversed order as 16-bit words; 32-bit values as
  `lo, hi`/`dx:ax`; far pointers as offset word then segment word (the order
  visible on the stack depends on the push order in the original code).  For
  example `fn_25BE6(dst_far, src_far, count)` is called by pushing count, src
  offset/segment, dst offset/segment; the callee reads `[bp+6..]` past the
  return frame.  After a call the caller explicitly adjusts `cpu->sp` with
  `flags_add16(cpu, cpu->sp, N)`.
- A near call site pushes a one-word sentinel `0xFFFF`, then calls the generated
  function directly.  A far call site pushes `CS` then `0xFFFF`, then calls the
  target directly.  Generated returns pop the saved IP/CS and treat `0xFFFF`
  (and `0`) as the C-return sentinel: no guest dispatch is performed and C
  returns to the caller.  Any other popped IP is treated as a real continuation
  and dispatched with `recomp_dispatch(cpu, cs, ip)` before the C frame
  returns; this supports computed returns (for example `fn_29976` pushes
  continuation `0x009D` and executes `ret`, landing at `2991:009D` =
  `fn_299AD`).  `fn_2474E` pops its own far return address to
  `DS:B654:B656` and later `jmp far`s through it; `recomp_dispatch` ignores
  `off == 0xFFFF` so the sentinel is not treated as a miss.
- Return values follow the original x86 conventions: byte/word in `AL`/`AX`,
  32-bit in `DX:AX`, far pointers in `DX:AX` or `ES:BX` as in the source
  function; status can also be `CF` in `cpu->flags` (DOS wrappers) or a
  returned word.  All general-purpose/segment/flags state left behind is part
  of the call's observable effect; callers rely on callee preservation where
  the original code did.  In observed lifted bodies the compiler saves and
  restores `bp`, `si`, `di`, `ds` (and stack frame) when used; `ax`, `bx`,
  `cx`, `dx`, `es` and flags are caller-clobbered unless a specific function
  saves them.  A host hook simulating a guest call should preserve callee-saved
  registers/stack (or save/restore the full `CPU`) consistent with the
  original function.
- Stack probes: the Microsoft C `_chkstk` helper is `fn_24706` at
  `2444:02C6`.  Callers load the frame size in `AX`, push `CS` and the
  `0xFFFF` far-return sentinel, and call `fn_24706`.  It pops the two return
  words, compares `SP - AX` with the stack limit word at `DS:B652`, and either
  moves `SP` down and re-pushes the return frame before `retf`, or enters the
  CRT stack-overflow path (`fn_24531`, "R6000 - stack overflow").  If host code
  manually pushes a large frame for a lifted call, honor the same check or
  leave stack headroom.
- `RECOMP_TICK(cpu)` is emitted on loop back-edges by the lifter.  All official
  builds define `RECOMP_IRQ`, so it counts down a budget (default 8192) and then
  polls through `recomp_tick`.  Polling also happens at lifted-function entries
  (`recomp_enter`), software interrupts and blocking keyboard waits.

### Direct/interrupt dispatch

`recomp_dispatch(cpu, seg, off)` computes `((seg << 4) + off) & 0xFFFFF`:

1. returns 0 for linear address 0 or `off == 0xFFFF` (C sentinel);
2. calls `runtime_dispatch_builtin()` for built-in ROM vectors
   (`F000:E000..F000:E0FF`);
3. if the linear address lies in an active overlay's loaded range, calls the
   generated overlay function for that `(overlay index, address)` or records a
   dispatch miss;
4. otherwise looks up the resident generated function table, or records a
   dispatch miss.

`dispatch_near()`/`dispatch_far()` wrap `recomp_dispatch()` and, if the target
is unresolved, simulate an immediate return by adding 2/4 to `cpu->sp`.  The
current lift has three unresolved dynamic stubs (two far, one near; listed under
`stubs:` in `analysis/lift_report.txt`) that are never hit on tested paths; any newly reached
target is logged to `work/dispatch_misses.txt` and promoted through
`analysis/lift_misses.txt` (see `docs/LIFT.md`).  A dispatch depth cap of 400
protects against runaway recursion; `recomp_enter` also maintains a trace ring
in `RECOMP_TRACE` builds.

Overlay thunks (`src/recomp/gen/` generated for resident `0x2AA14..0x2AD16`)
call `overlay_load(cpu, idx)` and then the corresponding `ovlNN_XXXXX(cpu)`.
`overlay_load` resolves the overlay file under `SIMEARTH_DIR` by basename,
copies code bytes into the fixed base segment, validates/relocates only for
trace logging (load segment 0 means relocation adds are zero), updates the
descriptor loaded bit at descriptor offset `+7 |= 0x02`, and switches the
active overlay for that base segment.  The active map is what
`recomp_overlay_active` searches before the resident table.

## 4. Interrupt, port, video and audio runtime boundaries

### Interrupts / IVT / BDA

The full vector model is in [`docs/IRQ.md`](IRQ.md); the ABI-relevant points:

- A virtual IVT (`g_low[0..0x3FF]`) is the real 256-entry table.  INT 21h
  `25h`/`35h` and direct guest writes to `0000:vec*4` share it.  Default
  vectors are built-in ROM markers `F000:E000+vec`.
- `int_handler(cpu, vec)` (and thin wrappers `dos_int21`, `bios_int10`,
  `bios_int16`, `mouse_int33`) increments call counters, ticks video registers,
  pumps the platform UI, then either runs a built-in service directly, or for
  a guest-installed vector pushes a software interrupt frame
  (`flags|0x0002`, `cs`, `0xFFFF` sentinel IP), clears IF, dispatches the
  handler through `recomp_dispatch`, and relies on the handler's `iret`/return
  path.  The saved return offset is represented by the `0xFFFF` sentinel rather
  than rewritten to the caller's next instruction.
- Hardware IRQs use `irq_invoke(cpu, vec)`: it saves the complete `CPU` struct,
  pushes a real-mode frame (`FLAGS`, `CS`, `0xFFFF`), clears IF, invokes the
  guest handler or built-in vector, and then restores the saved `CPU`.  Guest
  registers/flags/SP are thus unchanged across an IRQ, while guest memory and
  I/O side effects persist.
  - INT 08h: `timer_irq_poll()` runs from `recomp_enter` at the host-derived
    18.2 Hz tick rate (scaled by `SIMEARTH_TIME_SCALE`), invoking the installed
    hook chain (`22C9:0473` -> `1692:05F0` -> built-in timer).  Timer-related
    guest state includes `CS:0127/0129` and BDA tick dword at `0040:046C`.
  - INT 09h: `keyboard_irq_poll()` (from `recomp_enter`/blocking key reads)
    injects normalized BIOS AX words (`scan<<8|ascii`, bit 7 of scan = break),
    updates port `0x60`/BDA shift flags through the guest hook and built-in old
    vector, and lets the busy flag/BDA ring keep make codes for INT 16h.
  - INT 33h: `mouse_poll_callbacks()` runs from `recomp_enter`; when a mouse
    event matches the registered function `0Ch` handler, it saves `CPU`, pushes
    `CS:0xFFFF` and sets `AX=event mask`, `BX=buttons`, `CX/DX=guest coords`,
    calls `recomp_dispatch(cpu, handler_seg, handler_off)`, then restores
    `CPU`.  Polled INT 33h functions return state directly in registers (not via
    the callback).
- A lifted `iret` pops IP into `cpu->ret_ip`, skips the stacked CS word
  (`cpu->sp += 2`), pops flags, and returns from the generated C body.  A guest
  handler that chains to a saved built-in vector reaches
  `runtime_dispatch_builtin()`/`F000:E0xx`, which performs the ROM action and
  consumes the frame.  IRQ invocation is therefore synchronous at host polling
  points, not asynchronous preemption, and software INT frames do not rewrite
  the caller's saved IP/CS beyond the sentinel convention.

### Ports

`port_in8`/`port_out8`/`port_in16`/`port_out16` (`runtime16.c`) are the only
guest hardware boundary:

- Display ports (`0x3C0..0x3CF`, `0x3D4..0x3DA`, CGA/Hercules `0x3B4..0x3BF`)
  route to `video_port_in8/out8`; planar VGA state is host-owned in `video.c`
  (latches, map mask, set/reset, rotate/logic ops, bit mask, read plane, CRTC,
  attribute palette, DAC), while planar memory accesses go through
  `recomp_mem_read8/write8`.
- PIT/speaker: `0x43`/`0x40` accept timing control, `0x42`/`0x61` drive
  `audio_set_speaker(on, freq)`; PIT channel-0 count writes are accepted but
  timing comes from host time (`vga_ticks()`); speaker output is synthesized
  in `audio.c` (winmm/SDL2/silent stub).
- Keyboard controller: `0x60` returns the last injected scancode, `0x64`
  returns `0x14`; PIC ports `0x20/0x21/0xA0/0xA1` are accepted silently.
- Sound-card port models (`0x388/0x389` OPL2, `0x220..0x22F` Covox/SB probe
  range, `0xC0/0xC1` Tandy) route to `audio_sound_port_in8/out8`; see
  `docs/AUDIO.md` for which modes are synthesized versus stubbed.
- Unknown ports log `[PORT] ...` under `SIMEARTH_TRACE` and read `0xFF`/ignore
  writes.  Host I/O hooks should preserve the register/flag effects guest
  drivers expect and not bypass the cwd file-isolation rules.

### Video

`video.c` owns planar EGA/VGA planes at `A000:0000` (and banked Tandy/CGA/
Hercules models); INT 10h `00h` calls `video_set_mode(al)` and updates BDA
mode/columns (`0040:0449/044A`), `0Fh` reports mode/columns, `11h AL=30h`
returns embedded-font `ES:BP`/`CX`/`DL`, `12h BL=10h` reports EGA colour info.
`video_tick_registers` is called at interrupt entry, `video_flush`/`video_poll`
are presentation hooks, `video_snapshot` writes a 24-bit BMP, and
`video_render_rgb` exposes the current frame.  Host presentation/audio backends
belong to the platform layer; guest-visible presentation state is not stored
in the EGA planes alone (palette/CRTC/registers are host-owned).

### Audio

`audio.c` exposes `audio_init/shutdown`, `audio_set_speaker`, sound-port
probes/writes, `audio_report`, and offline render/reset hooks
(`audio_offline_reset/render` used by `tools/audio_unit.c`).  The audio thread
consumes an ordered register-event ring; guest port writes enqueue events.  See
`docs/AUDIO.md` for synthesis fidelity and the mode table.

### DOS / BIOS services

`runtime16.c` implements the observed INT 21h subset (console I/O, vectors,
date/time, DTA, files create/open/close/read/write/delete/attrs/seek/ioctl/chdir,
memory alloc/free/resize, find-first/next, exit).  File handles live in a host
table (`5..39`); reads/writes copy through `cpu->mem` using `ds:dx`/`es:bx`
(and route through `mem_write8` for DTA/keyboard buffers).  Read-only game
resources resolve against cwd then `SIMEARTH_DIR` basename; writable opens and
deletes resolve only to the cwd basename.  `FILE*` handles are unbuffered and
all are closed on termination.  Planet saves are replaced atomically
([SAVE_FORMAT.md](SAVE_FORMAT.md#atomic-host-writes)).
Unknown INT 21h functions log once under trace and return success/no-op.

## 5. Host observation and modification hooks

### Existing entry points and where they live

`src/recomp/runtime16.h` is the public runtime surface.  Current useful hooks:

| Area | API / mechanism | Notes |
|------|-----------------|-------|
| Function entry/checkpoint | `recomp_enter(const char *fn)` in `runtime16.c` (compiled under `RECOMP_TRACE`) | Called at the top of every lifted function.  Currently pumps `platform_ui_poll`, `timer_irq_poll`, `mouse_poll_callbacks`, `keyboard_irq_poll`, runs the built-in guest hooks (sticky menu clicks, copy-protection autofill, stack-safe scan, native file dialogs, speed menu) and then enhancement hooks, and records the trace ring.  See [ADDING_FEATURES.md](ADDING_FEATURES.md) for the order.  This is the de-facto function-boundary hook today. |
| Image/resource load | `sim_load_image`, `sim_validate_resources`, `sim_runtime_set_game_dir` | Host setup before guest entry; validates MZ/OVL/DAT/NDX and config bounds. |
| DOS/BIOS/mouse | `int_handler`, `dos_int21`, `bios_int10`, `bios_int16`, `mouse_int33` | Interrupt service boundary; return values live in `CPU` registers/flags. |
| Built-ins/indirect code | `runtime_dispatch_builtin`, `recomp_dispatch`, `dispatch_near`, `dispatch_far` | Vector/function dispatch and miss accounting. |
| Overlays | `overlay_load`, `recomp_overlay_active` | Overlay loading/active lookup; descriptor cache. |
| Low memory | `lowmem_read8`, `lowmem_write8`, `runtime_set_bda_ticks` | Guest-visible IVT/BDA backing store and timer tick update. |
| Ports | `port_in8/16`, `port_out8/16` | Hardware I/O boundary; video/audio sub-handlers. |
| Video/audio | `video_*`, `audio_*` declarations in `runtime16.h` | Presentation, synthesis, offline render test hooks. |
| Platform input | `platform_ui_init/poll`, `platform_next_key_event`, `platform_wait_key`, `platform_mouse` | Implemented in `main.c`/platform backend; feed scripted or OS events. |
| Termination/trace | `sim_terminate`, `g_sim_exit_active/code`, `trace_log`, `trace_enabled`, `host_ms`, `host_elapsed_ms`, `sim_int_calls`, `runtime_report`, `sim_set_exit_jmp` | `runtime_report`/`sim_set_exit_jmp` are `extern` in `main.c` rather than declared in `runtime16.h`. |

`main.c` owns the live `CPU cpu` and global `g_cpu` pointer; `runtime16.c` also
keeps its own file-static `g_cpu` set by `sim_load_image`.  External enhancement
code uses the hosted default-off extension layer (`src/recomp/enhancements.c/.h`,
`docs/ENHANCEMENTS.md`) wired at typed host boundaries and generated-metadata
guest-function entry hooks in `recomp_enter`/`RECOMP_ENTER` rather than editing
generated C; no generated wrappers are emitted, and default-off behaviour is
unchanged.

### Safe observation/alteration patterns

- **Observe**: at a function boundary (inside a wrapper around `recomp_enter`
  or a runtime service), read `CPU` fields and guest memory with `mem_read*`.
  For low memory use `lowmem_read8`/IVT helpers rather than `cpu->mem`.
- **Alter state in place**: write guest memory with `mem_write*` at a safe
  boundary, schedule one-shot changes so nested lifted calls do not repeat them
  unexpectedly, and avoid re-entering guest code from inside a function while
  the original C call stack is mid-operation.
- **Invoke a guest function**: construct a proper argument frame on the guest
  stack, push the sentinel far/near return address, save the full `CPU` if
  control must return to the hook caller, call the lifted function (or
  `recomp_dispatch`), then restore `CPU`/clean stack.  Existing examples:
  `irq_invoke`, `mouse_poll_callbacks`, and `int_handler` for guest vectors.
  Do not assume `cpu->cs`/`ip` are restored by a called body; save/restore them
  explicitly when needed.
- **Files**: observe through the INT 21h boundary or `open_game_file()`;
  never write into `SIMEARTH_DIR`, and preserve cwd-only write/delete semantics.
  For save persistence, prefer guest Save/Save As or an exact-layout `.pla`
  writer (see `docs/SAVE_FORMAT.md`), and do not alter the fixed chunk table or
  header signature.
- **Ports/video/audio**: hook before the default handler in `port_*`/`video_*`/
  `audio_*`, preserve side effects/register contracts, and keep guest-visible
  state consistent (e.g., write VGA through the video API/memory hook, not raw
  plane bytes).

### Known limitations (current host)

- The Phase 6.1 opt-in hook layer (`src/recomp/enhancements.c/.h`,
  `docs/ENHANCEMENTS.md`) provides a stable named, typed host-boundary and
  generated-metadata guest-function extension API.  It is default-off and
  inert when no feature/hook is active; guest hooks observe entry and can
  override/skip the lifted body via `RECOMP_ENTER` (`ENH_HOOK_SKIP_DEFAULT`),
  but no generated exit hooks/wrappers are emitted yet.  Function names remain
  address-derived (`fn_XXXXX`, `ovlNN_XXXXX`) in generated C; addresses are
  tied to this EXE revision and hooks resolve curated catalog entries through
  `recomp_symbols.h/.c`.
- `recomp_enter` remains the per-function hook boundary and is compile-time
  gated by `RECOMP_TRACE`; it also has side effects (UI/timer/IRQ/mouse polling
  and copy-protection autofill), so hook ordering/default behavior must be
  preserved.  `RECOMP_ENTER(name)` expands to call it and return early only
  when an opt-in override returns `ENH_HOOK_SKIP_DEFAULT`; default returns 0.
- `RECOMP_IRQ`/`recomp_tick` are enabled in the official builds: lifted loop
  back-edges poll timer/keyboard/mouse/UI work through `runtime_service_polls`
  (default budget 8192 iterations; `SIMEARTH_TICK_BUDGET` test override).
  Hardware IRQ delivery is still synchronous/cooperative on the main thread
  (function entries, blocking waits and loop back-edges), not a preemptive CPU
  thread, so instruction-level timing/latency differs from a cycle-accurate DOS
  machine.  Software INT frames use the `0xFFFF` sentinel return IP and do not
  rewrite the caller's next IP.
- `cpu->ip` is not maintained per instruction; there is no instruction-level
  single-step/debugger or breakpoint surface in the public runtime.
- Dispatch can still miss on untested paths (three unresolved dynamic stubs at
  this baseline: two far and one near); new targets require the
  lift-promotion workflow.  `recomp_dispatch` caps nesting at depth 400.
- The CPU and runtime are single-threaded (audio has a separate callback/thread
  consuming events); hooks must not race `g_cpu`/`cpu->mem` from another thread.
- Low memory is virtualized outside `cpu->mem`; a raw `cpu->mem` write to
  `0x000..0x4FF` is invisible to the guest, and planar VGA writes are decoded
  by the memory hook, not stored as ordinary bytes.
- DOS file access is a fixed observed-service subset with cwd-only writes;
  read-only resource names may fall back to `SIMEARTH_DIR`, but write-intent
  opens never do.  Unhandled DOS/BIOS functions are logged/stubbed, not fully
  emulated.
- No deterministic state-diff/pause/resume API exists; guest state can be
  copied by copying the `CPU` struct plus the 1 MB memory (and host runtime
  tables are not included), so a "snapshot" is only complete within the guest
  memory model.
