/*
 * open_files_test.c - planets opened from outside the game (issue #37): the list of
 * recent planets and its page, checking requests and the command line, handing a file
 * to another process, and the desktop association against made-up targets.
 *
 * Nothing here touches the registry or the user's data folder.
 *
 * host-test-sources: src/recomp/host/recents.c src/recomp/host/open_request.c
 * host-test-sources: src/recomp/host/open_handoff.c src/recomp/host/file_assoc.c
 * host-test-sources: src/recomp/host/page_recents.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/guest_state.c src/recomp/host/save_paths.c
 * host-test-sources: src/recomp/host/host_path.c src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c
 */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include "host_test.h"
#include "speaks.h"
#include "settings_stubs.h"
#include "recomp/host/file_assoc.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/host_path.h"
#include "recomp/host/open_handoff.h"
#include "recomp/host/open_request.h"
#include "layout_audit.h"
#include "recomp/host/page_recents.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/recents.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_ui.h"
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define getpid _getpid
#else
#include <time.h>
#include <unistd.h>
#endif

static const char *g_game_dir = "";
const char *sim_runtime_game_dir(void) { return g_game_dir; }
int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }

static char g_opened[HOST_PATH_MAX];
int save_ui_open(const char *path, const char *label)
{
    CHECK(!strcmp(label, host_path_base(path)));
    snprintf(g_opened, sizeof g_opened, "%s", path);
    return 1;
}

static HostPages g_pages;

static void write_text(const char *path, const char *text)
{
    FILE *f = host_fopen(path, "wb");
    CHECKF(f != NULL, "cannot write %s", path);
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static const char *read_text(const char *path)
{
    static char b[60000];
    FILE *f = host_fopen(path, "rb");
    size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return b;
}

static const char *full(const char *name)
{
    static char b[4][HOST_PATH_MAX];
    static int i;
    i = (i + 1) & 3;
    CHECK(host_path_abs(name, b[i], sizeof b[i]));
    return b[i];
}

/* A planet that the loader accepts. */
static void write_planet(const char *path, const char *name)
{
    static uint8_t b[PLA_FILE_SIZE];
    memset(b, 0, sizeof b);
    snprintf((char *)b + 2, 40, "%s", name);
    memcpy(b + 0x41, "CITYMCRP", 8);
    b[39156] = 1;
    b[39810] = 4;
    FILE *f = host_fopen(path, "wb");
    if (f) { fwrite(b, 1, sizeof b, f); fclose(f); }
    CHECKF(pla_file_check(path, NULL) == 0, "%s: errors %u", path,
           pla_file_check(path, NULL));
}

static int make_dir(const char *dir)
{
    char err[300];
    return save_dir_prepare(dir, "", err, sizeof err);
}

/* ---- the list ------------------------------------------------------------ */

#define LIST "list.txt"

static void test_recents(void)
{
    RecentInfo r;
    char name[40];
    remove(LIST);
    recents_init(LIST);
    recents_enable(1);
    CHECK(recents_count() == 0 && !recents_path(0));
    recents_note("a.pla");
    recents_note("b.pla");
    recents_note("a.pla");
    CHECK(recents_count() == 2 && !strcmp(recents_path(0), full("a.pla")) &&
          !strcmp(recents_path(1), full("b.pla")));
    unsigned rev = recents_revision();
    recents_note("a.pla");                      /* nothing new */
    CHECK(recents_revision() == rev);
#ifdef _WIN32
    recents_note("B.PLA");                      /* the same file */
    CHECK(recents_count() == 2 && !strcmp(recents_path(0), full("B.PLA")));
    recents_note("b.pla");
#else
    recents_note("b.pla");
#endif
    /* Lovelock's own copies. */
    recents_note("work/quick/slot_1.pla");
    recents_note("work/autosaves/x.pla");
    recents_note("work/backups/x.pla");
    CHECK(recents_count() == 2 && !strcmp(recents_path(0), full("b.pla")));

    recents_init(LIST);                         /* kept, names in any language */
    CHECK(recents_count() == 2 && !strcmp(recents_path(0), full("b.pla")));
    recents_note("Gr\xC3\xB6\xC3\x9F" "e \xE6\x98\x9F.pla");
    recents_init(LIST);
    CHECK(recents_count() == 3 &&
          !strcmp(host_path_base(recents_path(0)), "Gr\xC3\xB6\xC3\x9F" "e \xE6\x98\x9F.pla"));

    /* Another Lovelock added one meanwhile. */
    char text[3 * HOST_PATH_MAX];
    snprintf(text, sizeof text, "%s\n%.8000s", full("other.pla"), read_text(LIST));
    write_text(LIST, text);
    recents_note("c.pla");
    CHECK(recents_count() == 5 && !strcmp(recents_path(1), full("other.pla")));

    CHECK(recents_remove(recents_path(1)) == 0 && recents_count() == 4);
    CHECK(!strstr(read_text(LIST), "other.pla") && strstr(read_text(LIST), "c.pla"));
    for (int i = 0; i < 15; i++) {
        snprintf(name, sizeof name, "n%d.pla", i);
        recents_note(name);
    }
    CHECK(recents_count() == RECENTS_MAX && !strcmp(recents_path(0), full("n14.pla")) &&
          !strcmp(recents_path(9), full("n5.pla")));

    recents_enable(0);                          /* off: no list, no new entries */
    snprintf(text, sizeof text, "%.8000s", read_text(LIST));
    recents_note("secret.pla");
    CHECK(recents_count() == 0 && !recents_path(0) && !strcmp(text, read_text(LIST)));
    recents_enable(1);
    CHECK(recents_count() == RECENTS_MAX);
    CHECK(recents_clear() == 0 && recents_count() == 0 && !strstr(read_text(LIST), ".pla"));

    /* A broken file: only what can be a path counts. */
    static char junk[3 * HOST_PATH_MAX + 200];
    memset(junk, 'x', 2 * HOST_PATH_MAX);
    snprintf(junk + 2 * HOST_PATH_MAX, HOST_PATH_MAX, "\nrelative.pla\n\n\x01\x02\n%s\r\n%s\n",
             full("a.pla"), full("a.pla"));
    write_text(LIST, junk);
    recents_init(LIST);
    CHECKF(recents_count() == 1 && !strcmp(recents_path(0), full("a.pla")), "%d entries",
           recents_count());
    recents_init("no/such/folder/list.txt");
    recents_note("a.pla");
    CHECK(recents_count() == 0 || recents_count() == 1);    /* no crash, no folder */
    CHECK(host_path_kind("no") == HOST_PATH_ABSENT);
    recents_init("");                           /* safe mode: memory only */
    recents_note("a.pla");
    recents_note("b.pla");
    CHECK(recents_count() == 2);

    write_planet("a.pla", "Terra");
    write_text("bad.pla", "not a planet");
    CHECK(recents_check("a.pla", &r) == RECENT_OK && !strcmp(r.planet, "Terra") &&
          r.type[0] && r.date[0] && r.mtime > 1600000000);
    CHECK(recents_check("bad.pla", &r) == RECENT_DAMAGED && r.file_errors && !r.planet[0]);
    CHECK(recents_check("gone.pla", &r) == RECENT_MISSING);
    CHECK(recents_check("gone/x.pla", &r) == RECENT_MISSING);
    CHECK(recents_check(".", &r) == RECENT_DAMAGED);
}

/* ---- requests ------------------------------------------------------------ */

static const char *ask(const char *path, OpenFrom from, int want_message)
{
    g_opened[0] = 0;
    host_osd_hide();
    CHECK(open_request_submit(path, from));
    CHECKF(open_request_poll(1) == want_message, "%s: %s", path, host_osd_text());
    CHECK(open_request_poll(1) == 0);           /* once */
    return host_osd_text();
}

static void test_requests(void)
{
    static char long_path[HOST_PATH_MAX + 10];
    open_request_enable(1);
    write_planet("a.pla", "Terra");
    write_text("notes.txt", "x");
    CHECK(make_dir("folder.pla") && make_dir("game"));
    write_planet("game/g.pla", "Terra");
    CHECK(open_request_poll(1) == 0 && !g_opened[0]);
    ask("a.pla", OPEN_FROM_DROP, 0);
    CHECK(!strcmp(g_opened, full("a.pla")));
    /* What the file holds is the loader's business. */
    ask("bad.pla", OPEN_FROM_DROP, 0);
    CHECK(g_opened[0]);
    CHECK(strstr(ask("gone.pla", OPEN_FROM_COMMAND_LINE, 1), "gone.pla") && !g_opened[0]);
    CHECK(strstr(ask("notes.txt", OPEN_FROM_DROP, 1), ".pla") && !g_opened[0]);
    CHECK(strstr(ask("folder.pla", OPEN_FROM_DROP, 1), "not a file") && !g_opened[0]);
    g_game_dir = full("game");
    CHECK(strstr(ask("game/g.pla", OPEN_FROM_DROP, 1), "game folder") && !g_opened[0]);
    ask("a.pla", OPEN_FROM_DROP, 0);
    ask("game/g.pla", OPEN_FROM_LIST, 0);       /* loaded before, with F9 */
    CHECK(g_opened[0]);
    g_game_dir = "";

    /* The last one counts. */
    CHECK(open_request_submit("gone.pla", OPEN_FROM_DROP));
    ask("a.pla", OPEN_FROM_DROP, 0);
    CHECK(!strcmp(g_opened, full("a.pla")));
    memset(long_path, 'x', sizeof long_path - 1);
    CHECK(!open_request_submit(long_path, OPEN_FROM_DROP) &&
          !open_request_submit("", OPEN_FROM_DROP) && open_request_poll(1) == 0);

    open_request_enable(0);
    CHECK(!open_request_enabled());
    for (int from = OPEN_FROM_COMMAND_LINE; from <= OPEN_FROM_OTHER_START; from++)
        CHECK(strstr(ask("a.pla", (OpenFrom)from, 1), "turned off") && !g_opened[0]);
    ask("a.pla", OPEN_FROM_LIST, 0);
    CHECK(g_opened[0]);
    open_request_enable(1);
}

/* start_with = last */
static void test_resume(void)
{
    static const struct { const char *file, *why; } t[] = {
        { "a.pla", NULL }, { "gone.pla", "File not found" }, { "bad.pla", "Damaged" } };
    recents_init("");
    CHECK(!open_request_resume() && !open_request_poll(1));     /* an empty list */
    for (int i = 0; i < 3; i++) {
        recents_note(t[i].file);
        g_opened[0] = 0;
        host_osd_hide();
        CHECK(open_request_resume() == !t[i].why);
        CHECK(open_request_poll(1) == !!t[i].why);
        CHECKF(t[i].why ? !g_opened[0] && strstr(host_osd_text(), t[i].why) &&
                          strstr(host_osd_text(), t[i].file)
                        : !strcmp(g_opened, full(t[i].file)), "%s: %.150s", t[i].file,
               host_osd_text());
        CHECK(open_request_poll(1) == 0);
    }
    /* A reason that was not shown yet does not stick to the next file. */
    CHECK(!open_request_resume());
    ask("a.pla", OPEN_FROM_DROP, 0);
    CHECK(!strcmp(g_opened, full("a.pla")));
    recents_enable(0);
    CHECK(!open_request_resume() && !open_request_poll(1));
    recents_enable(1);
}

static void test_arguments(void)
{
    static const struct {
        const char *in[8];
        int rc;
        const char *path;       /* NULL = none */
        const char *left[8];
    } t[] = {
        { { "L", "--mute" }, 0, NULL, { "L", "--mute" } },
        { { "L", "--open", "x.pla", "--mute" }, 0, "x.pla", { "L", "--mute" } },
        { { "L", "--mute", "--open=sub/x y.pla" }, 0, "sub/x y.pla", { "L", "--mute" } },
        { { "L", "x.PLA" }, 0, "x.PLA", { "L" } },
        { { "L", "--open", "x.txt" }, 0, "x.txt", { "L" } },    /* refused later */
        { { "L", "--open", "a.pla", "--open", "b.pla" }, 0, "b.pla", { "L" } },
        /* Values of other options are left alone. */
        { { "L", "--data-dir", "my.pla", "--prefs", "p.pla" }, 0, NULL,
          { "L", "--data-dir", "my.pla", "--prefs", "p.pla" } },
        { { "L", "--game-dir", "--open", "x.pla" }, 0, "x.pla",
          { "L", "--game-dir", "--open" } },
        { { "L", "x.txt" }, 0, NULL, { "L", "x.txt" } },
        { { "L", "--open" }, -1, NULL, { "L" } },
        { { "L", "--open=" }, -1, NULL, { "L" } },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        char *argv[9] = { 0 }, path[HOST_PATH_MAX];
        int argc = 0;
        while (argc < 8 && t[i].in[argc]) { argv[argc] = (char *)t[i].in[argc]; argc++; }
        int rc = open_request_take_args(&argc, argv, path, sizeof path);
        CHECKF(rc == t[i].rc, "case %d: rc %d", (int)i, rc);
        CHECKF(!strcmp(path, t[i].path ? full(t[i].path) : ""), "case %d: '%.150s'", (int)i,
               path);
        for (int k = 0; k <= argc; k++)
            CHECKF(argv[k] == t[i].left[k] || (argv[k] && t[i].left[k] &&
                   !strcmp(argv[k], t[i].left[k])), "case %d: argument %d", (int)i, k);
    }
}

/* ---- handing over -------------------------------------------------------- */

static void nap(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec t = { 0, ms * 1000000L };
    nanosleep(&t, NULL);
#endif
}

/* This program again, as the second Lovelock. */
static int start_sender(const char *self, const char *name, const char *path)
{
    char cmd[2 * HOST_PATH_MAX];
#ifdef _WIN32
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    snprintf(cmd, sizeof cmd, "\"%s\" --send %s \"%s\"", self, name, path);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
#else
    snprintf(cmd, sizeof cmd, "'%s' --send %s '%s' &", self, name, path);
    return system(cmd) == 0;
#endif
}

static int sender(const char *name, const char *path)
{
    int taken = open_handoff_send(name, path);
    write_text("sent.txt", taken ? "taken" : "refused");
    return 0;
}

static void test_handoff(const char *self)
{
    char name[48], path[HOST_PATH_MAX] = "", other[64];
    snprintf(name, sizeof name, "test-%ld", (long)getpid());
    open_handoff_default_name(other, sizeof other);
    CHECK(other[0] && strcmp(other, name));
    CHECK(!open_handoff_send(name, full("a.pla")));         /* nobody there */
    CHECK(!open_handoff_send("bad/name", full("a.pla")) && !open_handoff_send("", "x"));
    CHECK(!open_handoff_poll(1, path, sizeof path) && !open_handoff_listening());
    open_handoff_listen("bad/name");
    CHECK(!open_handoff_poll(1, path, sizeof path) && !open_handoff_listening());

    open_handoff_listen(name);
    for (int i = 0; i < 4; i++) {
        static const char *const want[] = { "taken", "refused", "taken", "refused" };
        const char *send = i == 3 ? "relative.pla" : full(i ? "b.pla" : "a.pla");
        char sent[HOST_PATH_MAX];
        int got = 0;
        snprintf(sent, sizeof sent, "%s", send);
        remove("sent.txt");
        CHECK(!open_handoff_poll(1, path, sizeof path));
        CHECK(open_handoff_listening());
        CHECK(start_sender(self, name, sent));
        for (int k = 0; k < 500 && !read_text("sent.txt")[0]; k++) {
            if (open_handoff_poll(i != 1, path, sizeof path)) {
                got++;
                CHECK(!strcmp(path, sent));
            }
            nap(10);
        }
        CHECKF(!strcmp(read_text("sent.txt"), want[i]), "case %d: %.20s", i,
               read_text("sent.txt"));
        CHECKF(got == !strcmp(want[i], "taken"), "case %d: %d requests", i, got);
        nap(60);
    }
    /* A sender that got no answer starts its own game, so its file is not opened. */
    remove("sent.txt");
    CHECK(start_sender(self, name, full("a.pla")));
    for (int k = 0; k < 600 && !read_text("sent.txt")[0]; k++) nap(10);
    CHECK(!strcmp(read_text("sent.txt"), "refused"));
    for (int k = 0; k < 5; k++) {
        CHECK(!open_handoff_poll(1, path, sizeof path));
        nap(60);
    }
    open_handoff_close();
    CHECK(!open_handoff_listening() && !open_handoff_send(name, full("a.pla")));
}

/* ---- the association ----------------------------------------------------- */

static struct { char key[100], name[40], value[600]; int used; } g_reg[40];
static char g_keys[40][100];
static int g_fail_at, g_sets, g_changes;

static int reg_find(const char *key, const char *name)
{
    for (int i = 0; i < 40; i++)
        if (g_reg[i].used && !strcmp(g_reg[i].key, key) && !strcmp(g_reg[i].name, name))
            return i;
    return -1;
}

static int reg_get(void *user, const char *key, const char *name, char *out, size_t n)
{
    int i = reg_find(key, name);
    (void)user;
    if (i >= 0) snprintf(out, n, "%s", g_reg[i].value);
    return i >= 0;
}

/* Creating a key creates its parents. */
static void reg_make_key(const char *key)
{
    char part[100];
    for (size_t n = 1; n <= strlen(key); n++) {
        if (key[n] && key[n] != '\\') continue;
        snprintf(part, sizeof part, "%.*s", (int)n, key);
        int at = -1;
        for (int i = 0; i < 40; i++) {
            if (!strcmp(g_keys[i], part)) { at = -2; break; }
            if (at < 0 && !g_keys[i][0]) at = i;
        }
        if (at >= 0) strcpy(g_keys[at], part);
    }
}

static int reg_set(void *user, const char *key, const char *name, const char *value)
{
    int i = reg_find(key, name);
    (void)user;
    if (++g_sets == g_fail_at) return 0;
    reg_make_key(key);
    for (int k = 0; i < 0 && k < 40; k++) if (!g_reg[k].used) i = k;
    if (i < 0) return 0;
    g_reg[i].used = 1;
    snprintf(g_reg[i].key, sizeof g_reg[i].key, "%s", key);
    snprintf(g_reg[i].name, sizeof g_reg[i].name, "%s", name);
    snprintf(g_reg[i].value, sizeof g_reg[i].value, "%s", value);
    return 1;
}

static void reg_remove_value(void *user, const char *key, const char *name)
{
    int i = reg_find(key, name);
    (void)user;
    if (i >= 0) g_reg[i].used = 0;
}

static void reg_remove_empty_key(void *user, const char *key)
{
    size_t n = strlen(key);
    (void)user;
    for (int i = 0; i < 40; i++) {
        if (g_reg[i].used && !strcmp(g_reg[i].key, key)) return;
        if (!strncmp(g_keys[i], key, n) && g_keys[i][n] == '\\') return;
    }
    for (int i = 0; i < 40; i++) if (!strcmp(g_keys[i], key)) g_keys[i][0] = 0;
}

static void reg_changed(void *user) { (void)user; g_changes++; }

static int reg_size(void)
{
    int n = 0;
    for (int i = 0; i < 40; i++) n += g_reg[i].used + (g_keys[i][0] != 0);
    return n;
}

static void reg_clear(void)
{
    memset(g_reg, 0, sizeof g_reg);
    memset(g_keys, 0, sizeof g_keys);
    g_fail_at = g_sets = 0;
}

static void test_registry(void)
{
    FileAssocRegistry r = { reg_get, reg_set, reg_remove_value, reg_remove_empty_key,
                            reg_changed, NULL };
    FileAssocCommand c = { "C:\\My Games\\Lovelock.exe", "C:\\p\\host.ini", "D:\\", "C:\\g" };
    FileAssocCommand moved = c, odd = c;
    char s[600];
    moved.exe = "E:\\Lovelock.exe";
    odd.game_dir = "C:\\50%off";
    CHECK(file_assoc_windows_command(&c, s, sizeof s));
    CHECKF(!strcmp(s, "\"C:\\My Games\\Lovelock.exe\" --prefs \"C:\\p\\host.ini\" "
                      "--data-dir \"D:\\\\\" --game-dir \"C:\\g\" --open \"%1\""), "%.200s", s);
    FileAssocCommand bare = { "C:\\L.exe", NULL, "", NULL };
    CHECK(file_assoc_windows_command(&bare, s, sizeof s) &&
          !strcmp(s, "\"C:\\L.exe\" --open \"%1\""));
    CHECK(!file_assoc_windows_command(&odd, s, sizeof s));
    CHECK(!file_assoc_windows_command(&c, s, 40));

    reg_clear();
    CHECK(file_assoc_registry_state(&r, &c) == FILE_ASSOC_OFF);
    CHECK(file_assoc_registry_set(&r, &c, 1) && g_changes == 1);
    CHECK(file_assoc_registry_state(&r, &c) == FILE_ASSOC_ON);
    CHECK(file_assoc_registry_state(&r, &moved) == FILE_ASSOC_OTHER);
    CHECK(reg_get(NULL, ".pla", "", s, sizeof s) && !strcmp(s, "Lovelock.Planet"));
    CHECK(reg_find(".pla\\OpenWithProgids", "Lovelock.Planet") >= 0);
    CHECK(file_assoc_registry_set(&r, &moved, 1) &&
          file_assoc_registry_state(&r, &moved) == FILE_ASSOC_ON);
    CHECK(file_assoc_registry_set(&r, &c, 0) && reg_size() == 0);     /* nothing left */
    CHECK(file_assoc_registry_set(&r, &c, 0) && reg_size() == 0);

    /* Another program's claim, before or after, survives. */
    reg_set(NULL, ".pla", "", "Other.App");
    reg_set(NULL, ".pla\\OpenWithProgids", "Other.App", "");
    int before = reg_size();
    CHECK(file_assoc_registry_set(&r, &c, 1));
    CHECK(reg_get(NULL, ".pla", "", s, sizeof s) && !strcmp(s, "Other.App"));
    CHECK(file_assoc_registry_set(&r, &c, 0) && reg_size() == before);
    reg_clear();
    CHECK(file_assoc_registry_set(&r, &c, 1));
    reg_set(NULL, ".pla", "", "Other.App");
    CHECK(file_assoc_registry_set(&r, &c, 0));
    CHECK(reg_get(NULL, ".pla", "", s, sizeof s) && !strcmp(s, "Other.App") &&
          reg_size() == 2);

    for (int i = 1; i <= 5; i++) {              /* refused half-way: all or nothing */
        reg_clear();
        g_fail_at = i;
        CHECKF(!file_assoc_registry_set(&r, &c, 1) && reg_size() == 0, "failure %d", i);
    }
    reg_clear();
    CHECK(!file_assoc_registry_set(&r, &odd, 1) && reg_size() == 0);
}

static int g_updates;
static void updated(const char *tool, const char *dir)
{
    CHECK(strstr(tool, "database") && strstr(dir, "share"));
    g_updates++;
}

static void test_xdg(void)
{
    FileAssocCommand c = { "/opt/My \"L\"/Love$lock", "/h/100%/host.ini", "/h/a\\b", NULL };
    FileAssocCommand moved = { "/usr/bin/lovelock", NULL, NULL, NULL };
    char s[600];
    CHECK(file_assoc_xdg_exec(&c, s, sizeof s));
    CHECKF(!strcmp(s, "\"/opt/My \\\\\"L\\\\\"/Love\\\\$lock\" --prefs \"/h/100%%/host.ini\" "
                      "--data-dir \"/h/a\\\\\\\\b\" --open %f"), "%.200s", s);
    FileAssocCommand lines = { "/a\nb", NULL, NULL, NULL };
    CHECK(!file_assoc_xdg_exec(&lines, s, sizeof s));

    static const char desktop[] = "share/applications/lovelock-planet.desktop",
                      mime[] = "share/mime/packages/lovelock-planet.xml";
    CHECK(file_assoc_xdg_state("share", &c) == FILE_ASSOC_OFF);
    CHECK(file_assoc_xdg_set("share", &c, 1, updated) && g_updates == 2);
    CHECK(file_assoc_xdg_state("share", &c) == FILE_ASSOC_ON);
    CHECK(file_assoc_xdg_state("share", &moved) == FILE_ASSOC_OTHER);
    CHECK(strstr(read_text(desktop), "MimeType=application/x-simearth-planet;\n") &&
          strstr(read_text(desktop), "\nExec=\"/opt/"));
    CHECK(strstr(read_text(mime), "<glob pattern=\"*.pla\"/>"));
    write_text("share/applications/other.desktop", "x");
    CHECK(file_assoc_xdg_set("share", &c, 0, updated));
    CHECK(host_path_kind(desktop) == HOST_PATH_ABSENT &&
          host_path_kind(mime) == HOST_PATH_ABSENT &&
          host_path_kind("share/applications/other.desktop") == HOST_PATH_FILE);
    CHECK(file_assoc_xdg_set("share", &c, 0, NULL));        /* nothing to undo */
    write_text("blocked", "a file where the folder should be");
    CHECK(!file_assoc_xdg_set("blocked", &c, 1, NULL));
    host_remove("share/applications/other.desktop");
}

/* ---- the page ------------------------------------------------------------ */

static FileAssocState g_assoc = FILE_ASSOC_OFF;
static int g_assoc_fails;
static char g_shown[HOST_PATH_MAX];

static FileAssocState fake_state(void *user) { (void)user; return g_assoc; }
static int fake_set(void *user, int on, char *err, size_t n)
{
    (void)user;
    snprintf(err, n, "refused by test");
    if (g_assoc_fails) return -1;
    g_assoc = on ? FILE_ASSOC_ON : FILE_ASSOC_OFF;
    return 0;
}

static int reveal(const char *path, char *err, size_t n)
{
    snprintf(g_shown, sizeof g_shown, "%s", path);
    snprintf(err, n, "no file manager");
    return strstr(path, "gone") ? -1 : 0;
}

static void key(HostUiKey k) { host_pages_key(&g_pages, k, 0); }

static void click(int area)
{
    HwRect r;
    CHECKF(recents_page_button_rect(area, &r), "button %d", area);
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 3, r.y + 3, 0, 0);
    host_pages_mouse(&g_pages, HW_MOUSE_UP, r.x + 3, r.y + 3, 0, 0);
}

static void test_page(void)
{
    FileAssocProvider p = { fake_state, fake_set, NULL };
    HwRect r;
    recents_init("");
    CHECK(recents_page_init(&g_pages, reveal) == 0);
    host_pages_open(&g_pages, HOST_PAGE_RECENTS);
    layout_check(&g_pages, "recent planets, none");
    CHECK(!recents_page_button_rect(RECENTS_ASSOC, &r));    /* not available here */
    SPEAKS(&g_pages, HOST_PAGE_RECENTS, "Recent planets|save or load|Enter open");
    key(HOST_UI_KEY_ENTER);                                 /* an empty list */
    key(HOST_UI_KEY_DELETE);
    CHECK(open_request_poll(1) == 0 && !recents_page_message()[0]);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!host_pages_modal_open(&g_pages));

    recents_note("gone.pla");
    recents_note("bad.pla");
    recents_note("a.pla");
    file_assoc_use(&p);
    host_pages_open(&g_pages, HOST_PAGE_RECENTS);
    for (int i = 0; i < 5; i++) recents_page_poll();
    for (int i = 0; i < RECENTS_AREAS; i++) {
        layout_check(&g_pages, "recent planets");
        key(HOST_UI_KEY_TAB);
    }
    g_opened[0] = 0;
    key(HOST_UI_KEY_ENTER);
    CHECK(open_request_poll(1) == 0 && !strcmp(g_opened, full("a.pla")));
    g_opened[0] = 0;
    for (int i = 1; i < 3; i++) {
        key(HOST_UI_KEY_DOWN);
        CHECK(recents_page_selected() == i && !recents_page_message()[0]);
        key(HOST_UI_KEY_ENTER);
        CHECKF(strstr(recents_page_message(), i == 1 ? "Damaged" : "not found"), "%s",
               recents_page_message());
        layout_check(&g_pages, "recent planets, message");
        CHECK(open_request_poll(1) == 0 && !g_opened[0]);
        CHECK(host_pages_is_open(&g_pages, HOST_PAGE_RECENTS));
    }
    click(RECENTS_FOLDER);
    CHECK(!strcmp(g_shown, full("gone.pla")) &&
          !strcmp(recents_page_message(), "no file manager"));
    click(RECENTS_REMOVE);
    CHECK(recents_count() == 2 && recents_page_selected() == 1);
    CHECK(recents_page_row_rect(0, &r) && !recents_page_row_rect(2, &r));
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 3, r.y + 3, 0, 0);
    CHECK(recents_page_selected() == 0);
    click(RECENTS_OPEN);
    CHECK(open_request_poll(1) == 0 && !strcmp(g_opened, full("a.pla")));

    g_assoc_fails = 1;
    click(RECENTS_ASSOC);
    CHECK(g_assoc == FILE_ASSOC_OFF && !strcmp(recents_page_message(), "refused by test"));
    g_assoc_fails = 0;
    click(RECENTS_ASSOC);
    CHECK(g_assoc == FILE_ASSOC_ON && strstr(recents_page_message(), "undo"));
    layout_check(&g_pages, "recent planets, desktop");
    click(RECENTS_ASSOC);
    CHECK(g_assoc == FILE_ASSOC_OFF);

    /* Everything fits at every size. */
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 2560, 1440 } };
    HwSurface s = { NULL, 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
        host_pages_set_client(&g_pages, size[i][0], size[i][1]);
        CHECK(host_pages_render(&g_pages, &s) == 1 && recents_page_row_rect(0, &r));
        for (int b = RECENTS_OPEN; b < RECENTS_AREAS; b++)
            CHECKF(recents_page_button_rect(b, &r) && r.x >= 0 && r.y >= 0 &&
                   r.x + r.w <= size[i][0] && r.y + r.h <= size[i][1],
                   "button %d at %dx%d", b, size[i][0], size[i][1]);
    }
    hw_surface_free(&s);
    click(RECENTS_CLEAR);
    CHECK(recents_count() == 0 && host_path_kind("a.pla") == HOST_PATH_FILE);
    layout_check(&g_pages, "recent planets, cleared");
    key(HOST_UI_KEY_TAB);                       /* skips what has no use now */
    click(RECENTS_CLOSE);
    CHECK(!host_pages_modal_open(&g_pages));
    file_assoc_use(NULL);
}

int main(int argc, char **argv)
{
    static const char *const files[] = { LIST, "a.pla", "bad.pla", "notes.txt", "blocked",
                                         "game/g.pla", "sent.txt" };
    if (argc == 4 && !strcmp(argv[1], "--send")) return sender(argv[2], argv[3]);
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, 640, 350);
    CHECK(host_osd_init(&g_pages) == 0);
    test_recents();
    test_requests();
    test_resume();
    test_arguments();
    test_handoff(argv[0]);
    test_registry();
    test_xdg();
    test_page();
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) host_remove(files[i]);
    return ht_finish("open_files_test");
}
