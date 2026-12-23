/*
 * save_catalog_test.c - the list of saves, and copying, renaming and removing
 * them (issue #34).
 *
 * host-test-sources: src/recomp/host/save_catalog.c src/recomp/host/save_files.c
 * host-test-sources: src/recomp/host/save_trash.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/save_sync.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/pla_file.c src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/guest_grid.c src/recomp/host/guest_map_view.c
 * host-test-sources: src/recomp/host/map_classes.c src/recomp/host/map_legend.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif
#include "save_fixture.h"
#include "recomp/host/export_file.h"
#include "recomp/host/map_classes.h"
#include "recomp/host/save_catalog.h"
#include "recomp/host/save_files.h"
#include "recomp_symbols.h"
#ifdef _WIN32
#include <direct.h>
#define chdir _chdir
#else
#include <unistd.h>
#endif

static char g_err[HOST_PATH_MAX + 400], g_out[HOST_PATH_MAX];

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

static int link_dir(const char *link, const char *target)
{
#ifdef _WIN32
    char cmd[300];
    snprintf(cmd, sizeof cmd, "cmd /c mklink /J %s %s >nul", link, target);
    return system(cmd) == 0;
#else
    return symlink(target, link) == 0;
#endif
}

static const SaveEntry *find(SaveKind kind, const char *name)
{
    for (int i = 0; i < save_catalog_count(); i++) {
        const SaveEntry *e = save_catalog_at(i);
        if (e->kind == kind && !strcmp(host_path_base(e->path), name)) return e;
    }
    return NULL;
}

static int count(SaveKind kind)
{
    int n = 0;
    for (int i = 0; i < save_catalog_count(); i++) n += save_catalog_at(i)->kind == kind;
    return n;
}

static void read_all(void) { while (save_catalog_step(3)) { } }

/* ---- the list ------------------------------------------------------------ */

static void test_list(void)
{
    char s[100];
    save_catalog_reset();
    save_catalog_scan("");
    CHECK(save_catalog_count() == 0 && !save_catalog_failed(SAVE_KIND_BACKUP));

    host_mkdir("work"); host_mkdir("work/quick"); host_mkdir("work/autosaves");
    host_mkdir("work/backups"); host_mkdir("folder.pla"); host_mkdir("synced");
    sf_planet("Terra", 4500);
    CHECK(sf_write("earth.pla", PLA_FILE_SIZE, 1700000000));
    CHECK(sf_write("work/quick/slot_2.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("work/autosaves/auto.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("work/backups/earth_20260102-030405-006-001.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("synced/other.pla", PLA_FILE_SIZE, 0));
    CHECK(sf_write("notes.txt", 10, 0));
    CHECK(sf_write("~$earth.pla.12-1.lvtmp", 10, 0));
    CHECK(sf_write("PADDED.PLA", PLA_FILE_SIZE + 5, 0));
    CHECK(sf_write("short.pla", 30000, 0));
    sf_put(39156, 99, 2);
    CHECK(sf_write("bad_scale.pla", PLA_FILE_SIZE, 0));

    save_catalog_scan("");
    CHECK(count(SAVE_KIND_PLANET) == 4 && count(SAVE_KIND_QUICK) == 1 &&
          count(SAVE_KIND_AUTOSAVE) == 1 && count(SAVE_KIND_BACKUP) == 1);
    const SaveEntry *e = find(SAVE_KIND_PLANET, "earth.pla");
    CHECK(e && !strcmp(e->path, "earth.pla") && !e->read && !save_entry_loadable(e));
    CHECK(e->mtime == 1700000000 && e->size == PLA_FILE_SIZE);
    uint32_t id = e->id;
    CHECK(save_catalog_step(2) == 2);
    read_all();
    e = save_catalog_find(id);
    CHECK(save_entry_loadable(e) && !strcmp(e->planet, "Terra") && e->map);
    CHECK(!strcmp(save_entry_scenario(e), "Earth Modern"));
    save_entry_clock(e, s, sizeof s);
    CHECKF(!strcmp(s, "4,500,001,990.3 Years"), "clock '%s'", s);
    CHECK(!save_entry_problem(e)[0]);
    save_entry_label(find(SAVE_KIND_QUICK, "slot_2.pla"), s, sizeof s);
    CHECK(!strcmp(s, "Slot 2"));

    /* What the game could load, and why not. */
    CHECK(save_entry_loadable(find(SAVE_KIND_PLANET, "PADDED.PLA")));
    e = find(SAVE_KIND_PLANET, "short.pla");
    CHECK(!save_entry_loadable(e) && strstr(save_entry_problem(e), "incomplete") && !e->map);
    e = find(SAVE_KIND_PLANET, "bad_scale.pla");
    CHECK(!save_entry_loadable(e) && strstr(save_entry_problem(e), "time scale"));
    save_entry_clock(e, s, sizeof s);
    CHECK(!s[0] && !strcmp(e->planet, "Terra"));

    /* Again: what did not change stays, and what did is read again. */
    sf_planet("Terra II", 4600);
    CHECK(sf_write("short.pla", PLA_FILE_SIZE, 0));
    uint32_t old = find(SAVE_KIND_PLANET, "short.pla")->id;
    save_catalog_scan("synced/other.pla");
    CHECK(save_catalog_find(id) && save_catalog_find(id)->read);
    CHECK(!save_catalog_find(old));
    CHECK(find(SAVE_KIND_PLANET, "other.pla") && count(SAVE_KIND_PLANET) == 5);
    CHECK(save_catalog_step(100) == 2);
    CHECK(!strcmp(find(SAVE_KIND_PLANET, "short.pla")->planet, "Terra II"));
    save_catalog_scan("earth.pla");             /* its folder is listed once */
    CHECK(count(SAVE_KIND_PLANET) == 4);

    /* Other backup folders, and one that is a file. */
    set_env("SIMEARTH_BACKUP_DIR", "synced");
    save_catalog_scan("");
    CHECK(count(SAVE_KIND_BACKUP) == 1 && find(SAVE_KIND_BACKUP, "other.pla"));
    set_env("SIMEARTH_BACKUP_DIR", "notes.txt");
    save_catalog_scan("");
    CHECK(count(SAVE_KIND_BACKUP) == 0 && save_catalog_failed(SAVE_KIND_BACKUP));
    set_env("SIMEARTH_BACKUP_DIR", "");
}

static int g_lists;
static int own_source(void *user)
{
    g_lists++;
    save_catalog_add(SAVE_KIND_AUTOSAVE, (const char *)user);
    save_catalog_add(SAVE_KIND_AUTOSAVE, "nothing.pla");
    return 0;
}

static void test_source(void)
{
    SaveSource src = { SAVE_KIND_AUTOSAVE, own_source, "synced/other.pla" };
    save_catalog_set_source(&src);
    save_catalog_scan("");
    CHECK(g_lists == 1 && count(SAVE_KIND_AUTOSAVE) == 1);
    CHECK(find(SAVE_KIND_AUTOSAVE, "other.pla"));
    save_catalog_reset();
    save_catalog_scan("");
    CHECK(g_lists == 1 && find(SAVE_KIND_AUTOSAVE, "auto.pla"));
}

/* The preview shows what the map viewer shows for the same planet. */
static void test_map(void)
{
    static uint8_t mem[0xA0000];
    static MapClassGrid grid;
    int differ = 0;
    sf_planet("Map", 4500);
    CHECK(sf_write("map.pla", PLA_FILE_SIZE, 0));
    memcpy(mem + SIMEARTH_SYM_PLANET_PRIMARY_CELL_GRID_LINEAR,
           sf_data + PLA_TERRAIN_OFFSET, 16384);
    mem[SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR] = 4;
    mem[SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR] = 8;
    mem[SIMEARTH_SYM_SEA_LEVEL_WORD_LINEAR] = 10;
    CHECK(map_classes_build(mem, sizeof mem, GUEST_LAYER_TERRAIN, &grid));
    save_catalog_scan("");
    read_all();
    const SaveEntry *e = find(SAVE_KIND_PLANET, "map.pla");
    CHECK(e && e->map);
    for (int x = 0; e && e->map && x < 128; x++)
        for (int y = 0; y < 64; y++)
            differ += e->map[y * SAVE_MAP_W + x] != grid.cell[x][y];
    CHECKF(differ == 0, "%d cells differ from the map viewer", differ);
}

/* ---- files --------------------------------------------------------------- */

static int copy(const char *from, const char *dir, const char *name)
{
    return save_file_copy(from, dir, name, "game", g_out, sizeof g_out, g_err,
                          sizeof g_err);
}
static int rename_to(const char *path, const char *name)
{
    return save_file_rename(path, name, "game", g_out, sizeof g_out, g_err, sizeof g_err);
}

static int leftovers;
static int see(void *user, const char *name)
{
    (void)user;
    leftovers += strstr(name, ".lvtmp") != NULL;
    return 0;
}

static void test_copy(void)
{
    host_remove("~$earth.pla.12-1.lvtmp");
    sf_planet("Copy", 4500);
    CHECK(sf_write("a.pla", PLA_FILE_SIZE + 9, 0));
    CHECK(copy("a.pla", ".", "a") && !strcmp(g_out, "a (2).pla"));
    CHECK(sf_same("a (2).pla", PLA_FILE_SIZE + 9));         /* every byte */
    CHECK(copy("a (2).pla", ".", "a (2)") && !strcmp(g_out, "a (3).pla"));
    CHECK(copy("a.pla", "synced", "b") && !strcmp(g_out, "synced/b.pla"));
    CHECK(copy("a.pla", ".", "x/..\\y:z") && !strcmp(g_out, "x_.._y_z.pla"));
    CHECK(copy("a.pla", ".", " .") && sf_there(g_out));     /* nothing usable left */
    CHECK(!copy("bad_scale.pla", ".", "c") && strstr(g_err, "damaged"));
    CHECK(!copy("missing.pla", ".", "c") && strstr(g_err, "Not copied"));
    CHECK(!sf_there("c.pla"));
    CHECK(!copy("a.pla", "nowhere", "c") && g_err[0]);
    leftovers = 0;
    host_list_dir(".", see, NULL);
    CHECKF(leftovers == 0, "%d temporary files left", leftovers);
}

static void test_rename(void)
{
    sf_planet("Copy", 4500);
    CHECK(sf_write("synced/r.pla", PLA_FILE_SIZE, 0));
    CHECK(rename_to("synced/r.pla", "New name.PLA"));
    CHECK(!strcmp(g_out, "synced/New name.pla"));
    CHECK(sf_same("synced/New name.pla", PLA_FILE_SIZE) && !sf_there("synced/r.pla"));
    CHECK(rename_to(g_out, "New name"));                    /* no change */
    CHECK(rename_to("synced/New name.pla", "../out") && !strcmp(g_out, "synced/.._out.pla"));
    CHECK(!rename_to("synced/.._out.pla", "other") && strstr(g_err, "already"));
    CHECK(sf_there("synced/.._out.pla") && sf_there("synced/other.pla"));
    CHECK(!rename_to("synced/.._out.pla", "  ") && sf_there("synced/.._out.pla"));
    CHECK(!rename_to("synced/.._out.pla", ".pla") || sf_there(g_out));
    CHECK(!rename_to("gone.pla", "x") && strstr(g_err, "no longer"));
    CHECK(!rename_to("notes.txt", "x") && !rename_to("folder.pla", "x"));
}

static SaveTrashResult g_trash_says;
static char g_trashed[HOST_PATH_MAX];
static SaveTrashResult fake_trash(void *user, const char *path, char *err, size_t n)
{
    (void)user;
    snprintf(g_trashed, sizeof g_trashed, "%s", path);
    snprintf(err, n, "no");
    return g_trash_says;
}

static SaveTrashResult trash(const char *path, SaveTrashFn fn)
{
    g_trashed[0] = '\0';
    return save_file_trash(path, "game", fn, NULL, g_err, sizeof g_err);
}

static void test_remove(void)
{
    char full[HOST_PATH_MAX];
    sf_planet("Gone", 1);
    CHECK(sf_write("t.pla", PLA_FILE_SIZE, 0) && host_path_abs("t.pla", full, sizeof full));
    g_trash_says = SAVE_TRASH_DONE;
    CHECK(trash("t.pla", fake_trash) == SAVE_TRASH_DONE && !strcmp(g_trashed, full));
    CHECK(trash("t.pla", NULL) == SAVE_TRASH_NONE && sf_there("t.pla"));
    CHECK(trash("notes.txt", fake_trash) == SAVE_TRASH_FAILED && !g_trashed[0]);
    CHECK(trash("folder.pla", fake_trash) == SAVE_TRASH_FAILED && !g_trashed[0]);
    CHECK(save_file_delete("t.pla", "game", g_err, sizeof g_err) && !sf_there("t.pla"));
    CHECK(!save_file_delete("t.pla", "game", g_err, sizeof g_err));
    CHECK(!save_file_delete("notes.txt", "game", g_err, sizeof g_err) &&
          sf_there("notes.txt"));
}

/* Nothing in the game folder changes, whatever the path looks like. */
static void test_game_folder(void)
{
    static const char *const paths[] = {
        "game/g.pla", "synced/../game/g.pla", "link/g.pla"
    };
    char full[HOST_PATH_MAX];
    host_mkdir("game");
    export_root_remember("game");
    sf_planet("Game", 4500);
    CHECK(sf_write("game/g.pla", PLA_FILE_SIZE, 0));
    CHECK(link_dir("link", "game"));
    g_trash_says = SAVE_TRASH_DONE;
    for (int i = 0; i < 3; i++) {
        CHECK(!rename_to(paths[i], "x") && strstr(g_err, "game folder"));
        CHECK(trash(paths[i], fake_trash) == SAVE_TRASH_FAILED && !g_trashed[0]);
        CHECK(!save_file_delete(paths[i], "game", g_err, sizeof g_err));
    }
    CHECK(!copy("a.pla", "game", "a") && !copy("a.pla", "link", "a"));
    CHECK(copy("game/g.pla", ".", "g") && sf_same("g.pla", PLA_FILE_SIZE));

    /* Started inside it, where save_path_check() lets plain names pass. */
    CHECK(host_path_abs("game", full, sizeof full));
    CHECK(chdir("game") == 0);
    CHECK(!save_file_rename("g.pla", "x", full, g_out, sizeof g_out, g_err, sizeof g_err));
    CHECK(!save_file_delete("g.pla", full, g_err, sizeof g_err));
    CHECK(!save_file_copy("g.pla", ".", "x", full, g_out, sizeof g_out, g_err,
                          sizeof g_err));
    CHECK(chdir("..") == 0);
    CHECK(sf_same("game/g.pla", PLA_FILE_SIZE) && !sf_there("game/x.pla") &&
          !sf_there("game/a.pla"));
}

/* The Linux trash, in a folder of this test.  The Recycle Bin of Windows belongs
 * to the person at this computer, so nothing goes there. */
static void test_desktop_trash(void)
{
#ifdef __linux__
    char data[HOST_PATH_MAX], path[HOST_PATH_MAX], text[600] = "";
    CHECK(host_path_abs("data home", data, sizeof data));
    set_env("XDG_DATA_HOME", data);
    for (int i = 0; i < 2; i++) {
        sf_planet("Trash", 1);
        CHECK(sf_write("50% \xC3\xA9.pla", PLA_FILE_SIZE, 0));
        CHECK(host_path_abs("50% \xC3\xA9.pla", path, sizeof path));
        CHECK(save_trash_desktop(NULL, path, g_err, sizeof g_err) == SAVE_TRASH_DONE);
        CHECK(!sf_there(path));
    }
    CHECK(sf_same("data home/Trash/files/50% \xC3\xA9.pla", PLA_FILE_SIZE));
    CHECK(sf_same("data home/Trash/files/50% \xC3\xA9.pla.2", PLA_FILE_SIZE));
    FILE *f = fopen("data home/Trash/info/50% \xC3\xA9.pla.trashinfo", "rb");
    CHECK(f && fread(text, 1, sizeof text - 1, f) > 0);
    if (f) fclose(f);
    CHECK(!strncmp(text, "[Trash Info]\nPath=/", 19) &&
          strstr(text, "/50%25%20%C3%A9.pla\nDeletionDate=2"));
    CHECK(sf_write("k.pla", 10, 0) && host_path_abs("k.pla", path, sizeof path));
    set_env("XDG_DATA_HOME", "/proc/none");
    CHECK(save_trash_desktop(NULL, path, g_err, sizeof g_err) == SAVE_TRASH_NONE);
    CHECK(sf_there("k.pla"));
#endif
}

int main(void)
{
    test_list();
    test_source();
    test_map();
    test_copy();
    test_rename();
    test_remove();
    test_game_folder();
    test_desktop_trash();
    save_catalog_reset();
    return ht_finish("save_catalog");
}
