/* Map viewer colors and patterns; see map_palette.h. */
#include "map_palette.h"

#include "guest_map_view.h"
#include "map_classes.h"

static const uint8_t g_pattern[MAP_PATTERN_COUNT][8] = {
    { 0, 0, 0, 0, 0, 0, 0, 0 },                                 /* plain */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3C },         /* long dashes */
    { 0x80, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00 },         /* few dots */
    { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },         /* rising */
    { 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },         /* falling */
    { 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00 },         /* level */
    { 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88 },         /* upright */
    { 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },         /* crossed */
    { 0xFF, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },         /* squares */
    { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 },         /* many dots */
    { 0x00, 0x60, 0x60, 0x00, 0x00, 0x06, 0x06, 0x00 },         /* blobs */
    { 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },         /* wide level */
    { 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0 },         /* wide upright */
    { 0x10, 0x28, 0x44, 0x82, 0x01, 0x00, 0x00, 0x00 },         /* waves */
    { 0x00, 0x10, 0x10, 0x7C, 0x10, 0x10, 0x00, 0x00 },         /* pluses */
    { 0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08 },         /* bricks */
    { 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F },         /* checks */
    { 0x00, 0x3C, 0x42, 0x42, 0x42, 0x42, 0x3C, 0x00 },         /* rings */
    { 0x10, 0x38, 0x7C, 0xFE, 0x00, 0x00, 0x00, 0x00 },         /* peaks */
    { 0x11, 0x22, 0x44, 0x88, 0x11, 0x22, 0x44, 0x88 },         /* close rising */
};

#define RGB(v) (0xFF000000u | 0x##v##u)
#define LAND_NONE { RGB(6E6658), 0 }    /* nothing to show here */
#define SEA_NONE  { RGB(25405F), 1 }

/* Sixteen colors for kinds without an order. */
#define KINDS \
    { RGB(E69F00), 2 },  { RGB(56B4E9), 3 },  { RGB(1FA37A), 4 }, \
    { RGB(F0E442), 5 },  { RGB(4F72E0), 6 },  { RGB(D55E00), 7 }, \
    { RGB(CC79A7), 8 },  { RGB(E6E6E6), 9 },  { RGB(8C4B2F), 10 }, \
    { RGB(9BD34B), 11 }, { RGB(7B4FA8), 12 }, { RGB(F7B6A0), 13 }, \
    { RGB(0B7285), 14 }, { RGB(B5A642), 15 }, { RGB(C2255C), 16 }, \
    { RGB(A9D6E5), 17 }

#define DIRECTIONS \
    { RGB(E6A01E), 6 },  { RGB(8CC63F), 3 },  { RGB(1FA37A), 5 }, \
    { RGB(56B4E9), 4 },  { RGB(4F72E0), 12 }, { RGB(A06CD5), 19 }, \
    { RGB(DB6FA8), 11 }, { RGB(E0673A), 13 }

/* Dark to light. */
#define HEAT \
    { RGB(1F1147), 0 },  { RGB(4B0F6D), 2 },  { RGB(7D1F6E), 9 }, \
    { RGB(AE305C), 3 },  { RGB(D64D3F), 5 },  { RGB(F07C1E), 7 }, \
    { RGB(FBB03B), 6 },  { RGB(F9E27D), 14 }

static const struct { uint32_t color; uint8_t pattern; }
g_style[GUEST_LAYER_COUNT][MAP_CLASSES_MAX] = {
    [GUEST_LAYER_TERRAIN] = {
        { RGB(173A6B), 0 }, { RGB(2F639F), 1 }, { RGB(6CA6D3), 5 },
        { RGB(3F7D4A), 2 }, { RGB(7FA650), 9 }, { RGB(C2B45E), 3 },
        { RGB(E0C39B), 7 }, { RGB(F7F3EA), 18 }
    },
    [GUEST_LAYER_EVENTS] = { LAND_NONE, SEA_NONE, KINDS },
    [GUEST_LAYER_DRIFT] = { LAND_NONE, DIRECTIONS },
    [GUEST_LAYER_SEA_TEMP] = { { RGB(6E6658), 10 }, HEAT },
    [GUEST_LAYER_CURRENTS] = { LAND_NONE, SEA_NONE, DIRECTIONS },
    [GUEST_LAYER_AIR_TEMP] = { HEAT },
    [GUEST_LAYER_RAIN] = {      /* light to dark */
        { RGB(F6EFC8), 0 }, { RGB(D3E8AE), 2 }, { RGB(9DD6B0), 9 },
        { RGB(5FBFBF), 3 }, { RGB(3599C4), 5 }, { RGB(2A6FB3), 7 },
        { RGB(27489A), 6 }, { RGB(16205E), 14 }
    },
    [GUEST_LAYER_WIND] = { LAND_NONE, DIRECTIONS },
    [GUEST_LAYER_CIVILIZATION] = {
        LAND_NONE, SEA_NONE, { RGB(B9AE95), 2 },
        { RGB(8C4B2F), 10 }, { RGB(D55E00), 3 }, { RGB(E69F00), 5 },
        { RGB(F0E442), 7 }, { RGB(1FA37A), 6 }, { RGB(56B4E9), 4 },
        { RGB(CC79A7), 8 }, { RGB(E6E6E6), 9 }, { RGB(C2255C), 16 }
    },
    [GUEST_LAYER_BIOMES] = {
        { RGB(8A8178), 0 }, { RGB(EDF2F4), 2 }, { RGB(4F8F7B), 18 },
        { RGB(E8C872), 9 }, { RGB(B5CC52), 6 }, { RGB(3E9142), 14 },
        { RGB(7C9A2E), 3 }, { RGB(155D2E), 7 },
        { RGB(6CA6D3), 5 }, { RGB(2F639F), 1 }, { RGB(173A6B), 13 },
        { RGB(F5EFE0), 17 }
    },
    [GUEST_LAYER_LIFE] = { LAND_NONE, SEA_NONE, KINDS },
};

/* A third of the way to black or white, whichever is further away. */
static uint32_t ink_for(uint32_t c)
{
    unsigned r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    unsigned to = 3 * r + 6 * g + b > 1100 ? 0 : 255;
    r = (r * 5 + to * 3) / 8;
    g = (g * 5 + to * 3) / 8;
    b = (b * 5 + to * 3) / 8;
    return 0xFF000000u | r << 16 | g << 8 | b;
}

MapStyle map_palette_style(int layer, int cls)
{
    MapStyle s = { 0xFF000000u, 0xFFFFFFFFu, 0 };
    if (layer < 0 || layer >= GUEST_LAYER_COUNT || cls < 0 ||
        cls >= MAP_CLASSES_MAX || !g_style[layer][cls].color) return s;
    s.color = g_style[layer][cls].color;
    s.ink = ink_for(s.color);
    s.pattern = g_style[layer][cls].pattern;
    return s;
}

const uint8_t *map_pattern_rows(int pattern)
{
    return g_pattern[pattern > 0 && pattern < MAP_PATTERN_COUNT ? pattern : 0];
}
