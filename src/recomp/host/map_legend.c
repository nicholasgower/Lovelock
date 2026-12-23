/* Cell text and layer legends; see map_legend.h. */
#include "host_text.h"
#include "map_legend.h"

#include "guest_state.h"
#include "recomp_symbols.h"

#include <stdio.h>
#include <string.h>

#define LEGEND_MIN_MEM 0xA0000u

/* Offsets inside map_color_tables, in words. */
enum {
    COL_TERRAIN_LAND = 0x40,
    COL_TERRAIN_SEA = 0x68, COL_TEMP = 0x88, COL_RAIN = 0xA8,
    COL_CIV = 0xD8, COL_BIOME = 0xE1, COL_DAISY = 0xE9,
    COL_LIFE = 0xF1
};

static const struct { const char *key, *english; } g_dirs[] = {
    { "map.dir.n", "N" }, { "map.dir.ne", "NE" }, { "map.dir.e", "E" },
    { "map.dir.se", "SE" }, { "map.dir.s", "S" }, { "map.dir.sw", "SW" },
    { "map.dir.w", "W" }, { "map.dir.nw", "NW" }
};

const char *map_direction_name(int direction)
{
    return host_text(g_dirs[direction & 7].key, g_dirs[direction & 7].english);
}

const char *map_water_name(GuestSurface surface)
{
    return surface == GUEST_SURFACE_SHELF ? host_text("map.shelf", "Shelf") :
           surface == GUEST_SURFACE_OCEAN ? host_text("map.ocean", "Ocean") : host_text("map.deep_sea", "Deep Sea");
}

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

void map_name(const uint8_t *mem, size_t size, GuestNames table, int index,
              const char *fallback, char out[MAP_TEXT_MAX])
{
    char raw[GUEST_CELL_NAME_MAX];
    if (guest_grid_name(mem, size, table, index, raw))
        guest_cp437_to_utf8(raw, out, MAP_TEXT_MAX);
    else
        snprintf(out, MAP_TEXT_MAX, "%s %d", fallback, index);
}

void map_layer_name(const uint8_t *mem, size_t size, int layer,
                    char out[MAP_TEXT_MAX])
{
    if (layer == GUEST_LAYER_NONE)
        snprintf(out, MAP_TEXT_MAX, "%s", host_text("map.no_layer", "No data layer"));
    else
        map_name(mem, size, GUEST_NAMES_LAYER, layer, host_text("map.layer_n", "Layer"), out);
}

int map_pattern_index(uint16_t pattern, int x, int y)
{
    int row = (y & 1) ? pattern >> 8 : pattern & 0xFF;
    return (x & 1) ? row >> 4 : row & 15;
}

/* ---- cell fields -------------------------------------------------------- */

static MapField *field(MapField *f, int *n, int layer, const char *label)
{
    MapField *out = &f[(*n)++];
    out->layer = layer;
    snprintf(out->label, sizeof out->label, "%s", label);
    out->value[0] = '\0';
    return out;
}

static void civ_text(const uint8_t *mem, size_t size, const GuestCell *c,
                     char out[MAP_TEXT_MAX])
{
    char a[MAP_TEXT_MAX], b[MAP_TEXT_MAX];
    if (c->civ & 0x20) {
        map_name(mem, size, GUEST_NAMES_TERRAFORMER, c->civ & 7, "Terraformer",
                out);
    } else if (!c->civ) {
        snprintf(out, MAP_TEXT_MAX, "%s",
                 c->inhabited ? host_text("map.light", "Lightly Inhabited") : host_text("map.no_sapients", "No Sapients"));
    } else {
        int species = rd16(mem, SIMEARTH_SYM_SAPIENT_SPECIES_WORD_LINEAR);
        map_name(mem, size, GUEST_NAMES_SPECIES, species, host_text("map.species_n", "Species"), a);
        map_name(mem, size, GUEST_NAMES_TECH, c->civ >> 2, host_text("map.tech_n", "Tech"), b);
        snprintf(out, MAP_TEXT_MAX, "%.24s, %.24s", a, b);
    }
}

int map_cell_fields(const uint8_t *mem, size_t size, const GuestCell *c,
                    MapField out[MAP_FIELDS_MAX])
{
    int n = 0;
    if (!mem || size < LEGEND_MIN_MEM) return 0;
    uint16_t id = rd16(mem, SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR);
    MapField *f = field(out, &n, GUEST_LAYER_BIOMES, host_text("map.surface", "Surface"));
    if (c->surface >= GUEST_SURFACE_SHELF)
        snprintf(f->value, sizeof f->value, "%s", map_water_name(c->surface));
    else if (c->biome && c->daisies)
        snprintf(f->value, sizeof f->value, "Daisies");
    else
        map_name(mem, size, GUEST_NAMES_BIOME, c->biome, host_text("map.biome_n", "Biome"), f->value);

    f = field(out, &n, GUEST_LAYER_TERRAIN, c->meters > 0 ? host_text("map.altitude", "Altitude") : host_text("map.depth", "Depth"));
    snprintf(f->value, sizeof f->value, host_text("map.meters", "%d m"),
             c->meters > 0 ? c->meters : -c->meters);

    f = field(out, &n, GUEST_LAYER_AIR_TEMP, host_text("map.heat", "Heat"));
    snprintf(f->value, sizeof f->value, "%d \xC2\xB0" "C",
             guest_grid_celsius(c->coarse[GUEST_COARSE_AIR_TEMP], id));

    f = field(out, &n, GUEST_LAYER_WIND, host_text("map.wind", "Wind"));
    int v = c->coarse[GUEST_COARSE_WIND];
    snprintf(f->value, sizeof f->value, "%s", v ? map_direction_name(v - 1) : host_text("map.calm", "calm"));

    f = field(out, &n, GUEST_LAYER_RAIN, host_text("map.rain", "Rain"));
    v = c->coarse[GUEST_COARSE_RAIN];
    snprintf(f->value, sizeof f->value, host_text("map.rain_value", "%d.%d cm/yr"), v / 10, v % 10);

    f = field(out, &n, GUEST_LAYER_DRIFT, host_text("map.magma", "Magma"));
    v = c->coarse[GUEST_COARSE_DRIFT];
    if (v & 0xF0)
        snprintf(f->value, sizeof f->value, host_text("map.drift_value", "%s %d cm/year"), map_direction_name(v),
                 v >> 4);
    else
        snprintf(f->value, sizeof f->value, "%s", host_text("map.stable", "stable"));

    /* The game keeps these two layers for sea only.  Its readout shows neither,
     * so the scale and the direction names are taken over from air. */
    f = field(out, &n, GUEST_LAYER_SEA_TEMP, host_text("map.sea_heat", "Sea heat"));
    v = c->coarse[GUEST_COARSE_SEA_TEMP];
    if (c->water)
        snprintf(f->value, sizeof f->value, host_text("map.degrees_derived", "%d \xC2\xB0" "C (derived)"),
                 guest_grid_celsius((uint8_t)v, id));
    else
        snprintf(f->value, sizeof f->value, "%s", host_text("map.land", "land"));
    f = field(out, &n, GUEST_LAYER_CURRENTS, host_text("map.current", "Current"));
    v = c->coarse[GUEST_COARSE_CURRENT];
    if (c->water && v)
        snprintf(f->value, sizeof f->value, host_text("map.derived", "%s (derived)"), map_direction_name(v - 1));
    else
        snprintf(f->value, sizeof f->value, "%s", c->water ? host_text("map.no_current", "none") : host_text("map.land", "land"));

    f = field(out, &n, GUEST_LAYER_LIFE, host_text("map.life", "Life"));
    if (c->life)
        map_name(mem, size, GUEST_NAMES_LIFE, c->life >> 4, host_text("map.class_n", "Class"), f->value);
    else
        snprintf(f->value, sizeof f->value, "%s", host_text("map.no_animals", "No Animals"));

    f = field(out, &n, GUEST_LAYER_CIVILIZATION, host_text("map.sapients", "Sapients"));
    civ_text(mem, size, c, f->value);
    if (c->civ && !(c->civ & 0x20)) {
        f = field(out, &n, GUEST_LAYER_CIVILIZATION, host_text("map.pop", "Pop"));
        if (c->civ & 3)
            snprintf(f->value, sizeof f->value, host_text("map.millions", "%d million"),
                     (c->civ & 3) * (c->civ >> 2));
        else
            snprintf(f->value, sizeof f->value, "%s", host_text("map.travelling", "Travelling"));
    }

    f = field(out, &n, GUEST_LAYER_EVENTS, host_text("map.event", "Event"));
    v = c->coarse[GUEST_COARSE_EVENT];
    if (v)
        map_name(mem, size, GUEST_NAMES_EVENT, v >> 4, host_text("map.event", "Event"), f->value);
    else
        snprintf(f->value, sizeof f->value, "%s", host_text("map.no_event", "none"));
    return n;
}

/* ---- legend ------------------------------------------------------------- */

/* Add count patterns starting at a color table word. */
static MapLegendRow *legend_row(const uint8_t *mem, MapLegend *l, int first,
                                int count)
{
    MapLegendRow *r = &l->row[l->rows++];
    r->count = count;
    for (int i = 0; i < count; i++)
        r->pattern[i] = rd16(mem, SIMEARTH_SYM_MAP_COLOR_TABLES_LINEAR +
                                  2u * (uint32_t)(first + i));
    r->text[0] = '\0';
    return r;
}

static void legend_text(MapLegend *l, const char *text)
{
    MapLegendRow *r = &l->row[l->rows++];
    r->count = 0;
    snprintf(r->text, sizeof r->text, "%s", text);
}

static int legend_ramp(const uint8_t *mem, MapLegend *l, int first, int count,
                       const char *text)
{
    MapLegendRow *r = legend_row(mem, l, first, count);
    snprintf(r->text, sizeof r->text, "%s", text);
    return l->rows;
}

/* The bitmap the Map window draws for an event type (fn_0928D).  fn_08913 loads
 * 6 rows in mode E and 8 in mode V.  Returns the rows, or 0 when the type has no
 * icon or the table looks wrong. */
static int event_icon(const uint8_t *mem, int type, uint8_t *out)
{
    int i = (int8_t)mem[SIMEARTH_SYM_MAP_EVENT_ICON_INDEX_TABLE_LINEAR + type];
    if (i < 0 || i >= (int)SIMEARTH_SYM_MAP_EVENT_ICON_TABLE_SIZE / 4) return 0;
    uint32_t slot = SIMEARTH_SYM_MAP_EVENT_ICON_TABLE_LINEAR + 4u * (uint32_t)i;
    uint32_t at = (uint32_t)rd16(mem, slot + 2) * 16u + rd16(mem, slot);
    if (at < 0x500 || at + 4u + 4u * MAP_ICON_H_MAX > LEGEND_MIN_MEM) return 0;
    int h = rd16(mem, at + 2);
    if (rd16(mem, at) != MAP_ICON_W || (h != 6 && h != MAP_ICON_H_MAX)) return 0;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = mem + at + 4 + 4 * y;      /* plane 3 first */
        for (int x = 0; x < MAP_ICON_W; x++) {
            int c = 0;
            for (int p = 0; p < 4; p++) c = c << 1 | ((row[p] >> (7 - x)) & 1);
            *out++ = (uint8_t)c;
        }
    }
    return h;
}

/* The land ramp of the terrain layer slides with the planet's age while it is
 * in Geologic time (fn_09CA6). */
static int terrain_shift(const uint8_t *mem)
{
    if (rd16(mem, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR) !=
        GUEST_TIMESCALE_GEOLOGIC) return 8;
    uint32_t at = SIMEARTH_SYM_SCENARIO_TIME_AGE_LINEAR;
    uint32_t age = rd16(mem, at) | ((uint32_t)rd16(mem, at + 2) << 16);
    return age >> 4 < 8 ? (int)(age >> 4) : 8;
}

/* Land by altitude, as the terrain and ocean layers draw it.  Takes every
 * second level when needed, so the ramp fits. */
static void legend_land(const uint8_t *mem, MapLegend *l, int sea)
{
    int first = sea < 0 ? 0 : sea + 1, k = COL_TERRAIN_LAND + terrain_shift(mem);
    if (first > 31) return;
    MapLegendRow *r = legend_row(mem, l, 0, 0);
    for (int e = first; e < 32; e += 32 - first > 16 ? 2 : 1)
        r->pattern[r->count++] = rd16(mem, SIMEARTH_SYM_MAP_COLOR_TABLES_LINEAR +
                                           2u * (uint32_t)(k + e));
    snprintf(r->text, sizeof r->text, "%s", host_text("map.key.land", "Land, low-high"));
}

/* Codes run 1 = N clockwise to 8 = NW, which is what the Edit view and the
 * game's readout show.  The Map window uses the code as a 0-based arrow number,
 * so its arrows are one step off. */
static void legend_turned(MapLegend *l)
{
    legend_text(l, host_text("map.key.turned", "The game draws them turned"));
    legend_text(l, host_text("map.key.turned2", "45\xC2\xB0 clockwise in this window"));
}

/* Text rows for layers drawn as arrows or viewed in the Edit window. */
static void legend_scale(MapLegend *l, int layer, uint16_t id, int map_window)
{
    char t[MAP_TEXT_MAX];
    switch (layer) {
    case GUEST_LAYER_SEA_TEMP:
    case GUEST_LAYER_AIR_TEMP:
        snprintf(t, sizeof t, host_text("map.key.range", "Range %d to %d \xC2\xB0" "C"),
                 guest_grid_celsius(0, id), guest_grid_celsius(255, id));
        legend_text(l, t);
        if (layer == GUEST_LAYER_SEA_TEMP) legend_text(l, host_text("map.key.degrees", "Degrees are derived"));
        break;
    case GUEST_LAYER_RAIN:
        legend_text(l, host_text("map.key.rain", "Range 0.0 to 25.5 cm/yr"));
        break;
    case GUEST_LAYER_DRIFT:
        legend_text(l, host_text("map.key.drift", "Arrow: drift direction"));
        legend_text(l, host_text("map.key.no_arrow", "No arrow: stable"));
        break;
    case GUEST_LAYER_CURRENTS:
        legend_text(l, host_text("map.key.current", "Arrow: current direction"));
        legend_text(l, host_text("map.key.dir_derived", "Direction names are derived"));
        if (map_window) legend_turned(l);
        break;
    case GUEST_LAYER_WIND:
        legend_text(l, host_text("map.key.wind", "Arrow: wind, as the game"));
        legend_text(l, host_text("map.key.wind2", "names it (from or to: unknown)"));
        if (map_window) legend_turned(l);
        break;
    default:
        break;
    }
}

void map_legend_build(const uint8_t *mem, size_t size, const GuestMapHit *hit,
                      MapLegend *l)
{
    char t[MAP_TEXT_MAX], a[MAP_TEXT_MAX], b[MAP_TEXT_MAX];
    memset(l, 0, sizeof *l);
    if (!mem || size < LEGEND_MIN_MEM || hit->view == GUEST_VIEW_NONE) return;
    map_layer_name(mem, size, hit->layer, l->title);
    uint16_t id = rd16(mem, SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR);
    /* The pattern layout is checked for these two display modes only. */
    int mode = mem[SIMEARTH_SYM_DISPLAY_MODE_CODE_LINEAR];
    if (hit->view == GUEST_VIEW_EDIT) {
        legend_scale(l, hit->layer, id, 0);
        return;
    }
    if (mode != 0 && mode != 8) {
        legend_text(l, host_text("map.key.none", "No color key in this mode"));
        return;
    }

    int lo = guest_grid_celsius(0, id), hi = guest_grid_celsius(255, id);
    int sel = rd16(mem, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR);
    int sea = (int16_t)rd16(mem, SIMEARTH_SYM_DISPLAYED_SEA_LEVEL_WORD_LINEAR);
    if (sea > 31) sea = 31;
    switch (hit->layer) {
    case GUEST_LAYER_TERRAIN:
        if (sea >= 0) {
            int n = sea + 1 < 16 ? sea + 1 : 16;
            legend_ramp(mem, l, COL_TERRAIN_SEA + 32 - n, n, host_text("map.key.sea", "Sea, deep-shallow"));
        }
        legend_land(mem, l, sea);
        break;
    case GUEST_LAYER_EVENTS:
        /* 13..15 repeat the names of earlier events. */
        for (int i = 0; i < 13; i++) {
            MapLegendRow *r = legend_row(mem, l, 0, 0);
            r->icon_h = event_icon(mem, i, r->icon);
            map_name(mem, size, GUEST_NAMES_EVENT, i, host_text("map.event", "Event"), r->text);
        }
        break;
    case GUEST_LAYER_SEA_TEMP:
        snprintf(t, sizeof t, host_text("map.key.degrees_range", "%d to %d \xC2\xB0" "C"), lo, hi);
        legend_ramp(mem, l, COL_TEMP, 16, t);
        legend_text(l, host_text("map.key.degrees", "Degrees are derived"));
        legend_land(mem, l, sea);
        break;
    case GUEST_LAYER_AIR_TEMP:
        snprintf(t, sizeof t, host_text("map.key.sea_degrees", "Sea %d..%d \xC2\xB0" "C"), lo, hi);
        legend_ramp(mem, l, COL_TEMP, 16, t);
        snprintf(t, sizeof t, host_text("map.key.land_degrees", "Land %d..%d \xC2\xB0" "C"), lo, hi);
        legend_ramp(mem, l, COL_TEMP + 16, 16, t);
        break;
    case GUEST_LAYER_RAIN:
        legend_ramp(mem, l, COL_RAIN, 16, host_text("map.key.rain_sea", "Sea 0-25 cm/yr"));
        legend_ramp(mem, l, COL_RAIN + 16, 16, host_text("map.key.rain_land", "Land 0-25 cm/yr"));
        break;
    case GUEST_LAYER_CIVILIZATION:
        for (int i = 1; i < 8; i++) {
            MapLegendRow *r = legend_row(mem, l, COL_CIV + i - 1, 1);
            map_name(mem, size, GUEST_NAMES_TECH, i, host_text("map.tech_n", "Tech"), r->text);
        }
        legend_ramp(mem, l, COL_CIV + 16, 1, "Terraformer");
        break;
    case GUEST_LAYER_BIOMES:
        if (id == 11) {
            /* What tells the seven daisy values apart is not documented. */
            legend_ramp(mem, l, COL_DAISY + 1, 7, "Daisies");
            break;
        }
        for (int i = 1; i < 8; i++) {
            MapLegendRow *r = legend_row(mem, l, COL_BIOME + i, 1);
            map_name(mem, size, GUEST_NAMES_BIOME, i, host_text("map.biome_n", "Biome"), r->text);
        }
        break;
    case GUEST_LAYER_LIFE:
        if (sel == GUEST_TIMESCALE_GEOLOGIC) {
            /* The game colors by bits 2..4, enough for the first two classes. */
            map_name(mem, size, GUEST_NAMES_LIFE, 0, host_text("map.class_n", "Class"), t);
            legend_ramp(mem, l, COL_LIFE, 3, t);
            map_name(mem, size, GUEST_NAMES_LIFE, 1, host_text("map.class_n", "Class"), t);
            legend_ramp(mem, l, COL_LIFE + 3, 4, t);
            legend_text(l, host_text("map.key.later", "Later life reuses these"));
            break;
        }
        for (int i = 0; i < 8; i++) {
            MapLegendRow *r = legend_row(mem, l, COL_LIFE + i, 1);
            map_name(mem, size, GUEST_NAMES_LIFE, 2 * i, host_text("map.class_n", "Class"), a);
            map_name(mem, size, GUEST_NAMES_LIFE, 2 * i + 1, host_text("map.class_n", "Class"), b);
            snprintf(r->text, sizeof r->text, "%.28s, %.28s", a, b);
        }
        break;
    default:
        legend_scale(l, hit->layer, id, 1);
        break;
    }
}
