# Simulation step

What the game does in one simulation step, which state each stage reads and
writes, and where a feature can attach.  For recipes see
[ADDING_FEATURES.md](ADDING_FEATURES.md); for pacing see
[MENU_SPEED.md](MENU_SPEED.md); for the chunk layout see
[SAVE_FORMAT.md](SAVE_FORMAT.md).

**Evidence.** Order and state access were read from the lifted instructions.
Both were then checked with headless traces of all eight built-in planets
(about 1,900 to 3,700 steps each), which cover every selector value.  The
traces compared the save chunks before and after each stage.  Anything not
confirmed is listed under [Open questions](#7-open-questions).

"Chunk N" is save chunk N.  Catalog names are in
[MODULES.md](MODULES.md) section 2.10.

## 1. The loop

```
main_loop (fn_0D850), once per pass
  |
  +- planet loaded and not paused?
  |    sim_step (fn_0D93F)
  |      sim_step_counter += 1
  |      notice selector (fn_02052)
  |        terraform_complete_check (fn_02311)
  |        advisor_notice_show (fn_022D1)
  |      step function for the selector (section 2)
  |    regenerate OMEGA energy (chunk 95)
  |    omega_readout_refresh (fn_055DD)
  |
  +- not paused? map_events_update (fn_0194F)
  +- ui_event_loop (fn_04CA4) until the next step is due
```

- The current step number is `sim_step_counter` (`5169:0AC0`, chunk 24).
- The step runs on the one guest thread.  Long stages call `sim_yield_to_ui`
  (`fn_04C51`) once per row.  When 2 timer ticks have passed, it runs the UI
  loop **in the middle of the stage**, so a click can change the map before the
  stage finishes.

## 2. Step functions

`sim_step` picks one by `scenario_selector_word` (`5169:0ABE`, chunk 23).  Any
other value shows an error.

| Selector | Step function | Time per step | Schedule | Planets that start here |
|---|---|---|---|---|
| 1 | `sim_geologic_step` (`ovl18_2D9C0`) | 7,500,000 years | 20 steps | Random |
| 2 | `sim_evolution_step` (`ovl19_2D9C0`) | 250,000 years | 18 steps | Aquarium, Earth Cambrian |
| 3 | `sim_civilized_step` (`ovl20_2D9C0`) | 10 years | 16 steps | Stag Nation |
| 4 | `sim_technology_step` (`ovl21_2D9C0`) | 0.1 year | 16 steps | Earth Modern |
| 5 | `sim_daisyworld_step` (`ovl22_2D9C0`) | 250,000 years | 8 steps | DaisyWorld |
| 6 | `sim_technology_step` (`ovl21_2D9C0`) | 0.1 year | 16 steps | Mars, Venus |

Each one first advances the clock with `scenario_time_update_format`
(`fn_03D96`).  That function sets the selector to 0 when the planet passes
10,000 million years.

### Selector changes

| From | To | Function | Trigger | Seen in a trace |
|---|---|---|---|---|
| 1 | 2 | `timescale_to_evolution` | chunk 17 set by the life code | Yes |
| 2 | 3 | `timescale_to_civilized` | chunk 41 set by the life code | No |
| 3 | 4 | `timescale_to_technology` | A technology advance in `scenario_cell_event_update` | No |
| 2 | 1 | `timescale_to_geologic` | Low BioMass at phase 9 or 17 | No |
| 3, 4 | 2 or 3 | `ovl27_3029D` | Civilization lost, or technology level drops | No |
| 6 | 3 or 4 | `terraform_complete_check` | BioMass over 25,000 and Population over 1,000 | No |

`ui_event_loop` also calls the first three.  The switches to 2 and 3 set the
step counter to `0xFFFF`, so the next step is phase 0.

## 3. Phase schedules

Phase is `sim_step_counter` modulo the schedule length.

### Geologic (selector 1, modulo 20)

| Phase | Stage |
|---|---|
| Even, 0 to 16 | `sim_periodic_step`, with its own counter `3B2D:FCFE` |
| 1, 5, 9, 13 | `geologic_life_pass(0)` |
| 3, 7, 11, 15 | `geologic_life_pass(1)`, then `planet_history_update` |
| 17 | `climate_latitude_bands_reset` |
| 18 | `climate_air_currents_update` |
| 19 | `climate_ocean_currents_update` |

After any phase: `timescale_to_evolution` if chunk 17 is set.

### Evolution (selector 2, modulo 18)

| Phase | Stage |
|---|---|
| 0 | `sim_periodic_step` |
| 1, 6, 10, 14 | `climate_air_temperature_update` |
| 2, 11 | `evolution_cell_pass(0,0)` |
| 3 | `climate_air_currents_update` |
| 4 | `climate_ocean_currents_update` |
| 5, 13 | `evolution_cell_pass(1,1)` |
| 7, 15 | `evolution_cell_pass(1,0)` |
| 8, 16 | `climate_heat_transport_update` |
| 9, 17 | `evolution_cell_pass(0,1)`, then `planet_history_update` |
| 12 | `climate_rainfall_update` |

After any phase: a random map event, then the checks for selectors 3 and 1.

### Civilized (selector 3) and technology (selectors 4 and 6), modulo 16

Every step first sweeps a quarter of the cells with
`scenario_cell_event_update` (`ovl27_30C02`).  When the step is a multiple of 4,
`ovl27_3029D` (the planet-wide civilization update) runs before the sweep.

| Stage | Civilized phases | Technology phases |
|---|---|---|
| `climate_air_currents_update`, `climate_ocean_currents_update` | 1 | 0 |
| Air temperature | 3, 7, 11, 15 (`climate_air_temperature_update`) | 2, 6, 10, 14 (`climate_air_temperature_update_tech`) |
| `climate_heat_transport_update` | 5, 13 | 4, 12 |
| `climate_rainfall_update` | 9 | 8 |
| Quarter-map cell pass: `cell_biome_classify`, `cell_life_update` | 0, 4, 8, 12 | 3, 7, 11, 15 |
| `planet_history_update` | 12 | 15 |

After any phase: a random map event.  Neither schedule calls
`sim_periodic_step`, so continental drift and the sea level pass do not run on
these timescales.

### DaisyWorld (selector 5, modulo 8)

| Phase | Stage |
|---|---|
| Every | Quarter-map cell sweep in `ovl22_2D9C0` with `ovl22_2DF6C` and `ovl22_2E3F7` |
| 1, 3, 5, 7 | `daisyworld_temperature_update` before the sweep |
| 3, 7 | After the sweep, update BioMass, Diversity and the per-class history |

DaisyWorld never calls the rainfall, current, history or civilization stages.

## 4. What each stage reads and writes

Clock text, redraw flags and scratch buffers are left out.  "Counts" are the
running cell counters in chunks 28 and 29.  Random rolls also change the PRNG
state (chunk 11).

| Stage | Reads | Writes |
|---|---|---|
| `scenario_time_update_format` | chunks 23, 92..94 | chunks 92..94; selector at end of life |
| Notice selector `fn_02052` | event counts, chunks 22, 23, 33, 49, 51, 52, 54, 62, 84..88 | `3B2D:E708`, notice text |
| `sim_periodic_step` | chunk 12, `DGROUP:00AE` table, chunks 63..67 | see the next table |
| `climate_air_temperature_update` | chunks 1, 3, 7, 8, 49, 70, 71, 72, 76, 94 | chunk 7, `mean_air_temperature`, `mean_sea_temperature` |
| `climate_air_temperature_update_tech` | same, plus chunk 69 and `DGROUP:05CA` | same, plus `DGROUP:05CA`, `05CC` |
| `climate_heat_transport_update` | chunks 1, 3, 7, 9 | chunks 3, 7 |
| `climate_air_currents_update` | chunk 7 | chunk 9, every second call |
| `climate_ocean_currents_update` | chunks 1, 19, 39 | chunk 4, clears chunk 19 |
| `climate_rainfall_update` | chunks 3, 9, 49, 55, 70, 74 | chunk 8, `mean_rainfall` |
| `climate_latitude_bands_reset` | chunks 70, 72, 74, 94 | chunks 3, 7, 8 and the three means |
| `cell_biome_classify` | chunks 1, 3, 7, 8, 34, 39 | chunk 30; callers store the biome in chunk 1 |
| `cell_life_update` | chunks 1, 2, 7, 36, 39, 77, 79..81 | chunks 2, 36, 41..43, counts |
| `cell_life_update_geologic` | chunks 1, 2, 34, 36, 79..81 | chunks 2, 17, 36, 45, 46, counts |
| `geologic_life_pass` | chunks 1, 2, 16, 18 | chunks 2, 16, 31 and `cell_life_update_geologic` |
| `planet_history_update` | the means, chunks 36, 49, 51..61 | chunks 13, 15, 36, 37, 49, 56, 57, 59..61, 98, 99 |
| `atmosphere_gas_update` | chunks 34, 49, 59 | chunks 34, 49, 50 |
| `ice_sea_level_offset_update` | chunk 30 | chunks 30, 31; calls `sea_level_recompute` on change |
| `ovl27_3029D` | chunks 20..23, 33, 35, 51, 52, 54, 55, 58, 62, 82, 83 | chunks 20..23, 33, 35, 51..54, 58, 62, 84..88; city cells in chunk 1 |
| `scenario_cell_event_update` | chunks 1, 20..23, 58, 62, 84..87 | chunks 1, 58; may start events |
| `daisyworld_temperature_update` | chunks 1, 3, 7, 70, 72, 94 | chunks 3, 7, history |
| DaisyWorld sweep | chunks 1, 2, 36, 37, 60, 61 | chunks 1, 2, 36, 37, 55..57, 60, 61 |
| `map_event_start` | chunk 6 | chunk 6, first effect on the map |
| `map_events_update` | chunks 1, 2, 4, 6, 7, 8 | chunks 1, 2, 6, 7, 8, 49, `map_event_counts` |

Inside `sim_periodic_step`, in order.  When chunk 12 (Earth) is set, three
helpers (`fn_02DBD`, `fn_02AD4`, `fn_02C9A`) replace the first five rows; they
were read only as far as their calls.

| Helper | Changes | Status |
|---|---|---|
| `sim_cell_chain_scan` (`ovl27_2FA98`) | chunks 1, 26 | Moves terrain along chains of cells; gated by chunk 66 |
| `ovl27_2FCDC` | starts map events | Purpose open; gated by chunk 63 |
| `ovl27_2FB5F` | chunk 1 | Changes elevation; purpose open; gated by chunk 64 |
| `ovl27_2FD37` | chunk 5 | Changes the continental drift layer; reads chunk 67 |
| `ovl27_2F683` | starts map events | One random event, rate from chunk 65 |
| `mean_elevation_update` | chunk 27 | Known |
| `sea_level_recompute` | chunks 1, 3, 19, 39, 40, 55 | Known |
| `fuel_reserve_update` | chunks 51, 52 | Fossils += BioMass / 4, Atomic += land count, then both * 31 / 32 |
| `ovl27_2F774` | `3B2D:5EC9` | Keeps 16 older land masks; use open |

The gate is one byte: `DGROUP:00AE[parameter * 16 + step % 16]`.  Parameter 0
never runs and parameter 15 runs on 15 of 16 steps.

## 5. The coarse layers

The traces settle what the 64x32 layers hold.  The means of three layers feed
graph rows with known titles, and the others follow from how they are built.

| Chunk | Address | Layer | Evidence |
|---|---|---|---|
| 3 | `3B2D:4EC2` | Sea temperature | Mean feeds the Sea Temperature row; zero on land |
| 4 | `3B2D:DF08` | Ocean currents, direction 1..8 | Built from sea depth; moving events follow it |
| 5 | `3B2D:6EE1` | Continental drift | By elimination in the map layer menu; changed only by the terrain passes |
| 6 | `3B2D:B706` | Map events | High nibble type, low nibble countdown |
| 7 | `3B2D:56C2` | Air temperature | Mean feeds the Air Temperature row |
| 8 | `3B2D:46C2` | Rainfall | Mean feeds the Rainfall row |
| 9 | `3B2D:F4EB` | Air currents, direction index | Built from neighboring air temperatures; carries heat |

Bits 5 to 7 of the primary grid word (chunk 1) hold the biome, 0 to 7.

## 6. Where to attach a feature

| I want to... | Hook |
|---|---|
| Run once per step, before anything changes | `sim_step` |
| Run once per step, after it finished | `omega_readout_refresh`; `map_events_update` has not run yet |
| Read consistent planet averages | `planet_history_update` |
| Change which biome a cell gets | `cell_biome_classify` |
| React to or block a map event | `map_event_start`; its callers are listed in [ASSISTS.md](ASSISTS.md#random-disasters) |
| React to a timescale change | the `timescale_to_*` functions |

Rules for all of them:

- Do not hook the inside of a stage marked `observe_only` to change the map.
  The UI can run there (section 1), and later rows use what earlier rows wrote.
- A changed parameter or layer is saved with the planet.  Restore any value you
  scale only for one call.
- Do not draw from the PRNG (`fn_06EA1`).  Extra calls change every later roll.
- A replacement must pop the return address itself; see
  [GUEST_ABI.md](GUEST_ABI.md).

### Example: scale rainfall

Rainfall is computed in one place, `climate_rainfall_update` (`ovl27_31F91`):

```
base = rainfall_param - 4 + min(chunk49[3] / 4096, 4) - land_count / 1024
base = max(base, 0)
warm sea (sea temperature > 20):  rain = (sea temperature + base * 8) / 2
elsewhere:                        rain = base * 16 + 8 * (carried moisture)
```

To scale it, change `rainfall_param` (`3B2D:FCEB`, chunk 74) when
`climate_rainfall_update` is entered and put it back at the next
`omega_readout_refresh`.  Values are small integers; 0 turns rainfall off.  The
function does not run on selectors 1 and 5.

This was tested on Earth Modern by setting the parameter only for that call:

| Parameter | Mean rainfall after the first pass | Mean rainfall, steps 51 to 650 | Mean air temperature, steps 51 to 650 |
|---|---|---|---|
| 4 | 59 | 67.8 | 144.4 |
| 8 (original) | 74 | 71.2 | 112.4 |
| 12 | 103 | 92.3 | 89.7 |

The effect spreads: more rain changes biomes and cools the planet, which then
changes rainfall again.  Setting the parameter to its original value gave the
same climate averages as an unmodified run on every one of 786 compared steps.

Heat input works the same way through `solar_param` (`3B2D:ECE3`, chunk 70)
in the air temperature stage.  Values of 4, 8 and 12 gave mean air temperatures
of 94.4, 112.4 and 133.8.

### Repeat the trace

`guest-trace` prints a line each time a named function is entered:

```powershell
py -3.14 tools\debug_run.py --name sim --seconds 14 `
  --env SIMEARTH_ENHANCE=guest-trace --env SIMEARTH_ENHANCE_TRACE=1 `
  --env SIMEARTH_ENHANCE_GUEST=sim_step,climate_rainfall_update,planet_history_update `
  --env "SIMEARTH_KEY_SCRIPT=1200:1C0D;2400:1C0D;8200:1C0D" `
  --mouse "0:600:340:0;3200:10:8:0;3300:10:8:1;3500:50:29:1;3700:50:29:0;5000:374:153:0;5100:374:153:1;5200:374:153:0;6100:373:158:0;6200:373:158:1;6300:373:158:0"
```

This starts Earth Modern.  The last three mouse events pick the planet; replace
`373:158` to choose another:

| Planet | Position | Planet | Position |
|---|---|---|---|
| Aquarium | `137:204` | Mars | `373:200` |
| Stag Nation | `137:246` | Venus | `373:243` |
| Earth Cambrian | `137:290` | DaisyWorld | `373:286` |

Use a built-in planet to compare two runs.  Random worlds start from a different
PRNG state each time.  UI work can fall on a different step between runs, so
compare stages and averages, not log line numbers.

## 7. Open questions

- The life rules: spread, mutation, death, and what starts life.
- The civilization rules in `ovl27_3029D` and `scenario_cell_event_update`.
- The purpose of `ovl27_2FCDC`, `ovl27_2FB5F` and `ovl27_2F774`, and of the
  Earth-only helpers `fn_02DBD`, `fn_02AD4` and `fn_02C9A`.
- The names of the 16 map event types.  Type 0 starts over sea warmer than 160
  and follows the ocean currents.
- The order of the six gases in chunk 49.
- Units.  Temperatures and rainfall are 0..255 game values.
- Most selector changes were read from code but not reached in a trace
  (section 2).
