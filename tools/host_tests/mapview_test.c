/*
 * mapview_test.c - map viewer classes, palette, page and PNG export (issue
 * #54), on made-up guest memory.
 *
 * host-test-sources: src/recomp/host/guest_grid.c src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/guest_map_view.c src/recomp/host/map_legend.c
 * host-test-sources: src/recomp/host/map_classes.c src/recomp/host/map_palette.c
 * host-test-sources: src/recomp/host/page_mapview.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/png_write.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/map_palette.h"
#include "recomp/host/page_mapview.h"
#include "recomp_symbols.h"

#define MEM 0xA0000u
#define SYM(name) SIMEARTH_SYM_##name##_LINEAR

static uint8_t g_mem[MEM], g_copy[MEM];
static HostPages g_pages;
static MapView g_m;
static int g_active, g_logs;
static char g_line[512];

static void w16(uint32_t at, unsigned v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}

static void names(uint32_t table, int count, const char *prefix, uint32_t text)
{
    for (int i = 0; i < count; i++, text += 24) {
        snprintf((char *)g_mem + text, 24, "%s%d", prefix, i);
        w16(table + 4u * (uint32_t)i, text & 15);
        w16(table + 4u * (uint32_t)i + 2, text >> 4);
    }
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

/* Sea level 10.  West: land of every height, biome, technology and life class.
 * East: sea of every depth.  The coarse layers run through all their values. */
static void new_planet(void)
{
    memset(g_mem, 0, sizeof g_mem);
    w16(SYM(SCENARIO_SELECTOR_WORD), 4);
    w16(SYM(SCENARIO_ID_WORD), 8);
    w16(SYM(SEA_LEVEL_WORD), 10);
    w16(SYM(DISPLAYED_SEA_LEVEL_WORD), 10);
    names(SYM(BIOME_NAME_TABLE), 8, "Biome", 0x30000);
    names(SYM(LIFE_CLASS_NAME_TABLE), 16, "Life", 0x30100);
    names(SYM(TECH_LEVEL_NAME_TABLE), 8, "Tech", 0x30300);
    names(SYM(MAP_EVENT_NAME_TABLE), 16, "Event", 0x30400);
    names(SYM(GRAPH_VIEW_TITLE_TABLE), 12, "Layer", 0x30900);
    for (int x = 0; x < 128; x++) {
        for (int y = 0; y < 64; y++) {
            unsigned life = (unsigned)(x * 7 + y) % 17 * 15;
            if (x < 64)
                put_cell(x, y, 11u + (unsigned)x % 21 + ((unsigned)y & 7) * 32 +
                               ((unsigned)(x + y) % 9 == 0) * 0x4000u +
                               ((unsigned)(x + y) % 5 == 0) * ((unsigned)y % 48 << 8), life);
            else
                put_cell(x, y, 0x8000u + (unsigned)(x + y) % 11, life);
            unsigned v = (unsigned)(x / 2 * 5 + y / 2 * 3);
            put_coarse(SYM(PLANET_COARSE_GRID_4EC2), x, y, v & 255);
            put_coarse(SYM(PLANET_COARSE_GRID_DF08), x, y, v % 9);
            put_coarse(SYM(PLANET_COARSE_GRID_6EE1), x, y, v & 255);
            put_coarse(SYM(PLANET_COARSE_GRID_B706), x, y, v % 4 ? 0 : v & 255);
            put_coarse(SYM(PLANET_COARSE_GRID_56C2), x, y, v & 255);
            put_coarse(SYM(PLANET_COARSE_GRID_46C2), x, y, (v * 3) & 255);
            put_coarse(SYM(PLANET_COARSE_GRID_F4EB), x, y, v % 9);
        }
    }
}

static void on_active(void *u, int on) { (void)u; g_active += on ? 1 : -1; }
static void on_log(void *u, const char *line)
{
    (void)u;
    g_logs++;
    snprintf(g_line, sizeof g_line, "%s", line);
}

static void start(int w, int h)
{
    MapViewHost host = { NULL, ".", NULL, on_active, on_log };
    g_active = g_logs = 0;
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, w, h);
    CHECK(mapview_init(&g_m, &host, &g_pages) == 0);
    host_pages_open(&g_pages, HOST_PAGE_MAPVIEW);
}

static void mouse(HwMouseType type, int x, int y, int wheel)
{
    int s = host_pages_view(&g_pages).scale;
    host_pages_mouse(&g_pages, type, x * s + s / 2, y * s + s / 2, 0, wheel);
}

static void click(HwRect r)
{
    mouse(HW_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2, 0);
    mouse(HW_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2, 0);
}

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }

static void choose(int layer)
{
    HwRect r;
    for (int i = 0; i < map_layer_count(); i++) {
        if (map_layer_at(i) != layer) continue;
        g_m.area = MAPVIEW_LAYERS;
        key(HOST_UI_KEY_HOME);
        for (int k = 0; k < i; k++) key(HOST_UI_KEY_DOWN);
        CHECK(mapview_layer_rect(&g_m, host_pages_view(&g_pages), i, &r));
    }
    CHECKF(g_m.grid.layer == layer, "layer %d chosen", layer);
}

/* ---- palette and classes ------------------------------------------------ */

static void test_palette(void)
{
    MapClassGrid g;
    for (int i = 1; i < MAP_PATTERN_COUNT; i++) {
        int seen = 0;           /* a legend sample shows 7 rows */
        for (int y = 0; y < 7; y++) seen |= map_pattern_rows(i)[y];
        CHECKF(seen, "pattern %d shows in the legend", i);
        for (int j = 0; j < i; j++)
            CHECKF(memcmp(map_pattern_rows(i), map_pattern_rows(j), 8), "patterns %d, %d",
                   i, j);
    }
    for (int daisy = 0; daisy < 2; daisy++) {
        new_planet();
        if (daisy) w16(SYM(SCENARIO_SELECTOR_WORD), 5);
        for (int n = 0; n < map_layer_count(); n++) {
            int layer = map_layer_at(n);
            CHECK(map_classes_build(g_mem, MEM, layer, &g) == 1);
            CHECK(g.classes > 1 && g.classes <= MAP_CLASSES_MAX);
            for (int i = 0; i < g.classes; i++) {
                MapStyle a = map_palette_style(layer, i);
                CHECK(a.color >> 24 == 0xFF && a.ink != a.color && g.cls[i].text[0]);
                CHECK(!g.cls[i].arrow || !g.cls[i].code);
                for (int j = 0; j < i; j++) {
                    MapStyle b = map_palette_style(layer, j);
                    CHECKF(a.color != b.color && a.pattern != b.pattern,
                           "layer %d: classes %d and %d look alike", layer, i, j);
                    CHECK(!g.cls[i].code || g.cls[i].code != g.cls[j].code);
                    CHECK(!g.cls[i].arrow || g.cls[i].arrow != g.cls[j].arrow);
                }
            }
            /* Everything on the map is explained in the legend. */
            for (int x = 0; x < 128; x++)
                for (int y = 0; y < 64; y++) {
                    int k = g.cell[x][y];
                    if (k >= g.classes || !g.cls[k].listed) {
                        CHECKF(0, "layer %d cell %d,%d class %d not listed", layer, x, y, k);
                        x = 128;
                        break;
                    }
                }
        }
    }
    MapStyle s = map_palette_style(-1, 0);
    CHECK(s.color == 0xFF000000u && map_pattern_rows(-1)[0] == 0 &&
          map_pattern_rows(999)[0] == 0);
}

static const char *text_at(int layer, int x, int y)
{
    static MapClassGrid g;
    CHECK(map_classes_build(g_mem, MEM, layer, &g) == 1);
    return g.cls[g.cell[x][y]].text;
}

static void test_classes(void)
{
    static const struct { int layer; uint32_t at; int v; int x; const char *text; } c[] = {
        { GUEST_LAYER_EVENTS, SYM(PLANET_COARSE_GRID_B706), 0, 2, "Land, none" },
        { GUEST_LAYER_EVENTS, SYM(PLANET_COARSE_GRID_B706), 0, 70, "Sea, none" },
        { GUEST_LAYER_EVENTS, SYM(PLANET_COARSE_GRID_B706), 0xC3, 2, "Event12" },
        { GUEST_LAYER_DRIFT, SYM(PLANET_COARSE_GRID_6EE1), 0x07, 2, "Stable" },
        { GUEST_LAYER_DRIFT, SYM(PLANET_COARSE_GRID_6EE1), 0xE2, 2, "E" },
        { GUEST_LAYER_DRIFT, SYM(PLANET_COARSE_GRID_6EE1), 0xEA, 2, "E" },
        { GUEST_LAYER_WIND, SYM(PLANET_COARSE_GRID_F4EB), 0, 2, "Calm" },
        { GUEST_LAYER_WIND, SYM(PLANET_COARSE_GRID_F4EB), 1, 2, "N" },
        { GUEST_LAYER_CURRENTS, SYM(PLANET_COARSE_GRID_DF08), 8, 2, "Land" },
        { GUEST_LAYER_CURRENTS, SYM(PLANET_COARSE_GRID_DF08), 0, 70, "No current" },
        { GUEST_LAYER_CURRENTS, SYM(PLANET_COARSE_GRID_DF08), 8, 70, "NW" },
        { GUEST_LAYER_SEA_TEMP, SYM(PLANET_COARSE_GRID_4EC2), 70, 2, "Land" },
        { GUEST_LAYER_SEA_TEMP, SYM(PLANET_COARSE_GRID_4EC2), 70, 70,
          "-1 to 6 \xC2\xB0" "C" },
        { GUEST_LAYER_AIR_TEMP, SYM(PLANET_COARSE_GRID_56C2), 255, 2,
          "38 to 46 \xC2\xB0" "C" },
        { GUEST_LAYER_RAIN, SYM(PLANET_COARSE_GRID_46C2), 95, 2, "6.4 to 9.5 cm/yr" },
    };
    MapClassGrid g;
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        new_planet();
        put_coarse(c[i].at, c[i].x, 4, (unsigned)c[i].v);
        const char *t = text_at(c[i].layer, c[i].x, 4);
        CHECKF(!strcmp(t, c[i].text), "layer %d value %d: %s, not %s", c[i].layer, c[i].v,
               t, c[i].text);
        CHECK(!strcmp(text_at(c[i].layer, c[i].x + 1, 5), c[i].text) ||
              c[i].layer == GUEST_LAYER_EVENTS);
    }
    static const struct { int layer; unsigned primary, life; const char *text; } p[] = {
        { GUEST_LAYER_TERRAIN, 0x8000 | 10, 0, "Shelf" },
        { GUEST_LAYER_TERRAIN, 0x8000 | 7, 0, "Ocean" },
        { GUEST_LAYER_TERRAIN, 0x8000 | 4, 0, "Deep Sea" },
        { GUEST_LAYER_TERRAIN, 0x8000 | 1 << 5 | 10, 0, "Shelf" },      /* frozen */
        { GUEST_LAYER_TERRAIN, 0x8000 | 1 << 5 | 7, 0, "Ocean" },
        { GUEST_LAYER_TERRAIN, 0x8000 | 1 << 5 | 4, 0, "Deep Sea" },
        { GUEST_LAYER_BIOMES, 0x8000 | 1 << 5 | 4, 0, "Biome1" },
        { GUEST_LAYER_TERRAIN, 12, 0, "Land to 1000 m" },
        { GUEST_LAYER_TERRAIN, 13, 0, "Land 1500-2500 m" },
        { GUEST_LAYER_TERRAIN, 31, 0, "Land from 6000 m" },
        { GUEST_LAYER_BIOMES, 12, 0, "Biome0" },
        { GUEST_LAYER_BIOMES, 5 << 5 | 12, 0, "Biome5" },
        { GUEST_LAYER_BIOMES, 0x8000 | 10, 0, "Shelf" },
        { GUEST_LAYER_LIFE, 12, 0, "Land, none" },
        { GUEST_LAYER_LIFE, 12, 0xD4, "Life13" },
        { GUEST_LAYER_CIVILIZATION, 12, 0, "Land, none" },
        { GUEST_LAYER_CIVILIZATION, 0x4000 | 12, 0, "Lightly Inhabited" },
        { GUEST_LAYER_CIVILIZATION, 0x0E00 | 12, 0, "Tech3" },
        { GUEST_LAYER_CIVILIZATION, 0x2300 | 12, 0, "Terraformer" },
    };
    for (size_t i = 0; i < sizeof p / sizeof p[0]; i++) {
        new_planet();
        put_cell(9, 9, p[i].primary, p[i].life);
        const char *t = text_at(p[i].layer, 9, 9);
        CHECKF(!strcmp(t, p[i].text), "layer %d cell %04x: %s, not %s", p[i].layer,
               p[i].primary, t, p[i].text);
    }
    new_planet();
    CHECK(!map_classes_build(g_mem, MEM, 3, &g) && !g.classes);
    CHECK(!map_classes_build(g_mem, MEM, -1, &g));
    CHECK(!map_classes_build(g_mem, MEM, GUEST_LAYER_COUNT, &g));
    CHECK(!map_classes_build(g_mem, MEM - 1, GUEST_LAYER_TERRAIN, &g));
    CHECK(!map_classes_build(NULL, MEM, GUEST_LAYER_TERRAIN, &g));
    /* What is derived or uncertain says so. */
    static const struct { int layer; const char *note; } note[] = {
        { GUEST_LAYER_SEA_TEMP, "derived" }, { GUEST_LAYER_CURRENTS, "derived" },
        { GUEST_LAYER_WIND, "unknown" }, { GUEST_LAYER_RAIN, "2x2 cells" } };
    for (size_t i = 0; i < sizeof note / sizeof note[0]; i++) {
        map_classes_build(g_mem, MEM, note[i].layer, &g);
        CHECKF(strstr(g.notes, note[i].note), "layer %d notes", note[i].layer);
        CHECK(strlen(g.notes) < MAP_NOTES_MAX - 1);
    }
}

/* ---- page --------------------------------------------------------------- */

/* Without grid lines every map px is the color or ink of the cell it picks, so
 * nothing is smoothed. */
static void check_pixels(HwSurface *s, int layer)
{
    HwView v = host_pages_view(&g_pages);
    HwRect r = mapview_map_rect(v);
    int bad = 0, used = 0, cx, cy;
    choose(layer);
    g_m.show_grid = 0;
    g_m.area = MAPVIEW_CLOSE;           /* no focus frame on the map */
    mouse(HW_MOUSE_MOVE, 0, 0, 0);
    host_pages_render(&g_pages, s);
    for (int y = r.y; y < r.y + r.h; y++) {
        for (int x = r.x; x < r.x + r.w; x++) {
            uint32_t c = s->px[(y * v.scale + v.scale / 2) * s->w + x * v.scale +
                               v.scale / 2];
            if (!mapview_pick(&g_m, v, x, y, &cx, &cy)) {
                bad += c != hw_theme_default()->color[HW_COL_FIELD];
                continue;
            }
            MapStyle st = map_palette_style(layer, g_m.grid.cell[cx][cy]);
            bad += c != st.color && c != st.ink;
            used++;
        }
    }
    CHECKF(used > 0 && bad == 0, "%dx%d layer %d: %d of %d px wrong", s->w, s->h, layer,
           bad, used);
    g_m.show_grid = 1;
}

/* Every cell in view maps to the screen and back, at every zoom. */
static void check_picking(int w, int h)
{
    static const HostUiKey corner[] = { HOST_UI_KEY_LEFT, HOST_UI_KEY_RIGHT };
    HwView v = host_pages_view(&g_pages);
    for (int zoom = 0; zoom <= MAPVIEW_ZOOM_MAX; zoom++) {
        for (int side = 0; side < 2; side++) {
            int seen = 0, bad = 0, x, y, cx, cy;
            g_m.area = MAPVIEW_MAP;
            key(HOST_UI_KEY_HOME);
            for (int i = 0; i < 130; i++) key(corner[side]);
            for (int i = 0; i < zoom; i++) key(HOST_UI_KEY_PAGE_UP);
            CHECK(g_m.zoom == zoom);
            for (int c = 0; c < 128 * 64; c++) {
                if (!mapview_cell_pos(&g_m, v, c / 64, c % 64, &x, &y)) continue;
                seen++;
                bad += !mapview_pick(&g_m, v, x, y, &cx, &cy) || cx != c / 64 ||
                       cy != c % 64;
            }
            CHECKF(seen > 0 && bad == 0 && (zoom || seen == 128 * 64),
                   "%dx%d zoom %d: %d of %d cells wrong", w, h, zoom, bad, seen);
            CHECKF(mapview_cell_pos(&g_m, v, g_m.sel_x, g_m.sel_y, &x, &y),
                   "%dx%d zoom %d: chosen cell %d,%d out of view", w, h, zoom, g_m.sel_x,
                   g_m.sel_y);
            CHECK(g_m.sel_x == (side ? 127 : 0));
        }
    }
    key(HOST_UI_KEY_HOME);
    CHECK(g_m.zoom == 0);
}

static void test_page(int w, int h)
{
    HwSurface s = { 0 };
    HwRect r;
    int x, y, cx, cy, nx, ny;
    new_planet();
    memcpy(g_copy, g_mem, MEM);
    start(w, h);
    HwView v = host_pages_view(&g_pages);
    CHECK(g_active == 1);
    host_pages_render(&g_pages, &s);                    /* "Waiting" */
    layout_check(&g_pages, "map viewer waiting");
    CHECK(!g_m.picture.px);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1);

    static const int layers[] = { GUEST_LAYER_TERRAIN, GUEST_LAYER_BIOMES,
                                  GUEST_LAYER_EVENTS };
    for (int i = 0; i < 3; i++) check_pixels(&s, layers[i]);
    check_picking(w, h);

    /* The map is drawn again only when something on it changes. */
    host_pages_render(&g_pages, &s);
    unsigned long drawn = g_m.pictures;
    HwRect map = mapview_map_rect(v);
    for (int i = 0; i < 20; i++) {
        mouse(HW_MOUSE_MOVE, map.x + i * map.w / 20, map.y + map.h / 2, 0);
        CHECK(mapview_sample(&g_m, g_mem, MEM) == 0);
        host_pages_render(&g_pages, &s);
    }
    CHECK(g_m.pictures == drawn);
    w16(SYM(SCENARIO_TIME_AGE), 50);                    /* time passes */
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1);
    host_pages_render(&g_pages, &s);
    CHECK(g_m.pictures == drawn);
    unsigned long frame = g_pages.frame;
    host_pages_update(&g_pages, &s);
    CHECK(g_pages.frame <= frame + 1);
    put_coarse(SYM(PLANET_COARSE_GRID_B706), 0, 0, 0xB0);   /* events are shown */
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1);
    host_pages_render(&g_pages, &s);
    CHECK(g_m.pictures == drawn + 1);
    layout_check(&g_pages, "map viewer");
    new_planet();
    w16(SYM(SCENARIO_TIME_AGE), 50);
    mapview_sample(&g_m, g_mem, MEM);

    /* A game message: the page says so until the next step boundary. */
    mapview_set_waiting(&g_m, 1);
    host_pages_render(&g_pages, &s);
    HwRect bar;
    mapview_button_rect(v, MAPVIEW_FIT, &bar);
    int warn[2] = { 0, 0 };
    for (int on = 1; on >= 0; on--) {
        mapview_set_waiting(&g_m, on);
        mouse(HW_MOUSE_MOVE, 0, 0, 0);
        host_pages_render(&g_pages, &s);
        layout_check(&g_pages, "map viewer");
        for (int i = (bar.y - 18) * v.scale * s.w; i < bar.y * v.scale * s.w; i++)
            warn[on] += s.px[i] == hw_theme_default()->color[HW_COL_TEXT_WARN];
    }
    CHECKF(warn[1] > 100 && !warn[0], "waiting: %d px, not waiting: %d px", warn[1],
           warn[0]);

    /* The wheel zooms where the pointer is; dragging moves the map along. */
    CHECK(mapview_cell_pos(&g_m, v, 40, 20, &x, &y));
    for (int i = 1; i <= MAPVIEW_ZOOM_MAX; i++) {
        mouse(HW_MOUSE_WHEEL, x, y, 1);
        CHECK(g_m.zoom == i && mapview_pick(&g_m, v, x, y, &cx, &cy));
        CHECKF(abs(cx - 40) + abs(cy - 20) <= (w < 640), "%dx%d wheel %d: %d,%d", w, h, i,
               cx, cy);          /* a cell is barely a px at 320x200 */
    }
    mouse(HW_MOUSE_WHEEL, x, y, 1);
    CHECK(g_m.zoom == MAPVIEW_ZOOM_MAX);
    for (int i = 0; i < 4; i++) mouse(HW_MOUSE_WHEEL, x, y, -1);
    CHECK(mapview_pick(&g_m, v, x, y, &cx, &cy) && abs(cx - 40) + abs(cy - 20) <= (w < 640));
    int sel = g_m.sel_x;
    int tx = map.x + map.w / 2, ty = map.y + map.h / 2;
    mouse(HW_MOUSE_DOWN, x, y, 0);
    mouse(HW_MOUSE_MOVE, tx, ty, 0);
    mouse(HW_MOUSE_UP, tx, ty, 0);
    CHECK(mapview_pick(&g_m, v, tx, ty, &cx, &cy) && abs(cx - 40) < 2 && abs(cy - 20) < 2);
    CHECK(g_m.sel_x == sel && !g_m.dragging);           /* a drag selects nothing */
    CHECK(mapview_cell_pos(&g_m, v, 41, 21, &x, &y));
    mouse(HW_MOUSE_DOWN, x, y, 0);
    mouse(HW_MOUSE_UP, x, y, 0);
    CHECK(g_m.sel_x == 41 && g_m.sel_y == 21);
    /* Keys wait until the drag is over, or the map would jump. */
    mouse(HW_MOUSE_DOWN, tx, ty, 0);
    mouse(HW_MOUSE_MOVE, tx + 9, ty, 0);
    int zoomed = g_m.zoom;
    host_pages_char(&g_pages, '-');
    key(HOST_UI_KEY_PAGE_DOWN);
    CHECK(g_m.zoom == zoomed && g_m.dragging);
    mouse(HW_MOUSE_UP, tx + 9, ty, 0);
    /* A drag whose button-up got lost ends with the focus. */
    mouse(HW_MOUSE_DOWN, tx, ty, 0);
    mouse(HW_MOUSE_MOVE, tx + 9, ty, 0);
    host_pages_release_buttons(&g_pages);
    int64_t left = g_m.left;
    CHECK(!g_m.dragging);
    mouse(HW_MOUSE_MOVE, tx - 30, ty, 0);
    CHECK(g_m.left == left);
    /* Dragged far past the edge it stops there. */
    mouse(HW_MOUSE_DOWN, tx, ty, 0);
    for (int i = 0; i < 2; i++) mouse(HW_MOUSE_MOVE, tx + 5000 * (i + 1), ty, 0);
    mouse(HW_MOUSE_UP, tx + 10000, ty, 0);
    CHECK(mapview_pick(&g_m, v, map.x, ty, &cx, &cy) && cx == 0);
    CHECK(mapview_cell_pos(&g_m, v, 0, cy, &nx, &ny));

    /* Buttons, by mouse; then the keys that do the same. */
    CHECK(mapview_button_rect(v, MAPVIEW_FIT, &r));
    click(r);
    CHECK(g_m.zoom == 0);
    mapview_button_rect(v, MAPVIEW_ZOOM_IN, &r);
    click(r);
    CHECK(g_m.zoom == 1);
    mapview_button_rect(v, MAPVIEW_ZOOM_OUT, &r);
    click(r);
    CHECK(g_m.zoom == 0);
    mapview_button_rect(v, MAPVIEW_GRID, &r);
    drawn = g_m.pictures;
    click(r);
    host_pages_render(&g_pages, &s);
    CHECK(!g_m.show_grid && g_m.pictures == drawn + 1);
    host_pages_char(&g_pages, 'g');
    host_pages_char(&g_pages, '+');
    CHECK(g_m.show_grid && g_m.zoom == 1);
    host_pages_char(&g_pages, '-');
    CHECK(g_m.zoom == 0);
    for (int i = MAPVIEW_ZOOM_IN; i <= MAPVIEW_CLOSE; i++) {
        mapview_button_rect(v, i, &r);
        CHECKF(r.x >= 0 && r.x + r.w <= v.w && r.y + r.h <= v.h, "button %d fits %dx%d", i,
               w, h);
    }
    int area = g_m.area;
    for (int i = 0; i < MAPVIEW_AREAS; i++) {
        key(HOST_UI_KEY_TAB);
        host_pages_render(&g_pages, &s);
        /* With the map in use, every value of the cell must be readable. */
        const char *const *some = la_data;
        if (g_m.area == MAPVIEW_MAP) {
            CHECK(g_m.sel_x >= 0);
            la_data = NULL;
        }
        layout_check(&g_pages, "map viewer");
        la_data = some;
    }
    CHECK(g_m.area == area);
    w16(SYM(SCENARIO_TIME_AGE), 0);
    CHECK(!memcmp(g_copy, g_mem, MEM));                 /* guest untouched */

    mapview_button_rect(v, MAPVIEW_CLOSE, &r);
    click(r);
    CHECK(!host_pages_visible(&g_pages) && g_active == 0 && !g_m.mem && !g_m.picture.px);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 0);       /* closed: no work */
    hw_surface_free(&s);
}

/* All layers at sizes from tiny to 4K, zoomed in and out. */
static void test_sizes(void)
{
    static const int size[][2] = { { 200, 110 }, { 320, 200 }, { 480, 263 }, { 640, 480 },
                                   { 1000, 611 }, { 1920, 1080 }, { 3840, 2160 } };
    HwSurface s = { 0 };
    new_planet();
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        start(size[i][0], size[i][1]);
        mapview_sample(&g_m, g_mem, MEM);
        for (int n = 0; n < map_layer_count(); n++) {
            for (int zoom = 0; zoom <= MAPVIEW_ZOOM_MAX; zoom += 4) {
                g_m.layer = -1;
                g_m.area = MAPVIEW_LAYERS;
                g_m.zoom = zoom;
                g_m.layer = n ? n - 1 : 1;
                key(n ? HOST_UI_KEY_DOWN : HOST_UI_KEY_UP);
                host_pages_render(&g_pages, &s);
        layout_check(&g_pages, "map viewer");
                CHECK(g_m.layer == n && g_m.picture.w == g_m.picture_key.p.w);
            }
        }
        CHECK(s.w == size[i][0] && s.h == size[i][1]);
        key(HOST_UI_KEY_ESCAPE);
        CHECK(!host_pages_visible(&g_pages) && g_active == 0);
    }
    hw_surface_free(&s);
}

/* Dot directions, seen through the whole drawing path. */
static void test_arrows(void)
{
    static const int dx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
    static const int dy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
    HwSurface s = { 0 };
    new_planet();
    for (int i = 0; i < 8; i++) {
        for (int x = 0; x < 128; x += 2)
            for (int y = 0; y < 64; y += 2)
                put_coarse(SYM(PLANET_COARSE_GRID_F4EB), x, y, (unsigned)i + 1);
        start(640, 350);
        mapview_sample(&g_m, g_mem, MEM);
        choose(GUEST_LAYER_WIND);
        g_m.show_grid = 0;
        g_m.zoom = MAPVIEW_ZOOM_MAX;
        host_pages_render(&g_pages, &s);
        layout_check(&g_pages, "map viewer");
        /* Block 0,0: the head end has more ink than the tail end. */
        const MapProjection *p = &g_m.picture_key.p;
        int size = (int)(2 * p->z / 65536), head = 0, tail = 0;
        uint32_t color = map_palette_style(GUEST_LAYER_WIND, 1 + i).color;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                int along = (2 * x - size) * dx[i] + (2 * y - size) * dy[i];
                if (x + 2 >= size || y + 2 >= size ||
                    s.w == 0 || g_m.picture.px[y * g_m.picture.w + x] == color) continue;
                head += along > size / 8;
                tail += along < -size / 8;
            }
        CHECKF(head > tail && tail > 0, "arrow %d: head %d px, tail %d px", i + 1, head,
               tail);
        key(HOST_UI_KEY_ESCAPE);
    }
    hw_surface_free(&s);
}

static void test_planets(void)
{
    HwSurface s = { 0 };
    int w, h;
    new_planet();
    w16(SYM(GRAPH_VIEW_INDEX_WORD), GUEST_LAYER_RAIN);
    start(640, 350);
    CHECK(mapview_image(&g_m, &w, &h) == NULL);
    mapview_sample(&g_m, g_mem, MEM);
    CHECK(g_m.grid.layer == GUEST_LAYER_RAIN);          /* as in the Map window */

    /* Another planet while the page is open: same layer, nothing else kept. */
    g_m.area = MAPVIEW_MAP;
    key(HOST_UI_KEY_RIGHT);
    key(HOST_UI_KEY_PAGE_UP);
    CHECK(g_m.sel_x >= 0 && g_m.zoom == 1);
    g_mem[SYM(PLANET_NAME_FIELD)] = 'X';
    put_coarse(SYM(PLANET_COARSE_GRID_46C2), 0, 0, 255);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1);
    CHECK(g_m.sel_x == -1 && g_m.zoom == 0 && g_m.grid.layer == GUEST_LAYER_RAIN);
    CHECK(g_m.grid.cell[0][0] == 7);
    /* The same date and name but other cells, as after loading: still seen. */
    put_coarse(SYM(PLANET_COARSE_GRID_46C2), 0, 0, 0);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1 && g_m.grid.cell[0][0] == 0);

    /* No planet: a message, no map, no export. */
    w16(SYM(SCENARIO_SELECTOR_WORD), 0);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1 && !g_m.loaded);
    host_pages_render(&g_pages, &s);
    for (int i = 0; i < MAPVIEW_AREAS; i++) {
        if (g_m.area != MAPVIEW_CLOSE) {
            key(HOST_UI_KEY_ENTER);
            key(HOST_UI_KEY_DOWN);
            key(HOST_UI_KEY_PAGE_UP);
        }
        key(HOST_UI_KEY_TAB);
        host_pages_render(&g_pages, &s);
        layout_check(&g_pages, "map viewer");
    }
    HwRect r;
    mapview_button_rect(host_pages_view(&g_pages), MAPVIEW_PNG, &r);
    g_logs = 0;
    click(r);
    CHECK(g_logs == 0 && g_m.status_is_error && mapview_image(&g_m, &w, &h) == NULL);

    /* DaisyWorld: one class for its seven values, and it says why. */
    new_planet();
    w16(SYM(SCENARIO_SELECTOR_WORD), 5);
    w16(SYM(SCENARIO_ID_WORD), 11);
    CHECK(mapview_sample(&g_m, g_mem, MEM) == 1);
    choose(GUEST_LAYER_BIOMES);
    int daisies = g_m.grid.cell[0][1];
    CHECK(!strcmp(g_m.grid.cls[daisies].text, "Daisies"));
    for (int y = 1; y < 8; y++) CHECK(g_m.grid.cell[0][y] == daisies);
    CHECK(strstr(g_m.grid.notes, "not known"));
    choose(GUEST_LAYER_RAIN);
    CHECK(strstr(g_m.grid.notes, "Not simulated"));
    choose(GUEST_LAYER_AIR_TEMP);
    CHECK(!strstr(g_m.grid.notes, "Not simulated"));
    host_pages_render(&g_pages, &s);
    CHECK(mapview_sample(&g_m, g_mem, MEM - 1) == 0 && mapview_sample(&g_m, NULL, MEM) == 0);
    key(HOST_UI_KEY_ESCAPE);
    hw_surface_free(&s);
}

/* ---- export ------------------------------------------------------------- */

static uint32_t rgb_at(const uint8_t *rgb, int w, int x, int y)
{
    const uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
    return 0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

static void test_export(void)
{
    static const char prefix[] = "[UI] map view export saved: ";
    char path[2][512];
    HwRect r;
    int w, h, bad = 0, blank = 0;
    new_planet();
    memcpy(g_copy, g_mem, MEM);
    start(640, 350);
    HwView v = host_pages_view(&g_pages);
    mapview_sample(&g_m, g_mem, MEM);
    choose(GUEST_LAYER_BIOMES);
    g_m.zoom = 5;                                       /* the file has it all */
    uint8_t *rgb = mapview_image(&g_m, &w, &h);
    CHECK(rgb && w > MAPVIEW_PNG_X + 128 * MAPVIEW_PNG_CELL);
    int legend[MAP_CLASSES_MAX] = { 0 };
    for (int x = 0; rgb && x < 128; x++) {
        for (int y = 0; y < 64; y++) {
            MapStyle st = map_palette_style(g_m.grid.layer, g_m.grid.cell[x][y]);
            int letter = 0;
            for (int i = 3; i < MAPVIEW_PNG_CELL - 3; i++)
                for (int j = 3; j < MAPVIEW_PNG_CELL - 3; j++) {
                    uint32_t c = rgb_at(rgb, w, MAPVIEW_PNG_X + x * MAPVIEW_PNG_CELL + i,
                                        MAPVIEW_PNG_Y + y * MAPVIEW_PNG_CELL + j);
                    if (c == 0xFF000000u || c == 0xFFFFFFFFu) letter++;
                    else bad += c != st.color && c != st.ink;
                }
            blank += letter < 8 || letter > 150;
        }
    }
    CHECKF(bad == 0 && blank == 0, "%d px wrong, %d cells without a letter", bad, blank);
    for (int y = 0; rgb && y < h; y++)
        for (int x = MAPVIEW_PNG_X + 128 * MAPVIEW_PNG_CELL + 2; x < w; x++)
            for (int i = 0; i < g_m.grid.classes; i++)
                legend[i] += rgb_at(rgb, w, x, y) ==
                             map_palette_style(g_m.grid.layer, i).color;
    for (int i = 0; i < g_m.grid.classes; i++)
        CHECKF((legend[i] > 50) == g_m.grid.cls[i].listed, "legend class %d: %d px", i,
               legend[i]);
    /* Grid off: no numbers above the map either. */
    for (int grid = 0; grid < 2; grid++) {
        int w2, h2, ink = 0;
        g_m.show_grid = grid;
        uint8_t *img = mapview_image(&g_m, &w2, &h2);
        for (int y = MAPVIEW_PNG_Y - 18; img && y < MAPVIEW_PNG_Y; y++)
            for (int x = 0; x < w2; x++)
                ink += rgb_at(img, w2, x, y) != rgb_at(img, w2, 0, y);
        CHECKF(img && (ink > 0) == grid, "grid %d: %d px of numbers", grid, ink);
        free(img);
    }
    free(rgb);

    /* Twice in a second: two files. */
    mapview_button_rect(v, MAPVIEW_PNG, &r);
    for (int i = 0; i < 2; i++) {
        uint8_t head[24] = { 0 };
        g_line[0] = 0;
        click(r);
        CHECK(!g_m.status_is_error && !strncmp(g_line, prefix, sizeof prefix - 1));
        snprintf(path[i], sizeof path[i], "%s", g_line + sizeof prefix - 1);
        FILE *f = fopen(path[i], "rb");
        CHECK(f && fread(head, 1, sizeof head, f) == sizeof head &&
              !memcmp(head, "\x89PNG\r\n\x1a\n", 8));
        CHECK((head[18] << 8 | head[19]) == w && (head[22] << 8 | head[23]) == h);
        if (f) fclose(f);
    }
    CHECK(strcmp(path[0], path[1]));
    CHECK(remove(path[0]) == 0 && remove(path[1]) == 0);

    /* Refused in the game folder; other failures are reported too. */
    g_m.host.game_dir = ".";
    click(r);
    CHECK(g_m.status_is_error && strstr(g_m.status, "game folder"));
    CHECK(strstr(g_line, "[UI] map view export refused: ") == g_line);
    g_m.host.game_dir = NULL;
    g_m.host.export_dir = "no_such_dir/sub";
    click(r);
    CHECK(g_m.status_is_error);
    CHECK(!memcmp(g_copy, g_mem, MEM));
    key(HOST_UI_KEY_ESCAPE);
}

static void test_speech(void)
{
    start(640, 350);
    SPEAKS(&g_pages, HOST_PAGE_MAPVIEW, "Map viewer|Tab next");
    /* The map has the keyboard: the whole cell, also where it covers the lists. */
    new_planet();
    mapview_sample(&g_m, g_mem, MEM);
    for (int i = 0; i < MAPVIEW_AREAS && g_m.area != MAPVIEW_MAP; i++) key(HOST_UI_KEY_TAB);
    CHECK(g_m.area == MAPVIEW_MAP);
    key(HOST_UI_KEY_RIGHT);
    SPEAKS(&g_pages, HOST_PAGE_MAPVIEW, "Map. Cell 64, 32: Depth|Surface: Shelf|Current: N");
}

int main(void)
{
    static const char *const values[] = { ";  ", "Sapients", NULL };
    la_data = values;           /* a short form of the cell beside the lists */
    test_palette();
    test_classes();
    test_page(320, 200);
    test_page(640, 350);
    test_page(1280, 700);
    test_page(1920, 1080);
    test_sizes();
    test_arrows();
    test_planets();
    test_export();
    test_speech();
    return ht_finish("mapview");
}
