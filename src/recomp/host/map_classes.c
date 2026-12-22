/* Map viewer classes; see map_classes.h. */
#include "map_classes.h"

#include "guest_state.h"
#include "host_text.h"

#include <stdio.h>
#include <string.h>

/* 3 is unused by the game. */
static const uint8_t g_layers[] = {
    GUEST_LAYER_TERRAIN, GUEST_LAYER_EVENTS, GUEST_LAYER_DRIFT,
    GUEST_LAYER_SEA_TEMP, GUEST_LAYER_CURRENTS, GUEST_LAYER_AIR_TEMP,
    GUEST_LAYER_RAIN, GUEST_LAYER_WIND, GUEST_LAYER_CIVILIZATION,
    GUEST_LAYER_BIOMES, GUEST_LAYER_LIFE
};

enum { LAND_BANDS = 5, LAND_BAND_LEVELS = 3, VALUE_BANDS = 8 };
/* Class numbers with a meaning of their own. */
enum { TERRAIN_DEEP, TERRAIN_OCEAN, TERRAIN_SHELF, TERRAIN_LAND };
enum { NONE_LAND, NONE_SEA, FIRST_KIND };       /* events, currents, life */
enum { CIV_LIGHT = FIRST_KIND, CIV_TECH, CIV_TERRAFORMER = CIV_TECH + 8 };
enum { BIOME_SHELF = 8, BIOME_OCEAN, BIOME_DEEP, BIOME_DAISIES };

typedef char classes_fit[FIRST_KIND + 16 <= MAP_CLASSES_MAX ? 1 : -1];

int map_layer_count(void) { return (int)sizeof g_layers; }

int map_layer_at(int index)
{
    return index >= 0 && index < map_layer_count() ? g_layers[index]
                                                   : GUEST_LAYER_NONE;
}

static int class_of(const GuestCell *c, int layer, int level_meters)
{
    int v, none = c->water ? NONE_SEA : NONE_LAND;
    switch (layer) {
    case GUEST_LAYER_TERRAIN:
        if (c->surface == GUEST_SURFACE_SHELF) return TERRAIN_SHELF;
        if (c->surface == GUEST_SURFACE_OCEAN) return TERRAIN_OCEAN;
        if (c->surface == GUEST_SURFACE_DEEP_SEA) return TERRAIN_DEEP;
        v = c->meters > 0 ? c->meters / level_meters / LAND_BAND_LEVELS : 0;
        return TERRAIN_LAND + (v < LAND_BANDS ? v : LAND_BANDS - 1);
    case GUEST_LAYER_EVENTS:
        v = c->coarse[GUEST_COARSE_EVENT];
        return v ? FIRST_KIND + (v >> 4) : none;
    case GUEST_LAYER_DRIFT:
        v = c->coarse[GUEST_COARSE_DRIFT];
        return v & 0xF0 ? 1 + (v & 7) : 0;
    case GUEST_LAYER_SEA_TEMP:
        return c->water ? 1 + c->coarse[GUEST_COARSE_SEA_TEMP] / 32 : 0;
    case GUEST_LAYER_CURRENTS:
        v = c->coarse[GUEST_COARSE_CURRENT];
        return c->water && v ? FIRST_KIND + ((v - 1) & 7) : none;
    case GUEST_LAYER_AIR_TEMP:
        return c->coarse[GUEST_COARSE_AIR_TEMP] / 32;
    case GUEST_LAYER_RAIN:
        return c->coarse[GUEST_COARSE_RAIN] / 32;
    case GUEST_LAYER_WIND:
        v = c->coarse[GUEST_COARSE_WIND];
        return v ? 1 + ((v - 1) & 7) : 0;
    case GUEST_LAYER_CIVILIZATION:
        if (c->civ & 0x20) return CIV_TERRAFORMER;
        if (c->civ) return CIV_TECH + (c->civ >> 2);
        return c->inhabited ? CIV_LIGHT : none;
    case GUEST_LAYER_BIOMES:
        if (c->surface >= GUEST_SURFACE_SHELF)
            return BIOME_SHELF + (int)c->surface - GUEST_SURFACE_SHELF;
        return c->biome && c->daisies ? BIOME_DAISIES : c->biome;
    default:
        return c->life ? FIRST_KIND + (c->life >> 4) : none;
    }
}

/* ---- names -------------------------------------------------------------- */

static MapClass *add(MapClassGrid *g, const char *text)
{
    MapClass *c = &g->cls[g->classes++];
    c->listed = 1;
    snprintf(c->text, sizeof c->text, "%s", text);
    return c;
}

/* Classes for "nothing here", without a letter. */
static void add_none(MapClassGrid *g)
{
    add(g, host_text("mapview.none_land", "Land, none"));
    add(g, host_text("mapview.none_sea", "Sea, none"));
}

static void add_names(MapClassGrid *g, const uint8_t *mem, size_t size,
                      GuestNames table, int count, const char *fallback)
{
    char text[MAP_TEXT_MAX];
    for (int i = 0; i < count; i++) {
        map_name(mem, size, table, i, fallback, text);
        add(g, text);
    }
}

static void add_directions(MapClassGrid *g)
{
    for (int i = 0; i < 8; i++)
        add(g, map_direction_name(i))->arrow = i + 1;
}

static void add_heat(MapClassGrid *g, uint16_t id)
{
    char text[MAP_TEXT_MAX];
    for (int i = 0; i < VALUE_BANDS; i++) {
        snprintf(text, sizeof text,
                 host_text("mapview.heat", "%d to %d \xC2\xB0" "C"),
                 guest_grid_celsius((uint8_t)(32 * i), id),
                 guest_grid_celsius((uint8_t)(32 * i + 31), id));
        add(g, text);
    }
}

static void add_classes(MapClassGrid *g, const uint8_t *mem, size_t size,
                        uint16_t id, int daisies)
{
    char text[MAP_TEXT_MAX];
    int m = guest_grid_level_meters(id);
    switch (g->layer) {
    case GUEST_LAYER_TERRAIN:
        add(g, map_water_name(GUEST_SURFACE_DEEP_SEA));
        add(g, map_water_name(GUEST_SURFACE_OCEAN));
        add(g, map_water_name(GUEST_SURFACE_SHELF));
        for (int i = 0; i < LAND_BANDS; i++) {
            int from = i * LAND_BAND_LEVELS * m;
            if (i == 0)
                snprintf(text, sizeof text,
                         host_text("mapview.land_to", "Land to %d m"),
                         from + (LAND_BAND_LEVELS - 1) * m);
            else if (i < LAND_BANDS - 1)
                snprintf(text, sizeof text,
                         host_text("mapview.land_range", "Land %d-%d m"), from,
                         from + (LAND_BAND_LEVELS - 1) * m);
            else
                snprintf(text, sizeof text,
                         host_text("mapview.land_from", "Land from %d m"), from);
            add(g, text);
        }
        break;
    case GUEST_LAYER_EVENTS:
        add_none(g);
        add_names(g, mem, size, GUEST_NAMES_EVENT, 16, "Event");
        break;
    case GUEST_LAYER_DRIFT:
        add(g, host_text("mapview.stable", "Stable"));
        add_directions(g);
        break;
    case GUEST_LAYER_SEA_TEMP:
        add(g, host_text("mapview.land", "Land"));
        add_heat(g, id);
        break;
    case GUEST_LAYER_CURRENTS:
        add(g, host_text("mapview.land", "Land"));
        add(g, host_text("mapview.no_current", "No current"));
        add_directions(g);
        break;
    case GUEST_LAYER_AIR_TEMP:
        add_heat(g, id);
        break;
    case GUEST_LAYER_RAIN:
        for (int i = 0; i < VALUE_BANDS; i++) {
            int lo = 32 * i, hi = lo + 31;
            snprintf(text, sizeof text,
                     host_text("mapview.rain", "%d.%d to %d.%d cm/yr"), lo / 10,
                     lo % 10, hi / 10, hi % 10);
            add(g, text);
        }
        break;
    case GUEST_LAYER_WIND:
        add(g, host_text("mapview.calm", "Calm"));
        add_directions(g);
        break;
    case GUEST_LAYER_CIVILIZATION:
        add_none(g);
        add(g, host_text("mapview.light", "Lightly Inhabited"));
        add_names(g, mem, size, GUEST_NAMES_TECH, 8, "Tech");
        add(g, host_text("mapview.terraformer", "Terraformer"));
        break;
    case GUEST_LAYER_BIOMES:
        add_names(g, mem, size, GUEST_NAMES_BIOME, 8, "Biome");
        for (int i = 1; i < 8; i++) g->cls[i].listed = !daisies;
        add(g, map_water_name(GUEST_SURFACE_SHELF));
        add(g, map_water_name(GUEST_SURFACE_OCEAN));
        add(g, map_water_name(GUEST_SURFACE_DEEP_SEA));
        add(g, host_text("mapview.daisies", "Daisies"))->listed = daisies;
        break;
    default:
        add_none(g);
        add_names(g, mem, size, GUEST_NAMES_LIFE, 16, "Class");
        break;
    }
}

/* Classes before the first one with a letter or arrow. */
static int plain_classes(int layer)
{
    switch (layer) {
    case GUEST_LAYER_EVENTS: case GUEST_LAYER_CIVILIZATION:
    case GUEST_LAYER_CURRENTS: case GUEST_LAYER_LIFE:
        return FIRST_KIND;
    case GUEST_LAYER_DRIFT: case GUEST_LAYER_WIND: case GUEST_LAYER_SEA_TEMP:
        return 1;
    default:
        return 0;
    }
}

/* ---- notes -------------------------------------------------------------- */

static void note(MapClassGrid *g, const char *text, const char *before)
{
    size_t n = strlen(g->notes);
    snprintf(g->notes + n, sizeof g->notes - n, "%s%s", n ? before : "", text);
}

/* Stages that write each layer: docs/SIMULATION.md, sections 3 and 4. */
static int layer_idle(int layer, int timescale)
{
    switch (layer) {
    case GUEST_LAYER_DRIFT:
        return timescale != GUEST_TIMESCALE_GEOLOGIC &&
               timescale != GUEST_TIMESCALE_EVOLUTION;
    case GUEST_LAYER_RAIN: case GUEST_LAYER_WIND: case GUEST_LAYER_CURRENTS:
    case GUEST_LAYER_CIVILIZATION:
        return timescale == GUEST_TIMESCALE_DAISYWORLD;
    default:
        return 0;
    }
}

static void add_notes(MapClassGrid *g, const uint8_t *mem, size_t size,
                      int timescale)
{
    /* The inspector's own words on ranges, arrows and derived values. */
    GuestMapHit edit = { GUEST_VIEW_EDIT, 0, 0, g->layer };
    MapLegend l;
    map_legend_build(mem, size, &edit, &l);
    for (int i = 0; i < l.rows; i++) {
        /* Its rows start a sentence with a capital, or continue one. */
        int start = l.row[i].text[0] >= 'A' && l.row[i].text[0] <= 'Z';
        note(g, l.row[i].text, start ? ".  " : " ");
    }
    if (g->block > 1)
        note(g, host_text("mapview.coarse", "Each value covers 2x2 cells"), ".  ");
    if (g->layer == GUEST_LAYER_BIOMES && timescale == GUEST_TIMESCALE_DAISYWORLD)
        note(g, host_text("mapview.daisy_kinds",
             "The game has seven daisy values; their meaning is not known"), ".  ");
    if (layer_idle(g->layer, timescale))
        note(g, host_text("mapview.idle",
             "Not simulated on this planet in its current time scale"), ".  ");
    if (g->notes[0]) note(g, ".", "");
}

/* ---- public ------------------------------------------------------------- */

int map_classes_build(const uint8_t *mem, size_t size, int layer,
                      MapClassGrid *g)
{
    static const char codes[] = "123456789ABCDEFG";
    int seen[MAP_CLASSES_MAX] = { 0 };
    GuestState s;
    memset(g, 0, sizeof *g);
    if (layer < 0 || layer >= GUEST_LAYER_COUNT ||
        !memchr(g_layers, layer, sizeof g_layers) ||
        !guest_state_read(mem, size, &s)) return 0;
    int m = guest_grid_level_meters(s.scenario_id);
    int daisies = s.timescale == GUEST_TIMESCALE_DAISYWORLD;
    g->layer = layer;
    g->block = layer == GUEST_LAYER_TERRAIN || layer == GUEST_LAYER_BIOMES ||
               layer == GUEST_LAYER_LIFE || layer == GUEST_LAYER_CIVILIZATION
               ? 1 : 2;
    g->coast = layer == GUEST_LAYER_DRIFT || layer == GUEST_LAYER_WIND ||
               layer == GUEST_LAYER_AIR_TEMP || layer == GUEST_LAYER_RAIN;
    map_layer_name(mem, size, layer, g->title);
    add_classes(g, mem, size, s.scenario_id, daisies);
    for (int x = 0; x < GUEST_GRID_W; x++) {
        for (int y = 0; y < GUEST_GRID_H_CELLS; y++) {
            GuestCell c;
            guest_grid_cell(mem, size, x, y, &c);
            int k = class_of(&c, layer, m);
            g->cell[x][y] = (uint8_t)k;
            g->water[x][y] = (uint8_t)c.water;
            seen[k] = 1;
        }
    }
    int plain = plain_classes(layer);
    for (int i = plain; i < g->classes; i++)
        if (!g->cls[i].arrow && i - plain < (int)sizeof codes - 1)
            g->cls[i].code = codes[i - plain];
    /* The game repeats earlier names for event types 13..15, and its map has no
     * color for technology 0, so list those only when they occur. */
    if (layer == GUEST_LAYER_EVENTS)
        for (int i = 13; i < 16; i++) g->cls[FIRST_KIND + i].listed = seen[FIRST_KIND + i];
    if (layer == GUEST_LAYER_CIVILIZATION) g->cls[CIV_TECH].listed = seen[CIV_TECH];
    add_notes(g, mem, size, s.timescale);
    return 1;
}
