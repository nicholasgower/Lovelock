/*
 * map_inspector_test.c - planet grid decoder, pointer mapping, cell text,
 * legends and the inspector page (issue #53).  Game-free: every byte of guest
 * memory used here is made up.  Built and run by tools/map_inspector_test.py.
 *
 *   map_inspector_test              run the checks
 *   map_inspector_test cells FILE   print every cell of a 640 KB memory image
 */
#include "host_tests/host_test.h"
#include "host_tests/layout_audit.h"
#include "host/map_inspector.h"
#include "recomp_symbols.h"
#include "ui_geometry.h"

#define MEM 0xA0000u
#define SYM(name) SIMEARTH_SYM_##name##_LINEAR

static uint8_t g_mem[MEM], g_copy[MEM];
static uint8_t g_palette[48];

static void w16(uint32_t at, unsigned v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}

static void far_ptr(uint32_t at, uint32_t linear)
{
    w16(at, linear & 15);
    w16(at + 2, linear >> 4);
}

static void names(uint32_t table, int count, const char *prefix, uint32_t text)
{
    for (int i = 0; i < count; i++, text += 24) {
        snprintf((char *)g_mem + text, 24, "%s%d", prefix, i);
        far_ptr(table + 4u * (uint32_t)i, text);
    }
}

#define BLOCKS 0x20000u
static uint32_t object_at(int window, int object)
{
    return BLOCKS + 0x1000u * (uint32_t)window + 0x100u + 0x30u * (uint32_t)object;
}

static void object(int window, int obj, int x0, int y0, int x1, int y1)
{
    uint32_t at = object_at(window, obj);
    w16(at + 4, (unsigned)x0 & 0xFFFF);
    w16(at + 6, (unsigned)y0 & 0xFFFF);
    w16(at + 8, (unsigned)x1 & 0xFFFF);
    w16(at + 10, (unsigned)y1 & 0xFFFF);
}

static void window(int id, int objects)
{
    uint32_t block = BLOCKS + 0x1000u * (uint32_t)id;
    far_ptr(SYM(UI_WINDOW_TABLE) + 0x1Du * (uint32_t)id, block);
    w16(block, (unsigned)objects);
    for (int i = 0; i < objects; i++)
        w16(block + 2 + 2 * (uint32_t)i, object_at(id, i) - block);
}

static void stack(int a, int b, int c)
{
    uint32_t at = SYM(UI_WINDOW_STACK);
    w16(at, (unsigned)a);
    w16(at + 2, (unsigned)b);
    w16(at + 4, (unsigned)c);
    w16(at + 6, 0x8000);
}

/* Map window with its frame at x, y: the same shape as the game's. */
static void place_map(int x, int y)
{
    object(1, 0, x, y, x + 514, y + 255);
    object(1, 3, x + 1, y + 16, x + 513, y + 16 + 192);
}

static void put_cell(int x, int y, unsigned primary, unsigned life)
{
    w16(SYM(PLANET_PRIMARY_CELL_GRID) + 2u * (uint32_t)(x * 64 + y), primary);
    g_mem[SYM(PLANET_CELL_BYTE_GRID) + (uint32_t)(x * 64 + y)] = (uint8_t)life;
}

static void put_coarse(uint32_t grid, int x, int y, unsigned v)
{
    g_mem[grid + (uint32_t)((x / 2) * 32 + y / 2)] = (uint8_t)v;
}

static void reset(void)
{
    memset(g_mem, 0, sizeof g_mem);
    w16(SYM(SCENARIO_SELECTOR_WORD), 4);
    w16(SYM(SCENARIO_ID_WORD), 8);
    w16(SYM(SEA_LEVEL_WORD), 10);
    w16(SYM(DISPLAYED_SEA_LEVEL_WORD), 10);
    w16(SYM(UI_OPEN_MENU_INDEX), 0xFFFF);
    w16(SYM(MAP_TILE_HEIGHT_WORD), 6);
    w16(SYM(EDIT_TILE_WIDTH_WORD), 16);
    w16(SYM(EDIT_TILE_HEIGHT_WORD), 16);
    w16(SYM(SAPIENT_SPECIES_WORD), 13);
    names(SYM(BIOME_NAME_TABLE), 8, "Biome", 0x30000);
    names(SYM(LIFE_CLASS_NAME_TABLE), 16, "Life", 0x30100);
    names(SYM(TECH_LEVEL_NAME_TABLE), 8, "Tech", 0x30300);
    names(SYM(MAP_EVENT_NAME_TABLE), 16, "Event", 0x30400);
    names(SYM(SAPIENT_SPECIES_NAME_TABLE), 16, "Species", 0x30600);
    names(SYM(TERRAFORMER_NAME_TABLE), 8, "Terra", 0x30800);
    names(SYM(GRAPH_VIEW_TITLE_TABLE), 12, "Layer", 0x30900);
    for (int i = 0; i < 249; i++)
        w16(SYM(MAP_COLOR_TABLES) + 2u * (uint32_t)i, (unsigned)i);
    window(0, 0x18);
    window(1, 4);
    window(5, 1);
    object(0, 0, 15, 26, 417, 331);
    object(0, 0x17, 64, 42, 415, 317);
    place_map(87, 76);
    object(5, 0, 200, 120, 300, 200);
    stack(1, 0, 0x8000);
    for (int i = 0; i < 48; i++) g_palette[i] = (uint8_t)(i * 5);
}

/* ---- decoder ------------------------------------------------------------ */

static void test_bounds(void)
{
    static const int bad[][2] = {
        { -1, 0 }, { 0, -1 }, { 128, 0 }, { 0, 64 }, { 1 << 30, 1 << 30 },
        { -2147483647, 3 }
    };
    uint16_t w = 0x1234;
    uint8_t b = 0x56;
    GuestCell c;
    reset();
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int x = bad[i][0], y = bad[i][1];
        CHECK(!guest_grid_primary(g_mem, MEM, x, y, &w));
        CHECK(!guest_grid_life(g_mem, MEM, x, y, &b));
        CHECK(!guest_grid_coarse(g_mem, MEM, GUEST_COARSE_RAIN, x, y, &b));
        CHECK(!guest_grid_cell(g_mem, MEM, x, y, &c));
    }
    CHECK(w == 0x1234 && b == 0x56);
    CHECK(!guest_grid_coarse(g_mem, MEM, (GuestCoarse)-1, 0, 0, &b));
    CHECK(!guest_grid_coarse(g_mem, MEM, GUEST_COARSE_COUNT, 0, 0, &b));
    CHECK(!guest_grid_primary(NULL, MEM, 0, 0, &w));
    CHECK(!guest_grid_primary(g_mem, MEM - 1, 0, 0, &w));

    /* Corners reach the first and last element of each grid. */
    put_cell(0, 0, 0xABCD, 0x11);
    put_cell(127, 63, 0x4321, 0x22);
    g_mem[SYM(PLANET_COARSE_GRID_F4EB) + 2047] = 0x33;
    CHECK(guest_grid_primary(g_mem, MEM, 0, 0, &w) && w == 0xABCD);
    CHECK(guest_grid_primary(g_mem, MEM, 127, 63, &w) && w == 0x4321);
    CHECK(guest_grid_life(g_mem, MEM, 127, 63, &b) && b == 0x22);
    CHECK(guest_grid_coarse(g_mem, MEM, GUEST_COARSE_WIND, 127, 63, &b) && b == 0x33);
    CHECK(guest_grid_coarse(g_mem, MEM, GUEST_COARSE_WIND, 126, 62, &b) && b == 0x33);
    CHECK(guest_grid_coarse(g_mem, MEM, GUEST_COARSE_WIND, 125, 63, &b) && b == 0);
}

static void test_decode(void)
{
    GuestCell c;
    char n[GUEST_CELL_NAME_MAX];
    reset();
    /* Land: biome 5, elevation 14, tech 3, 2 x 3 million, inhabited. */
    put_cell(20, 30, 0x4000 | (0x0E << 8) | (5 << 5) | 14, 0xD4);
    CHECK(guest_grid_cell(g_mem, MEM, 20, 30, &c));
    CHECK(c.elevation == 14 && c.biome == 5 && c.civ == 0x0E && c.inhabited && !c.water);
    CHECK(c.surface == GUEST_SURFACE_BIOME && c.meters == 2000 && c.life == 0xD4);
    w16(SYM(SCENARIO_ID_WORD), 9);
    guest_grid_cell(g_mem, MEM, 20, 30, &c);
    CHECK(c.meters == 3600);
    /* Sea by depth. */
    static const struct { int elev; GuestSurface s; } sea[] = {
        { 10, GUEST_SURFACE_SHELF }, { 8, GUEST_SURFACE_SHELF },
        { 7, GUEST_SURFACE_OCEAN }, { 5, GUEST_SURFACE_OCEAN },
        { 4, GUEST_SURFACE_DEEP_SEA }, { 0, GUEST_SURFACE_DEEP_SEA }
    };
    for (int i = 0; i < 6; i++) {
        put_cell(1, 1, 0x8000u | (unsigned)sea[i].elev, 0);
        guest_grid_cell(g_mem, MEM, 1, 1, &c);
        CHECKF(c.surface == sea[i].s, "surface at elevation %d", sea[i].elev);
    }
    put_cell(1, 1, 3, 0);
    guest_grid_cell(g_mem, MEM, 1, 1, &c);
    CHECK(c.surface == GUEST_SURFACE_BARE);

    CHECK(guest_grid_celsius(0x46, 8) == 0 && guest_grid_celsius(0x45, 8) == 0);
    CHECK(guest_grid_celsius(0x42, 8) == -1 && guest_grid_celsius(255, 8) == 46);
    CHECK(guest_grid_celsius(0, 9) == -67 && guest_grid_celsius(0, 10) == 183);

    CHECK(guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, 7, n) == 6 && !strcmp(n, "Biome7"));
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, 8, n) && !n[0]);
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, -1, n));
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_COUNT, 0, n));
    /* A bad pointer, unprintable text and unterminated text give no name. */
    w16(SYM(BIOME_NAME_TABLE) + 2, 0xFFFF);
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, 0, n));
    g_mem[0x30018] = 7;
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, 1, n));
    memset(g_mem + 0x30030, 'x', 40);
    CHECK(!guest_grid_name(g_mem, MEM, GUEST_NAMES_BIOME, 2, n) && !n[0]);
}

/* ---- pointer mapping ---------------------------------------------------- */

static int hit(int px, int py, GuestMapHit *h)
{
    return guest_map_view_hit(g_mem, MEM, px, py, h);
}

static void check_whole_map(int x, int y, const char *what)
{
    GuestMapHit h;
    int bad = 0, x0 = (x + 1) & ~7;
    for (int cy = 0; cy < 64; cy++) {
        for (int cx = 0; cx < 128; cx++) {
            int px = x0 + 4 * cx + 2, py = y + 16 + 3 * cy + 1;
            if (px < x + 1) continue;       /* cut off by the rounding */
            if (!hit(px, py, &h) || h.view != GUEST_VIEW_MAP || h.x != cx || h.y != cy) bad++;
        }
    }
    CHECKF(bad == 0, "%s: %d cells map wrong", what, bad);
}

static void test_map_view(void)
{
    GuestMapHit h;
    reset();
    check_whole_map(87, 76, "original place");
    /* Edges of the area. */
    CHECK(hit(88, 92, &h) && h.x == 0 && h.y == 0);
    CHECK(hit(599, 283, &h) && h.x == 127 && h.y == 63);
    CHECK(!hit(87, 92, &h) && h.view == GUEST_VIEW_NONE);
    CHECK(!hit(600, 283, &h));
    CHECK(!hit(599, 284, &h));
    CHECK(!hit(200, 80, &h));               /* title bar */

    /* Dragged, partly off the left edge, and into a larger workspace. */
    place_map(100, 60);
    check_whole_map(100, 60, "dragged");
    place_map(-330, 290);
    CHECK(hit(2, 310, &h) && h.x == (2 + 336) / 4 && h.y == 1);
    place_map(1000, 600);
    check_whole_map(1000, 600, "expanded workspace");

    /* Taller tiles, as in the 480-line mode. */
    reset();
    w16(SYM(MAP_TILE_HEIGHT_WORD), 8);
    object(1, 0, 87, 76, 601, 395);
    object(1, 3, 88, 92, 600, 92 + 256);
    CHECK(hit(599, 347, &h) && h.x == 127 && h.y == 63);
    CHECK(hit(300, 200, &h) && h.x == 53 && h.y == 27);

    /* Layers. */
    for (int i = 0; i < 14; i++) {
        w16(SYM(GRAPH_VIEW_INDEX_WORD), (unsigned)i);
        int want = i != 3 && i < 12;
        CHECKF(hit(300, 200, &h) == want && (!want || h.layer == i), "map layer %d", i);
    }

    /* Another window on top, an open menu, no planet, other windows. */
    reset();
    stack(5, 1, 0);
    CHECK(!hit(250, 150, &h));
    CHECK(hit(320, 150, &h) && h.view == GUEST_VIEW_MAP);
    stack(0, 1, 0x8000);
    CHECK(hit(300, 200, &h) && h.view == GUEST_VIEW_EDIT);
    stack(1, 0, 0x8000);
    w16(SYM(UI_OPEN_MENU_INDEX), 2);
    CHECK(!hit(300, 200, &h));
    w16(SYM(UI_OPEN_MENU_INDEX), 0xFFFF);
    w16(SYM(SCENARIO_SELECTOR_WORD), 0);
    CHECK(!hit(300, 200, &h));

    /* Broken tables give no hit and never read outside memory. */
    reset();
    w16(SYM(UI_WINDOW_TABLE) + 0x1D + 2, 0xFFFF);
    CHECK(!hit(500, 200, &h));
    reset();
    w16(BLOCKS + 0x1000 + 2 + 6, 0xFFFF);
    hit(300, 200, &h);
    reset();
    w16(SYM(MAP_TILE_HEIGHT_WORD), 0);
    CHECK(!hit(300, 200, &h));
    CHECK(!guest_map_view_hit(NULL, MEM, 1, 1, &h));
    CHECK(!guest_map_view_hit(g_mem, 100, 1, 1, &h));
    for (int i = 0; i < 40; i++) w16(SYM(UI_WINDOW_STACK) + 2u * (uint32_t)i, 9999);
    CHECK(!hit(300, 200, &h));              /* no end marker */
}

/* Window pixel -> guest pixel -> cell, with the geometry both backends use:
 * every cell, at the default, 1x, enlarged, shrunken and fullscreen sizes. */
static void test_window_sizes(void)
{
    static const int size[][3] = {
        { 1280, 700, 2 }, { 640, 350, 1 }, { 1920, 1050, 2 }, { 960, 525, 1 },
        { 1000, 611, 1 }, { 480, 263, 2 }, { 1920, 1080, 2 }, { 2560, 1440, 2 },
        { 3840, 2160, 2 }
    };
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        int cw = size[i][0], ch = size[i][1], gw, gh, scale, bad = 0;
        reset();
        ui_virtual_res_for_client(cw, ch, size[i][2], 640, 350, &gw, &gh, &scale);
        for (int c = 0; c < 128 * 64; c++) {
            int x = c % 128, y = c / 128, px, py;
            GuestMapHit h;
            int mx = (2 * (88 + 4 * x + 2) + 1) * cw / (2 * gw);
            int my = (2 * (92 + 3 * y + 1) + 1) * ch / (2 * gh);
            if (!ui_map_client_point(mx, my, cw, ch, gw, gh, &px, &py) ||
                !hit(px, py, &h) || h.x != x || h.y != y) bad++;
        }
        CHECKF(bad == 0, "%dx%d window: %d cells wrong", cw, ch, bad);
    }
}

static void test_edit_view(void)
{
    static const int layer[] = {
        GUEST_LAYER_NONE, GUEST_LAYER_AIR_TEMP, GUEST_LAYER_RAIN,
        GUEST_LAYER_WIND, GUEST_LAYER_CURRENTS, GUEST_LAYER_SEA_TEMP,
        GUEST_LAYER_DRIFT, GUEST_LAYER_NONE
    };
    GuestMapHit h;
    reset();
    stack(0, 1, 0x8000);
    CHECK(hit(64, 42, &h) && h.x == 0 && h.y == 0 && h.view == GUEST_VIEW_EDIT);
    CHECK(hit(200, 117, &h) && h.x == 8 && h.y == 4);
    CHECK(!hit(63, 60, &h));                /* tool column */
    /* Scrolled: wraps sideways, ends at the bottom. */
    w16(SYM(EDIT_VIEW_ORIGIN_ROW_WORD), 120);
    w16(SYM(EDIT_VIEW_ORIGIN_COL_WORD), 47);
    CHECK(hit(200, 117, &h) && h.x == 0 && h.y == 51);
    CHECK(hit(180, 42 + 16 * 16, &h) && h.x == 127 && h.y == 63);
    CHECK(!hit(180, 42 + 16 * 17, &h));
    /* Zoomed out: two cells per tile. */
    g_mem[SYM(EDIT_COMPRESS_FLAG)] = 1;
    w16(SYM(EDIT_VIEW_ORIGIN_COL_WORD), 9);
    CHECK(hit(200, 117, &h) && h.x == 8 && h.y == 16);
    g_mem[SYM(EDIT_COMPRESS_FLAG)] = 0;
    for (int i = 0; i < 8; i++) {
        w16(SYM(MAP_LAYER_SELECTOR_WORD), (unsigned)i);
        CHECKF(hit(200, 117, &h) && h.layer == layer[i], "edit layer %d", i);
    }
    /* Resized and moved. */
    object(0, 0, 215, 126, 817, 631);
    object(0, 0x17, 264, 142, 815, 617);
    CHECK(hit(264 + 16 * 5 + 3, 142 + 16 * 2, &h) && h.x == 125 && h.y == 11);
}

/* ---- text and legends --------------------------------------------------- */

static const char *value(const MapField *f, int n, const char *label)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(f[i].label, label)) return f[i].value;
    return "?";
}

static void test_fields(void)
{
    GuestCell c;
    MapField f[MAP_FIELDS_MAX];
    reset();
    put_cell(20, 30, 0x4000 | (0x0E << 8) | (5 << 5) | 14, 0xD4);
    put_coarse(SYM(PLANET_COARSE_GRID_56C2), 20, 30, 150);
    put_coarse(SYM(PLANET_COARSE_GRID_46C2), 20, 30, 95);
    put_coarse(SYM(PLANET_COARSE_GRID_F4EB), 20, 30, 1);
    put_coarse(SYM(PLANET_COARSE_GRID_6EE1), 20, 30, 0xE2);
    put_coarse(SYM(PLANET_COARSE_GRID_B706), 20, 30, 0xC3);
    guest_grid_cell(g_mem, MEM, 20, 30, &c);
    int n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(n == MAP_FIELDS_MAX);
    CHECK(!strcmp(value(f, n, "Surface"), "Biome5"));
    CHECK(!strcmp(value(f, n, "Altitude"), "2000 m"));
    CHECK(!strcmp(value(f, n, "Heat"), "20 \xC2\xB0" "C"));
    CHECK(!strcmp(value(f, n, "Wind"), "N"));
    CHECK(!strcmp(value(f, n, "Rain"), "9.5 cm/yr"));
    CHECK(!strcmp(value(f, n, "Magma"), "E 14 cm/year"));
    CHECK(!strcmp(value(f, n, "Sea heat"), "land"));
    CHECK(!strcmp(value(f, n, "Current"), "land"));
    CHECK(!strcmp(value(f, n, "Life"), "Life13"));
    CHECK(!strcmp(value(f, n, "Sapients"), "Species13, Tech3"));
    CHECK(!strcmp(value(f, n, "Pop"), "6 million"));
    CHECK(!strcmp(value(f, n, "Event"), "Event12"));

    /* Empty sea cell. */
    put_cell(0, 0, 0x8000 | 2, 0);
    put_coarse(SYM(PLANET_COARSE_GRID_4EC2), 0, 0, 70);
    put_coarse(SYM(PLANET_COARSE_GRID_DF08), 0, 0, 8);
    guest_grid_cell(g_mem, MEM, 0, 0, &c);
    n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(!strcmp(value(f, n, "Surface"), "Deep Sea"));
    CHECK(!strcmp(value(f, n, "Depth"), "4000 m"));
    CHECK(!strcmp(value(f, n, "Sea heat"), "0 \xC2\xB0" "C (derived)"));
    CHECK(!strcmp(value(f, n, "Current"), "NW (derived)"));
    CHECK(!strcmp(value(f, n, "Wind"), "calm"));
    CHECK(!strcmp(value(f, n, "Magma"), "stable"));
    CHECK(!strcmp(value(f, n, "Life"), "No Animals"));
    CHECK(!strcmp(value(f, n, "Sapients"), "No Sapients"));
    CHECK(!strcmp(value(f, n, "Event"), "none"));
    CHECK(!strcmp(value(f, n, "Pop"), "?"));

    put_cell(0, 0, 0x4000 | 20, 0);
    guest_grid_cell(g_mem, MEM, 0, 0, &c);
    n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(!strcmp(value(f, n, "Sapients"), "Lightly Inhabited"));
    put_cell(0, 0, 0x2300 | 20, 0);
    guest_grid_cell(g_mem, MEM, 0, 0, &c);
    n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(!strcmp(value(f, n, "Sapients"), "Terra3") && !strcmp(value(f, n, "Pop"), "?"));
    put_cell(0, 0, 0x0400 | 20, 0);
    guest_grid_cell(g_mem, MEM, 0, 0, &c);
    n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(!strcmp(value(f, n, "Pop"), "Travelling"));
    /* Unreadable names fall back to numbers. */
    w16(SYM(TECH_LEVEL_NAME_TABLE) + 4 + 2, 0xFFFF);
    n = map_cell_fields(g_mem, MEM, &c, f);
    CHECK(!strcmp(value(f, n, "Sapients"), "Species13, Tech 1"));
}

static void legend(GuestMapViewKind view, int layer, MapLegend *l)
{
    GuestMapHit h = { view, 0, 0, layer };
    map_legend_build(g_mem, MEM, &h, l);
}

static void test_legend(void)
{
    MapLegend l;
    char want[16];
    reset();
    for (int i = 0; i < 12; i++) {
        if (i == 3) continue;
        legend(GUEST_VIEW_MAP, i, &l);
        snprintf(want, sizeof want, "Layer%d", i);
        CHECKF(!strcmp(l.title, want) && l.rows > 0 && l.rows <= MAP_LEGEND_ROWS, "legend %d", i);
    }
    /* The fake tables hold their own index, so patterns name their source. */
    legend(GUEST_VIEW_MAP, GUEST_LAYER_TERRAIN, &l);
    CHECK(l.rows == 2 && l.row[0].count == 11 && l.row[0].pattern[0] == 0x68 + 21 &&
          l.row[0].pattern[10] == 0x68 + 31);
    CHECK(l.row[1].count == 11 && l.row[1].pattern[0] == 0x40 + 8 + 11 &&
          l.row[1].pattern[1] == 0x40 + 8 + 13);
    w16(SYM(DISPLAYED_SEA_LEVEL_WORD), 0xFFFF);     /* Hide Ocean */
    legend(GUEST_VIEW_MAP, GUEST_LAYER_TERRAIN, &l);
    CHECK(l.rows == 1 && l.row[0].count == 16 && l.row[0].pattern[0] == 0x48);
    w16(SYM(SCENARIO_SELECTOR_WORD), 1);
    w16(SYM(SCENARIO_TIME_AGE), 50);                /* 50 / 16 = 3 */
    legend(GUEST_VIEW_MAP, GUEST_LAYER_TERRAIN, &l);
    CHECK(l.row[0].pattern[0] == 0x43);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_LIFE, &l);
    CHECK(l.rows == 3 && l.row[1].count == 4 && l.row[1].pattern[0] == 0xF1 + 3);
    reset();
    legend(GUEST_VIEW_MAP, GUEST_LAYER_LIFE, &l);
    CHECK(l.rows == 8 && !strcmp(l.row[7].text, "Life14, Life15") && l.row[7].pattern[0] == 0xF8);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_AIR_TEMP, &l);
    CHECK(l.row[1].pattern[0] == 0x98 && !strcmp(l.row[1].text, "Land -17..46 \xC2\xB0" "C"));
    legend(GUEST_VIEW_MAP, GUEST_LAYER_SEA_TEMP, &l);
    CHECK(l.row[0].pattern[0] == 0x88 && l.row[2].count == 11 &&
          l.row[2].pattern[0] == 0x40 + 8 + 11);    /* the terrain ramp */
    w16(SYM(SCENARIO_SELECTOR_WORD), 1);
    w16(SYM(SCENARIO_TIME_AGE), 50);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_SEA_TEMP, &l);
    CHECK(l.row[2].pattern[0] == 0x40 + 3 + 11);
    reset();
    legend(GUEST_VIEW_MAP, GUEST_LAYER_RAIN, &l);
    CHECK(l.row[0].pattern[0] == 0xA8);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_CIVILIZATION, &l);
    CHECK(l.rows == 8 && !strcmp(l.row[0].text, "Tech1") && l.row[0].pattern[0] == 0xD8 &&
          l.row[7].pattern[0] == 0xE8);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_BIOMES, &l);
    CHECK(l.rows == 7 && l.row[0].pattern[0] == 0xE2 && !strcmp(l.row[6].text, "Biome7"));
    w16(SYM(SCENARIO_ID_WORD), 11);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_BIOMES, &l);
    CHECK(l.rows == 1 && l.row[0].count == 7 && l.row[0].pattern[0] == 0xEA);

    /* Events: the game's own icon, plane 3 first; type 1 has none. */
    reset();
    static const uint8_t bitmap[] = { 8, 0, 6, 0, 0x00, 0x1F, 0xFF, 0xFF, 0x80, 0, 0, 1 };
    memcpy(g_mem + 0x31000, bitmap, sizeof bitmap);
    far_ptr(SYM(MAP_EVENT_ICON_TABLE), 0x31000);
    g_mem[SYM(MAP_EVENT_ICON_INDEX_TABLE) + 1] = 0xFF;
    g_mem[SYM(MAP_EVENT_ICON_INDEX_TABLE) + 2] = 11;
    legend(GUEST_VIEW_MAP, GUEST_LAYER_EVENTS, &l);
    CHECK(l.rows == 13 && l.row[0].icon_h == 6 && l.row[0].icon[0] == 3 && l.row[0].icon[7] == 7);
    CHECK(l.row[0].icon[8] == 8 && l.row[0].icon[15] == 1);
    CHECK(!l.row[1].icon_h && !l.row[2].icon_h && !strcmp(l.row[1].text, "Event1"));
    g_mem[SYM(DISPLAY_MODE_CODE)] = 8;              /* mode V: 8 rows */
    g_mem[0x31000 + 2] = 8;
    g_mem[0x31000 + 4 + 4 * 7 + 3] = 0x01;
    legend(GUEST_VIEW_MAP, GUEST_LAYER_EVENTS, &l);
    CHECK(l.row[0].icon_h == 8 && l.row[0].icon[7] == 7 && l.row[0].icon[63] == 1 &&
          l.row[0].icon[62] == 0);
    g_mem[0x31000 + 2] = 7;
    legend(GUEST_VIEW_MAP, GUEST_LAYER_EVENTS, &l);
    CHECK(!l.row[0].icon_h);
    g_mem[SYM(DISPLAY_MODE_CODE)] = 0;

    /* Edit view: text only.  Other display modes: no color key. */
    legend(GUEST_VIEW_EDIT, GUEST_LAYER_RAIN, &l);
    CHECK(l.rows == 1 && !l.row[0].count);
    legend(GUEST_VIEW_EDIT, GUEST_LAYER_NONE, &l);
    CHECK(l.rows == 0 && !strcmp(l.title, "No data layer"));
    legend(GUEST_VIEW_EDIT, GUEST_LAYER_WIND, &l);
    CHECK(l.rows == 2);
    legend(GUEST_VIEW_MAP, GUEST_LAYER_WIND, &l);
    CHECK(l.rows == 4);
    legend(GUEST_VIEW_EDIT, GUEST_LAYER_SEA_TEMP, &l);
    CHECK(l.rows == 2 && !strcmp(l.row[1].text, "Degrees are derived"));
    legend(GUEST_VIEW_EDIT, GUEST_LAYER_CURRENTS, &l);
    CHECK(l.rows == 2 && strstr(l.row[1].text, "derived"));
    g_mem[SYM(DISPLAY_MODE_CODE)] = 5;
    legend(GUEST_VIEW_MAP, GUEST_LAYER_RAIN, &l);
    CHECK(l.rows == 1 && !l.row[0].count);
    legend(GUEST_VIEW_NONE, 0, &l);
    CHECK(l.rows == 0 && !l.title[0]);

    CHECK(map_pattern_index(0x1234, 0, 0) == 4 && map_pattern_index(0x1234, 1, 0) == 3);
    CHECK(map_pattern_index(0x1234, 2, 1) == 2 && map_pattern_index(0x1234, 3, 3) == 1);
}

/* ---- page --------------------------------------------------------------- */

static int update(MapInspector *mi, int px, int py)
{
    return map_inspector_update(mi, g_mem, MEM, px, py, 640, 350, g_palette);
}

static int opaque(const HwSurface *s, int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) n += s->px[y * s->w + x] >> 24 != 0;
    return n;
}

static void test_page(void)
{
    static HostPages pages;
    static MapInspector mi;
    HwSurface s = { 0 };
    char line[512];
    reset();
    put_cell(53, 36, (5 << 5) | 14, 0xD4);
    host_pages_init(&pages, NULL);
    CHECK(map_inspector_init(&mi, &pages) == 0);

    /* Off: nothing open, nothing drawn, nothing read. */
    CHECK(!update(&mi, 300, 200) && !mi.have);
    CHECK(!host_pages_visible(&pages) && !host_pages_update(&pages, &s) && !s.px);

    memcpy(g_copy, g_mem, MEM);
    map_inspector_set_mode(&mi, MAP_INSPECTOR_POINTER);
    CHECK(update(&mi, 300, 200) && mi.cell.x == 53 && mi.cell.y == 36);
    map_inspector_describe(&mi, line, sizeof line);
    CHECK(strstr(line, "map 53,36 Layer0 | Surface=Biome5 | Altitude=2000 m") == line);
    CHECK(host_pages_update(&pages, &s) == 1);
    layout_check(&pages, "map inspector");
    CHECK(opaque(&s, 314, 218, 420, 240) > 1000 && !opaque(&s, 0, 0, 640, 200));
    /* Same cell and pointer: no redraw.  Moved in the cell: follow it. */
    unsigned long frame = pages.frame;
    CHECK(!update(&mi, 300, 200));
    host_pages_update(&pages, &s);
    CHECK(pages.frame == frame);
    CHECK(!update(&mi, 301, 200));
    host_pages_update(&pages, &s);
    CHECK(pages.frame == frame + 1);
    /* A value that changes under a still pointer shows up. */
    put_cell(53, 36, (4 << 5) | 14, 0xD4);
    CHECK(update(&mi, 301, 200));
    put_cell(53, 36, (5 << 5) | 14, 0xD4);
    /* Off the map the HUD goes away; at the far corner it stays inside. */
    CHECK(update(&mi, 620, 30));
    host_pages_update(&pages, &s);
    CHECK(!opaque(&s, 0, 0, s.w, s.h));
    map_inspector_describe(&mi, line, sizeof line);
    CHECK(!strcmp(line, "none"));
    place_map(127, 140);
    update(&mi, 636, 340);
    CHECK(mi.on_map);
    host_pages_update(&pages, &s);
    CHECK(opaque(&s, 300, 200, 636, 340) > 1000);
    place_map(87, 76);

    /* Never takes input; pointer events place the HUD exactly. */
    CHECK(host_pages_mouse(&pages, HW_MOUSE_MOVE, 100, 40, 0, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&pages, HW_MOUSE_DOWN, 100, 40, 0, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&pages, HW_MOUSE_UP, 100, 40, 0, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&pages, HW_MOUSE_WHEEL, 100, 40, 0, 1) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_key(&pages, HOST_UI_KEY_ESCAPE, 0) == HOST_UI_EVENT_IGNORED);
    update(&mi, 300, 200);
    host_pages_update(&pages, &s);
    CHECK(opaque(&s, 114, 58, 200, 80) > 1000);

    /* Pinned: keeps the last cell, steps aside, drops it with the planet. */
    map_inspector_set_mode(&mi, MAP_INSPECTOR_PINNED);
    update(&mi, 300, 200);
    host_pages_update(&pages, &s);
    CHECK(opaque(&s, 390, 200, 636, 340) > 20000 && !opaque(&s, 0, 0, 380, 350));
    update(&mi, 620, 30);
    host_pages_update(&pages, &s);
    CHECK(mi.have && !mi.on_map && opaque(&s, 390, 200, 636, 340) > 20000);
    host_pages_mouse(&pages, HW_MOUSE_MOVE, 500, 300, 0, 0);
    host_pages_update(&pages, &s);
    CHECK(!opaque(&s, 390, 200, 636, 340) && opaque(&s, 4, 200, 250, 340) > 20000);
    /* Twice the window: the view doubles, the cell does not change. */
    host_pages_set_client(&pages, 1280, 700);
    update(&mi, 300, 200);
    host_pages_update(&pages, &s);
    CHECK(s.w == 1280 && mi.cell.x == 53 && mi.cell.y == 36);
    CHECK(!memcmp(g_copy, g_mem, MEM));     /* the guest never changed */
    host_pages_set_client(&pages, 640, 350);

    layout_check(&pages, "pinned map inspector");

    /* Held: the cell stays, its layer, legend and values stay current. */
    update(&mi, 620, 30);
    CHECK(!mi.on_map && mi.hit.layer == GUEST_LAYER_TERRAIN);
    w16(SYM(GRAPH_VIEW_INDEX_WORD), GUEST_LAYER_AIR_TEMP);
    frame = pages.frame;
    CHECK(update(&mi, 620, 30) && !mi.on_map && mi.hit.layer == GUEST_LAYER_AIR_TEMP);
    CHECK(!strcmp(mi.layer, "Layer6") && !strcmp(mi.legend.title, "Layer6") &&
          mi.legend.row[0].pattern[0] == 0x88);
    host_pages_update(&pages, &s);
    CHECK(pages.frame == frame + 1);
    CHECK(!update(&mi, 620, 30));
    put_cell(53, 36, (4 << 5) | 14, 0xD4);
    CHECK(update(&mi, 620, 30));
    map_inspector_describe(&mi, line, sizeof line);
    CHECK(strstr(line, "held map 53,36 Layer6 | Surface=Biome4") == line);
    w16(SYM(GRAPH_VIEW_INDEX_WORD), 3);             /* no such layer */
    CHECK(!update(&mi, 620, 30) && mi.hit.layer == GUEST_LAYER_AIR_TEMP);
    w16(SYM(GRAPH_VIEW_INDEX_WORD), 0);

    /* The longest legend fits a small window; a tiny one cuts it off. */
    w16(SYM(GRAPH_VIEW_INDEX_WORD), GUEST_LAYER_EVENTS);
    put_cell(53, 36, 0x0E00 | (4 << 5) | 14, 0xD4);     /* with a Pop row */
    update(&mi, 620, 30);
    CHECK(mi.fields == MAP_FIELDS_MAX && mi.legend.rows == 13);
    layout_check(&pages, "longest map legend");
    static const int small[][2] = { { 480, 263 }, { 320, 200 }, { 200, 110 } };
    for (int i = 0; i < 3; i++) {
        host_pages_set_client(&pages, small[i][0], small[i][1]);
        host_pages_update(&pages, &s);
        CHECK(s.w == small[i][0] && opaque(&s, 0, 0, s.w, s.h) > 10000);
        if (!i) {   /* text on the last legend row, and the border below it */
            const uint32_t *row = &s.px[(263 - 4 - 5 - 6) * s.w];
            int inks = 0;
            int left = mi.left ? 4 : 480 - 4 - 250;
            for (int x = left + 27; x < left + 240; x++) inks += row[x] != row[left + 240];
            CHECK(inks > 5 && !opaque(&s, 0, 260, s.w, 263));
        }
    }

    /* A resize moves the readout with the pointer before the next event. */
    map_inspector_set_mode(&mi, MAP_INSPECTOR_POINTER);
    host_pages_set_client(&pages, 640, 350);
    host_pages_mouse(&pages, HW_MOUSE_MOVE, 300, 200, 0, 0);
    update(&mi, 300, 200);
    host_pages_set_client(&pages, 960, 525);
    host_pages_update(&pages, &s);
    CHECK(opaque(&s, 464, 318, 560, 340) > 1000 && !opaque(&s, 0, 0, 460, 525));
    /* With a border around the game, it follows the place the owner gives. */
    host_pages_set_client(&pages, 1366, 768);
    map_inspector_set_pointer(&mi, 200, 100);
    host_pages_update(&pages, &s);
    CHECK(mi.box.x == 200 + 14 * 2 && mi.box.y == 100 + 18 * 2);
    frame = pages.frame;
    map_inspector_set_pointer(&mi, 200, 100);
    host_pages_update(&pages, &s);
    CHECK(pages.frame == frame);
    host_pages_mouse(&pages, HW_MOUSE_MOVE, 400, 300, 0, 0);    /* events win */
    host_pages_update(&pages, &s);
    CHECK(mi.box.x == 400 + 14 * 2 && mi.box.y == 300 + 18 * 2);
    map_inspector_set_mode(&mi, MAP_INSPECTOR_PINNED);
    host_pages_set_client(&pages, 640, 350);
    w16(SYM(GRAPH_VIEW_INDEX_WORD), 0);
    update(&mi, 300, 200);

    /* Time passes: keep.  Another scenario, name or an earlier age: drop. */
    w16(SYM(SCENARIO_TIME_AGE), 50);
    update(&mi, 620, 30);
    CHECK(mi.have);
    w16(SYM(SCENARIO_TIME_AGE), 49);
    CHECK(update(&mi, 620, 30) && !mi.have);
    update(&mi, 300, 200);
    w16(SYM(SCENARIO_ID_WORD), 9);
    CHECK(mi.have && update(&mi, 620, 30) && !mi.have);
    update(&mi, 300, 200);
    g_mem[SYM(PLANET_NAME_FIELD)] = 'X';
    CHECK(mi.have && update(&mi, 620, 30) && !mi.have);
    update(&mi, 300, 200);
    update(&mi, 620, 30);
    CHECK(mi.have);
    w16(SYM(SCENARIO_SELECTOR_WORD), 0);
    update(&mi, 300, 200);
    host_pages_update(&pages, &s);
    CHECK(!mi.have && !opaque(&s, 0, 0, s.w, s.h));

    map_inspector_set_mode(&mi, MAP_INSPECTOR_OFF);
    CHECK(!host_pages_visible(&pages));
    hw_surface_free(&s);
}

static int dump_cells(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f || fread(g_mem, 1, MEM, f) != MEM) return 2;
    fclose(f);
    for (int x = 0; x < GUEST_GRID_W; x++) {
        for (int y = 0; y < GUEST_GRID_H_CELLS; y++) {
            GuestCell c;
            if (!guest_grid_cell(g_mem, MEM, x, y, &c)) return 2;
            printf("%d %d %u %u", x, y, c.primary, c.life);
            for (int i = 0; i < GUEST_COARSE_COUNT; i++) printf(" %u", c.coarse[i]);
            printf(" %d\n", c.meters);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "cells")) return dump_cells(argv[2]);
    test_bounds();
    test_decode();
    test_map_view();
    test_window_sizes();
    test_edit_view();
    test_fields();
    test_legend();
    test_page();
    return ht_finish("map_inspector_test");
}
