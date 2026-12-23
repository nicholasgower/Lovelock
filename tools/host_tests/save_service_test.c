/*
 * save_service_test.c - host-started saves and loads, the unsaved-progress
 * check, the question and the quick slots, against a stand-in for the game's
 * save writer, load reader and main loop.  Autosaves too.
 *
 * host-test-sources: src/recomp/host/autosave.c src/recomp/host/save_archive.c
 * host-test-sources: src/recomp/host/save_service.c src/recomp/host/save_ui.c
 * host-test-sources: src/recomp/host/save_txn.c src/recomp/host/pla_file.c
 * host-test-sources: src/recomp/host/save_backup.c src/recomp/host/save_sync.c
 * host-test-sources: src/recomp/host/guest_command.c
 * host-test-sources: src/recomp/host/guest_state.c
 * host-test-sources: src/recomp/host/save_paths.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/export_file.c
 * host-test-sources: src/recomp/host/host_osd.c
 * host-test-sources: src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_error.c
 * host-test-sources: src/recomp/host/host_speech.c
 */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700       /* putenv */
#endif
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/file_dialog.h"
#include "recomp/runtime16.h"
#include "recomp/host/autosave.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/host_error.h"
#include "recomp/host/host_osd.h"
#include "recomp/host/host_path.h"
#include "recomp/host/pla_file.h"
#include "recomp/host/save_archive.h"
#include "recomp/host/save_paths.h"
#include "recomp/host/save_service.h"
#include "recomp/host/save_ui.h"
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#define rmdir _rmdir
#define chmod _chmod
#define putenv _putenv
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define DG(off) (0x51690u + (off))
#define NAME    (0x4B2D0u + 0x5D84u)

/* The chunks of a small but valid save: file order, guest address, size.  The
 * first ones after the header are the world. */
static const struct { uint32_t a; uint16_t count, size; } g_chunk[] = {
    { DG(0x6B5C), 128, 1 }, { 0x20000, 19514, 2 }, { DG(0x0ABE), 1, 2 },
    { DG(0x0AC0), 1, 2 }, { 0x30000, 660, 1 }, { DG(0x0CFC), 1, 4 },
    { 0x31000, 1163, 1 },
};
enum { CHUNKS = sizeof g_chunk / sizeof g_chunk[0] };

static CPU g_cpu;
static HostPages g_pages;
static unsigned long g_now;
static struct {
    int busy;                   /* a dialog is open */
    int prompts, natives;       /* messages shown, file calls that hit DOS */
    int short_read;             /* the loader gives up after this many chunks */
    int calls;
    int nested_request;         /* what a request inside the call returned */
    int refuse;                 /* the copy-protection question is not answered */
} guest;

static const char *g_game_dir = "";

const char *sim_runtime_game_dir(void) { return g_game_dir; }
/* The names that the host's file dialog hands to the game. */
int file_dialog_lookup_mapping(const char *dos, int *kind, char *out, size_t n)
{
    (void)kind;
    if (strcmp(dos, "LVLKS001.PLA")) return 0;
    snprintf(out, n, "%s", "own.pla");
    return 1;
}
int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }
void recomp_run_tail(CPU *cpu) { (void)cpu; }
unsigned long host_ms(void) { return g_now; }

static uint16_t get16(uint32_t a)
{
    return (uint16_t)(g_cpu.mem[a] | g_cpu.mem[a + 1] << 8);
}

static void put16(uint32_t a, unsigned v)
{
    g_cpu.mem[a] = (uint8_t)v;
    g_cpu.mem[a + 1] = (uint8_t)(v >> 8);
}

/* Enter a guest function from segment cs.  Returns 1 if it was answered. */
static int enter(uint16_t cs, const char *fn, int argc, const uint16_t *argv)
{
    uint16_t sp = g_cpu.sp;
    for (int i = argc; i-- > 0; ) push16(&g_cpu, argv[i]);
    push16(&g_cpu, cs);
    push16(&g_cpu, 0xFFFF);
    int skipped = save_service_guest_enter(&g_cpu, fn);
    CHECKF(g_cpu.sp == (uint16_t)(sp - 2 * argc - (skipped ? 0 : 4)), "%s sp", fn);
    g_cpu.sp = sp;
    return skipped;
}

/* From the save and load code.  Unanswered prompts and files count. */
static uint16_t sys(const char *fn, uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
    uint16_t v[4] = { a, b, c, d };
    if (enter(0x2E55, fn, 4, v)) return g_cpu.ax;
    if (!strncmp(fn, "fn_1A", 5) || !strcmp(fn, "ovl24_2E937")) guest.prompts++;
    else guest.natives++;
    if (strcmp(fn, "fn_254DA")) return 1;
    return c == 0x8002 ? 0xFFFF : 5;    /* the file is new */
}

static uint16_t table(int i, int word) { return get16(DG(0x6BDCu + 8u * i + 2u * word)); }

static uint16_t native_save(void)
{
    enum { BUF = 0x9000, SS = 0x6000 };
    if (!sys("ovl24_2E937", BUF, SS, 1, 0)) return 0;
    memcpy(g_cpu.mem + NAME, g_cpu.mem + 0x69000, 100);
    uint16_t fd = sys("fn_254DA", BUF, SS, 0x8002, 0);
    if ((int16_t)fd > 0) {
        if (sys("fn_1AB70", BUF, SS, 0, 0)) return 0;
    } else {
        fd = sys("fn_254DA", BUF, SS, 0x8302, 0x180);
        if ((int16_t)fd <= 0) {
            sys("fn_1A80D", BUF, SS, 0, 0);
            return 0;
        }
    }
    for (int i = 0; table(i, 2); i++)
        if (sys("fn_2578A", fd, table(i, 0), table(i, 1),
                (uint16_t)(table(i, 2) * table(i, 3))) == 0xFFFF) {
            sys("fn_1A80D", BUF, SS, 0, 0);
            sys("fn_25426", fd, 0, 0, 0);
            sys("fn_26666", BUF, SS, 0, 0);
            return 0;
        }
    g_cpu.mem[DG(0x138E)] = 0;
    strcpy((char *)g_cpu.mem + 0x69100, "X.PLA\nSaved correctly");
    sys("fn_1A821", 0x9100, SS, 0, 0);
    sys("fn_25426", fd, 0, 0, 0);
    return 1;
}

static uint16_t native_load(void)
{
    enum { BUF = 0x9000, SS = 0x6000 };
    if (!sys("fn_1676C", 0, 0, 0, 0) || guest.refuse) return 0;
    if (g_cpu.mem[DG(0x138E)] && sys("fn_1AB70", 0x6B10, 0x5169, 1, 0) != 1) return 0;
    if (!sys("ovl24_2E937", BUF, SS, 0, 0)) return 0;
    memcpy(g_cpu.mem + NAME, g_cpu.mem + 0x69000, 100);
    uint16_t fd = sys("fn_254DA", BUF, SS, 0x8000, 0);
    if ((int16_t)fd <= 0) return 0;
    put16(DG(0x0ABE), 0);
    for (int i = 0; table(i, 2); i++) {
        uint16_t n = (uint16_t)(table(i, 2) * table(i, 3));
        if (i == guest.short_read - 1 ||
            sys("fn_2568C", fd, table(i, 0), table(i, 1), n) != n) {
            sys("fn_1A80D", 0x6B3C, 0x5169, 0, 0);
            return 0;
        }
    }
    sys("fn_25426", fd, 0, 0, 0);
    g_cpu.mem[0x3AFF6]++;       /* the date's tenths move, outside the world */
    return 1;
}

int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{
    SaveRequest again = { SAVE_OP_SAVE, 0, "again.pla", 0 };
    if (seg == 0x29D9)          /* every argument is 0: ask for a name */
        CHECK(mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4)) == 0);
    guest.calls++;
    CHECK(get16(DG(0x10D4)) == 1 && g_cpu.mem[DG(0x1396)] != 0);
    guest.nested_request = save_service_request(&again) != 0;
    if (seg == 0x29D9 && off == 0x0E32) cpu->ax = native_save();
    else if (seg == 0x29D9 && off == 0x0E3C) cpu->ax = native_load();
    else CHECK(seg == 0x0862 && off == 0x0E93);
    cpu->sp = (uint16_t)(cpu->sp + 4);
    return 1;
}

static int port_call(CPU *cpu, GuestCmdCall fn, void *user)
{
    CPU saved = *cpu;
    int rc = fn(user, cpu);
    CHECK(cpu->sp == saved.sp);
    *cpu = saved;
    return rc;
}

static unsigned g_menu_command;     /* last one posted, plus 1 */

static uint8_t port_post(struct CPU *cpu, unsigned command)
{
    (void)cpu;
    g_menu_command = command + 1;
    return (uint8_t)command;
}

/* One pass of the main loop and of the UI poll. */
static void pass(void)
{
    g_now += 100;
    guest_command_expire(g_now);
    host_osd_poll(g_now);
    save_ui_poll(g_now);
    autosave_poll(&g_cpu, g_now);
    if (guest.busy) return;
    enter(0x0D85, "fn_04CA4", 0, NULL);
    GuestCmdPort port = { &g_cpu, get16(DG(0x0ABE)) != 0, 1, port_post, port_call };
    guest_command_pump(&port, g_now);
}

static void step(void) { put16(DG(0x0AC0), get16(DG(0x0AC0)) + 1u); }

static SaveOutcome go(SaveOp op, const char *path, unsigned flags)
{
    SaveRequest r = { op, flags, path, 500 };
    SaveOutcome o;
    memset(&o, 0, sizeof o);
    o.result = (SaveResult)99;
    guest.prompts = guest.natives = guest.calls = 0;
    SaveTicket t = save_service_request(&r);
    CHECK(t != 0 && save_service_busy());
    CHECK(save_service_poll(t, &o) == SAVE_STATE_PENDING);
    for (int i = 0; i < 9 && save_service_busy(); i++) pass();
    CHECK(save_service_poll(t, &o) == SAVE_STATE_DONE);
    CHECK(guest.prompts == 0 && guest.natives == 0 && !guest.nested_request);
    CHECK(get16(DG(0x10D4)) == 0 && g_cpu.mem[DG(0x1396)] == 0);
    return o;
}

static int backups(void);

static void set_name(const char *s) { strcpy((char *)g_cpu.mem + NAME, s); }
static int name_is(const char *s) { return !strcmp((char *)g_cpu.mem + NAME, s); }

static void setup(void)
{
    static uint8_t mem[MEM_SIZE];
    memset(&guest, 0, sizeof guest);
    memset(&g_cpu, 0, sizeof g_cpu);
    memset(mem, 0, sizeof mem);
    g_cpu.mem = mem;
    g_cpu.ss = 0x6000;
    g_cpu.sp = 0x8000;
    g_cpu.ds = 0x5169;
    for (uint32_t i = 0; i < CHUNKS; i++) {
        uint32_t e = DG(0x6BDCu + 8 * i);
        put16(e, g_chunk[i].a & 15);
        put16(e + 2, g_chunk[i].a >> 4);
        put16(e + 4, g_chunk[i].count);
        put16(e + 6, g_chunk[i].size);
    }
    memcpy(mem + DG(0x6B5C) + 2, "Testworld", 10);
    memcpy(mem + DG(0x6B5C) + 0x41, "CITYMCRP", 8);
    for (uint32_t i = 0; i < 39028; i++) mem[0x20000 + i] = (uint8_t)(i * 7);
    memset(mem + 0x30000, 0, 0x2000);
    put16(0x30000 + 39810 - 39160, 4);
    put16(DG(0x0ABE), 1);
    put16(DG(0x0AC0), 40);
    put16(DG(0x0CFC), 97);
    put16(DG(0xC472), 0x5169);
    strcpy((char *)mem + DG(0x6F54), "%s\nSaved correctly");
    guest_command_reset();
    save_service_reset();
}

static long file_size(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

/* Copy a file, cut it or change one byte. */
static void damage(const char *from, const char *to, size_t size, long at, int v)
{
    static uint8_t b[PLA_FILE_SIZE];
    FILE *f = fopen(from, "rb");
    size_t n = f ? fread(b, 1, sizeof b, f) : 0;
    if (f) fclose(f);
    CHECK(n == sizeof b);
    if (at >= 0) b[at] = (uint8_t)v;
    f = fopen(to, "wb");
    if (f) { fwrite(b, 1, size, f); fclose(f); }
}

static int g_backups;
static int count_backup(void *user, const char *name)
{
    char path[300];
    snprintf(path, sizeof path, "work/backups/%s", name);
    if (user) remove(path);
    g_backups++;
    return 0;
}

static int backups(void)
{
    g_backups = 0;
    (void)host_list_dir("work/backups", count_backup, NULL);
    return g_backups;
}

static int mkdir_p(const char *dir)
{
    char err[300];
    return save_dir_prepare(dir, "", err, sizeof err);
}

static void test_save(void)
{
    setup();
    set_name("C:\\MINE.PLA");
    g_cpu.mem[DG(0x138E)] = 1;
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_OK);
    CHECK(file_size("a.pla") == PLA_FILE_SIZE && backups() == 0);
    CHECK(pla_file_check("a.pla", NULL) == 0);
    CHECK(name_is("C:\\MINE.PLA") && !g_cpu.mem[DG(0x138E)]);
    CHECK(!save_service_unsaved(&g_cpu) && !save_service_autosave_due(&g_cpu));
    SaveOutcome out = go(SAVE_OP_SAVE, "a.pla", 0);
    CHECK(out.result == SAVE_OK && backups() == 1 && out.time_utc > 1600000000);
    CHECK(file_size(out.backup.path) == PLA_FILE_SIZE &&
          out.backup.size == PLA_FILE_SIZE && strstr(out.backup.origin, "a.pla"));
    CHECK(!strcmp(out.planet, "Testworld"));
    CHECK(go(SAVE_OP_SAVE, "a.pla", SAVE_NO_BACKUP).result == SAVE_OK &&
          backups() == 1);

    /* An autosave leaves everything of the player's alone. */
    step();
    g_cpu.mem[DG(0x138E)] = 1;
    CHECK(save_service_autosave_due(&g_cpu));
    CHECK(go(SAVE_OP_SAVE, "auto.pla", SAVE_KEEP_UNSAVED).result == SAVE_OK);
    CHECK(name_is("C:\\MINE.PLA") && g_cpu.mem[DG(0x138E)] == 1);
    CHECK(save_service_unsaved(&g_cpu) && !save_service_autosave_due(&g_cpu));
    g_cpu.mem[DG(0x138E)] = 0;
    CHECK(save_service_unsaved(&g_cpu));    /* time has passed all the same */

    /* Failures keep the old file, the name and the flag. */
    g_cpu.mem[DG(0x138E)] = 1;
    static char on[] = "SIMEARTH_SAVE_FAULT=short:20000",
                off[] = "SIMEARTH_SAVE_FAULT=";
    putenv(on);
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_FAIL_WRITE);
    CHECK(go(SAVE_OP_SAVE, "auto.pla", SAVE_KEEP_UNSAVED).result ==
          SAVE_FAIL_WRITE);
    putenv(off);
    CHECK(pla_file_check("a.pla", NULL) == 0);
    CHECK(go(SAVE_OP_SAVE, "nowhere/a.pla", 0).result == SAVE_FAIL_NO_FOLDER);
    CHECK(host_error_total() == 0);         /* the caller tells the player */
    static char no_copy[] = "SIMEARTH_SAVE_FAULT=backup",
                no_backups[] = "SIMEARTH_SAVE_BACKUPS=0",
                with_backups[] = "SIMEARTH_SAVE_BACKUPS=";
    putenv(no_copy);
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_FAIL_BACKUP);
    CHECK(pla_file_check("a.pla", NULL) == 0 && backups() == 1);
    putenv(no_backups);
    CHECK(go(SAVE_OP_SAVE, "auto.pla", SAVE_KEEP_UNSAVED).result == SAVE_OK);
    putenv(with_backups);
    putenv(off);
    CHECK(mkdir_p("game") && (g_game_dir = "game") != NULL);
    CHECK(go(SAVE_OP_SAVE, "game/a.pla", 0).result == SAVE_FAIL_REFUSED);
    CHECK(file_size("game/a.pla") < 0);
    g_game_dir = "";
    rmdir("game");
    chmod("a.pla", 0400);
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_FAIL_NOT_WRITABLE);
    chmod("a.pla", 0600);
#ifdef _WIN32
    for (int share = 0; share < 2; share++) {   /* not even readable; not replaceable */
        HANDLE held = CreateFileA("a.pla", GENERIC_READ,
                                  share ? FILE_SHARE_READ | FILE_SHARE_WRITE : 0,
                                  NULL, OPEN_EXISTING, 0, NULL);
        CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_FAIL_BUSY);
        if (!share) CHECK(go(SAVE_OP_LOAD, "a.pla", SAVE_DISCARD_UNSAVED).result ==
                          SAVE_FAIL_BUSY);
        CloseHandle(held);
    }
#endif
    CHECK(name_is("C:\\MINE.PLA") && g_cpu.mem[DG(0x138E)] == 1);
    CHECK(save_service_unsaved(&g_cpu));

    put16(DG(0x0ABE), 0);
    CHECK(go(SAVE_OP_SAVE, "none.pla", 0).result == SAVE_FAIL_NO_PLANET);
    CHECK(guest.calls == 0 && file_size("none.pla") < 0);
}

static void test_load(void)
{
    static uint8_t want[39028];
    setup();
    set_name("C:\\MINE.PLA");
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_OK);
    memcpy(want, g_cpu.mem + 0x20000, sizeof want);

    /* Nothing changed: no need to ask. */
    CHECK(go(SAVE_OP_LOAD, "a.pla", 0).result == SAVE_OK);
    CHECK(guest.calls == 2 && name_is("") && !save_service_unsaved(&g_cpu));
    CHECK(!save_service_unsaved(&g_cpu) && !save_service_autosave_due(&g_cpu));

    /* Time, an edit, or the game's own flag. */
    set_name("C:\\MINE.PLA");
    step();
    CHECK(go(SAVE_OP_LOAD, "a.pla", 0).result == SAVE_FAIL_UNSAVED);
    CHECK(guest.calls == 0 && get16(DG(0x0AC0)) == 41 && name_is("C:\\MINE.PLA"));
    put16(DG(0x0AC0), 40);
    CHECK(!save_service_unsaved(&g_cpu));
    g_cpu.mem[0x20123] ^= 1;
    CHECK(save_service_unsaved(&g_cpu));
    g_cpu.mem[0x20123] ^= 1;
    g_cpu.mem[DG(0x138E)] = 1;
    CHECK(go(SAVE_OP_LOAD, "a.pla", 0).result == SAVE_FAIL_UNSAVED);
    memset(g_cpu.mem + 0x20000, 0, 5000);
    step();
    CHECK(go(SAVE_OP_LOAD, "a.pla", SAVE_DISCARD_UNSAVED).result == SAVE_OK);
    CHECK(!memcmp(want, g_cpu.mem + 0x20000, sizeof want));
    CHECK(get16(DG(0x0AC0)) == 40 && !g_cpu.mem[DG(0x138E)]);
    CHECK(!save_service_unsaved(&g_cpu) && name_is(""));

    /* A bad file never reaches the game, asked or not. */
    static const struct { size_t size; long at; int v; SaveResult r; unsigned e; }
        bad[] = {
        { 30000, -1, 0, SAVE_FAIL_BAD_FILE, PLA_ERR_SIZE },
        { 0, -1, 0, SAVE_FAIL_BAD_FILE, PLA_ERR_SIZE },
        { PLA_FILE_SIZE, 39156, 99, SAVE_FAIL_BAD_FILE, PLA_ERR_TIMESCALE },
        { PLA_FILE_SIZE, 39156, 0, SAVE_FAIL_BAD_FILE, PLA_ERR_TIMESCALE },
    };
    step();
    for (int i = 0; i < 4; i++) {
        damage("a.pla", "bad.pla", bad[i].size, bad[i].at, bad[i].v);
        SaveOutcome o = go(SAVE_OP_LOAD, "bad.pla", SAVE_DISCARD_UNSAVED);
        CHECKF(o.result == bad[i].r && (o.file_errors & bad[i].e) &&
               !o.planet_lost && guest.calls == 0 && get16(DG(0x0ABE)) == 1,
               "bad file %d: result %d errors %u", i, o.result, o.file_errors);
    }
    CHECK(go(SAVE_OP_LOAD, "missing.pla", 0).result == SAVE_FAIL_NOT_FOUND);

    /* Bytes after the end do no harm, as in the game's own Load. */
    damage("a.pla", "bad.pla", PLA_FILE_SIZE, -1, 0);
    FILE *f = fopen("bad.pla", "ab");
    CHECK(f && fputs("padding", f) >= 0 && fclose(f) == 0);
    CHECK(go(SAVE_OP_LOAD, "bad.pla", SAVE_DISCARD_UNSAVED).result == SAVE_OK);

    /* A sync program's second version, and a file that is only online. */
    host_error_clear();
    CHECK(rename("bad.pla", "a (conflicted copy 2024-03-01 093612).pla") == 0);
    CHECK(go(SAVE_OP_LOAD, "a.pla", SAVE_DISCARD_UNSAVED).result == SAVE_OK);
    CHECK(host_error_count() == 1 && host_error_get(0)->code == HOST_ERR_SYNC_COPY);
    remove("a (conflicted copy 2024-03-01 093612).pla");
    host_error_clear();
    static char online[] = "SIMEARTH_SAVE_FAULT=read-online", none[] = "SIMEARTH_SAVE_FAULT=";
    putenv(online);
    SaveOutcome unread = go(SAVE_OP_LOAD, "a.pla", SAVE_DISCARD_UNSAVED);
    putenv(none);
    CHECK(unread.result == SAVE_FAIL_READ && !unread.planet_lost && guest.calls == 0);
    CHECK(strstr(save_outcome_text(&unread), "online only"));

    /* If the game itself gives up half-way, the planet is not left running. */
    guest.short_read = 5;
    SaveOutcome o = go(SAVE_OP_LOAD, "a.pla", SAVE_DISCARD_UNSAVED);
    guest.short_read = 0;
    CHECK(o.result == SAVE_FAIL_READ && o.planet_lost && get16(DG(0x0ABE)) == 0);
    CHECK(!save_service_unsaved(&g_cpu) && name_is(""));

    /* From the title screen: no planet, question not answered. */
    CHECK(go(SAVE_OP_LOAD, "a.pla", 0).result == SAVE_OK);
    CHECK(get16(DG(0x0ABE)) == 1 && !g_cpu.mem[DG(0x7C0C)]);
}

static void test_queue(void)
{
    SaveOutcome o;
    SaveRequest r = { SAVE_OP_SAVE, 0, "q.pla", 300 };
    setup();
    guest.busy = 1;
    SaveTicket t = save_service_request(&r);
    CHECK(t && !save_service_request(&r));
    for (int i = 0; i < 9; i++) pass();
    CHECK(save_service_poll(t, &o) == SAVE_STATE_DONE &&
          o.result == SAVE_FAIL_TIMED_OUT);
    t = save_service_request(&r);
    CHECK(t && save_service_cancel(t) == 0 && save_service_cancel(t) == -1);
    CHECK(save_service_poll(t, &o) == SAVE_STATE_DONE &&
          o.result == SAVE_FAIL_CANCELLED);
    /* The player's request replaces a waiting autosave, not the reverse. */
    SaveRequest autosave = { SAVE_OP_SAVE, SAVE_KEEP_UNSAVED, "auto.pla", 0 };
    SaveTicket a = save_service_request(&autosave);
    CHECK(a && !save_service_request(&autosave));
    t = save_service_request(&r);
    CHECK(t && save_service_poll(a, &o) == SAVE_STATE_DONE &&
          o.result == SAVE_FAIL_CANCELLED);
    CHECK(!save_service_request(&autosave) && save_service_cancel(t) == 0);
    guest.busy = 0;
    pass();
    CHECK(file_size("q.pla") < 0 && guest.calls == 0);
    r.path = "";
    CHECK(!save_service_request(&r) && !save_service_request(NULL));
    CHECK(save_service_poll(0, &o) == SAVE_STATE_UNKNOWN);
    CHECK(save_service_poll(12345, &o) == SAVE_STATE_UNKNOWN);
    r.path = "q.pla";
    t = save_service_request(&r);
    guest_command_close();
    CHECK(save_service_poll(t, &o) == SAVE_STATE_DONE &&
          o.result == SAVE_FAIL_CANCELLED && !save_service_request(&r));
}

/* A save asked for one planet never writes another. */
static void test_other_planet(void)
{
    static const struct { uint16_t cs; const char *fn; SaveResult want; } ev[] = {
        { 0x0BA9, "fn_03D4C", SAVE_FAIL_OTHER_PLANET },     /* New Planet */
        { 0x2E55, "fn_03D4C", SAVE_FAIL_OTHER_PLANET },     /* Random World */
        { 0x048D, "fn_094B3", SAVE_FAIL_OTHER_PLANET },     /* loaded */
        { 0x2E55, "fn_094B3", SAVE_FAIL_OTHER_PLANET },     /* load failed */
        { 0, NULL, SAVE_FAIL_OTHER_PLANET },                /* the queue saw it */
        { 0x048D, "fn_03D4C", SAVE_OK },                    /* only a new age */
    };
    uint16_t v[4] = { 0, 0, 0, 0 };
    SaveRequest r = { SAVE_OP_SAVE, 0, "a.pla", 0 };
    SaveOutcome o;
    memset(&o, 0, sizeof o);
    setup();
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_OK);
    for (int i = 0; i < 6; i++) {
        PlaMeta m;
        SaveTicket t = save_service_request(&r);
        CHECK(t != 0);
        memcpy(g_cpu.mem + DG(0x6B5C) + 2, "Otherworld", 11);
        if (ev[i].fn) enter(ev[i].cs, ev[i].fn, 4, v);
        else guest_command_planet_changed();
        pass();
        CHECKF(save_service_poll(t, &o) == SAVE_STATE_DONE && o.result == ev[i].want,
               "event %d: result %d", i, o.result);
        CHECK(pla_file_check("a.pla", &m) == 0 &&
              !strcmp(m.name, o.result == SAVE_OK ? "Otherworld" : "Testworld"));
    }
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_OK);  /* asked anew */
}

/* What the player does in the game itself. */
static void test_player(void)
{
    uint16_t v[4] = { 0, 0, 0, 0 };
    setup();
    CHECK(save_service_unsaved(&g_cpu));    /* a planet from nowhere */
    CHECK(!enter(0x0BA9, "fn_03D4C", 4, v));
    CHECK(save_service_unsaved(&g_cpu));
    pass();                                 /* New Planet has finished */
    CHECK(!save_service_unsaved(&g_cpu) && save_service_autosave_due(&g_cpu));
    step();
    CHECK(save_service_unsaved(&g_cpu));
    CHECK(!enter(0x2E55, "fn_03D4C", 4, v));    /* Random World and others */
    pass();
    CHECK(!save_service_unsaved(&g_cpu));
    step();
    CHECK(save_service_unsaved(&g_cpu));
    CHECK(!enter(0x048D, "fn_03D4C", 4, v));    /* a new age, not a new planet */
    pass();
    CHECK(save_service_unsaved(&g_cpu));

    guest.prompts = guest.natives = 0;
    CHECK(native_save() == 1);
    CHECK(guest.prompts >= 2 && guest.natives > CHUNKS);
    CHECK(!save_service_unsaved(&g_cpu) && !save_service_autosave_due(&g_cpu));
    step();
    strcpy((char *)g_cpu.mem + 0x69100, "Something else");
    v[0] = 0x9100; v[1] = 0x6000;
    CHECK(!enter(0x2E55, "fn_1A821", 2, v) && save_service_unsaved(&g_cpu));
    CHECK(!enter(0x0BA9, "fn_094B3", 0, NULL) && save_service_unsaved(&g_cpu));
    CHECK(!enter(0x048D, "fn_094B3", 0, NULL) && !save_service_unsaved(&g_cpu));
}

static const char *osd(void) { return host_osd_text(); }

static void passes(void) { for (int i = 0; i < 4; i++) pass(); }

static void test_ui(void)
{
    HwRect r;
    setup();
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, 1280, 700);
    CHECK(host_osd_init(&g_pages) == 0 && save_ui_init(&g_pages) == 0);
    save_ui_quick_load(2);
    passes();
    CHECKF(!strcmp(osd(), "Slot 2: There is no save here."), "%s", osd());
    save_ui_quick_save(2);
    passes();
    CHECK(!strcmp(osd(), "Saved: Slot 2 (Testworld)"));
    CHECK(file_size("work/quick/slot_2.pla") == PLA_FILE_SIZE);
    save_ui_quick_load(2);                  /* nothing to lose: no question */
    passes();
    CHECK(!strcmp(osd(), "Loaded: Slot 2 (Testworld)") && !host_pages_modal_open(&g_pages));

    /* Not into the original game folder, even if the slots lead there. */
    uint16_t calls = (uint16_t)guest.calls;
    g_game_dir = "work";
    save_ui_quick_save(1);
    passes();
    g_game_dir = "";
    CHECKF(!strcmp(osd(), "Slot 1: Not saved: Lovelock does not write to the "
                          "original game folder."), "%s", osd());
    CHECK(guest.calls == calls && file_size("work/quick/slot_1.pla") < 0);

    static const HostUiKey no[] = { HOST_UI_KEY_ENTER, HOST_UI_KEY_ESCAPE,
                                    HOST_UI_KEY_F9 };
    for (int i = 0; i < 3; i++) {           /* Cancel is what Enter picks */
        step();
        uint16_t was = get16(DG(0x0AC0));
        save_ui_quick_load(2);
        passes();
        CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE));
        SPEAKS(&g_pages, SAVE_UI_PAGE, "Load Slot 2|Cancel, button|unsaved progress");
        save_ui_quick_save(2);              /* not while it is open */
        passes();
        CHECK(!save_ui_load("work/quick/slot_2.pla", "x"));
        host_pages_key(&g_pages, no[i], 0);
        passes();
        CHECK(!host_pages_modal_open(&g_pages) && get16(DG(0x0AC0)) == was);
    }
    save_ui_quick_load(2);
    passes();
    host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
    host_pages_key(&g_pages, HOST_UI_KEY_ENTER, 0);
    passes();
    CHECK(get16(DG(0x0AC0)) == 40 && !strcmp(osd(), "Loaded: Slot 2 (Testworld)"));

    /* A confirmed load waits for an event notice, however long. */
    step();
    save_ui_quick_load(2);
    passes();
    guest.busy = 1;
    host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
    host_pages_key(&g_pages, HOST_UI_KEY_ENTER, 0);
    for (int i = 0; i < 20; i++) pass();
    CHECK(strstr(osd(), "Close the game's message") && get16(DG(0x0AC0)) == 41);
    for (int i = 0; i < 100; i++) pass();
    guest.busy = 0;
    passes();
    CHECK(get16(DG(0x0AC0)) == 40 && !strcmp(osd(), "Loaded: Slot 2 (Testworld)"));

    /* Mouse, and any path through the shared entry point. */
    step();
    CHECK(save_ui_load("work/quick/slot_2.pla", "other.pla"));
    passes();
    CHECK(save_ui_button(1, &r));
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 4, r.y + 4, 0, 0);
    passes();
    CHECK(get16(DG(0x0AC0)) == 40 && !strcmp(osd(), "Loaded: other.pla (Testworld)"));
    CHECK(!save_ui_button(1, &r));

    /* A damaged file is reported without asking anything. */
    step();
    damage("work/quick/slot_2.pla", "work/quick/slot_3.pla", PLA_FILE_SIZE,
           39156, 99);
    save_ui_quick_load(3);
    passes();
    CHECKF(strstr(osd(), "time scale") && !host_pages_modal_open(&g_pages), "%s",
           osd());

    /* The game's own Load Planet, where there is no file window. */
    for (int i = 0; i < 4; i++) {
        step();
        g_menu_command = 0;
        g_cpu.mem[DG(0x138E)] = i == 3;     /* then the game asks */
        CHECK(save_ui_load_in_game(&g_cpu));
        CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE) == (i < 3));
        if (i < 3) {
            CHECK(!save_ui_load_in_game(&g_cpu));       /* one at a time */
            passes();
            CHECK(!g_menu_command);
            if (i == 2) host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
            host_pages_key(&g_pages, i == 1 ? HOST_UI_KEY_F9 : HOST_UI_KEY_ENTER, 0);
        }
        passes();
        CHECKF(g_menu_command == (i < 2 ? 0 : GUEST_CMD_LOAD_PLANET + 1),
               "case %d posted %u", i, g_menu_command);
        CHECK(!host_pages_modal_open(&g_pages));
        if (g_menu_command) guest_command_entered((uint8_t)(g_menu_command - 1));
        passes();
    }
    g_cpu.mem[DG(0x138E)] = 0;
    /* A double-click on what opened the question does not answer it. */
    host_pages_tick(&g_pages, 5000);
    g_menu_command = 0;
    CHECK(save_ui_load_in_game(&g_cpu) && save_ui_button(1, &r));
    host_pages_tick(&g_pages, 5300);
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 4, r.y + 4, 0, 0);
    passes();
    CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE) && !g_menu_command);
    host_pages_tick(&g_pages, 5400);
    host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 4, r.y + 4, 0, 0);
    passes();
    CHECK(g_menu_command == GUEST_CMD_LOAD_PLANET + 1);
    guest_command_entered((uint8_t)(g_menu_command - 1));
    passes();

    /* Drawn whole at every size. */
    static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 2560, 1440 } };
    HwSurface s = { NULL, 0, 0, 0 };
    save_ui_quick_load(2);
    passes();
    for (int i = 0; i < 3; i++) {
        host_pages_set_client(&g_pages, size[i][0], size[i][1]);
        CHECK(host_pages_render(&g_pages, &s) == 1);
        layout_check(&g_pages, "save question");
        for (int b = 0; b < 2; b++)
            CHECKF(save_ui_button(b, &r) && r.x >= 0 && r.y >= 0 &&
                   r.x + r.w <= size[i][0] && r.y + r.h <= size[i][1],
                   "button %d at %dx%d", b, size[i][0], size[i][1]);
    }
    hw_surface_free(&s);
    host_pages_key(&g_pages, HOST_UI_KEY_ESCAPE, 0);
    passes();
    /* A dropped request says so, now and again after the other one's result. */
    save_ui_quick_save(2);
    save_ui_quick_save(1);
    pass();
    CHECK(!strcmp(osd(), "Slot 1: not saved, Lovelock is busy"));
    pass();
    CHECK(!strncmp(osd(), "Saved: Slot 2", 13));
    for (int i = 0; i < 17; i++) pass();
    CHECK(!strcmp(osd(), "Slot 1: not saved, Lovelock is busy"));
    for (int i = 0; i < 17; i++) pass();
    CHECK(!osd()[0] && file_size("work/quick/slot_1.pla") < 0);

    guest.busy = 1;
    save_ui_quick_load(2);
    pass();
    save_ui_quick_load(3);
    pass();
    CHECK(!strcmp(osd(), "Slot 3: not loaded, Lovelock is busy"));
    for (int i = 0; i < 20; i++) pass();
    save_ui_quick_save(1);
    for (int i = 0; i < 20; i++) pass();
    CHECK(file_size("work/quick/slot_1.pla") < 0);
}

static char g_used[HOST_PATH_MAX];
static int g_uses;
static void used(const char *path)
{
    snprintf(g_used, sizeof g_used, "%s", path);
    g_uses++;
}

/* Files from outside: --open, a drop, recent planets. */
static void test_open(void)
{
    static const HostPageDef menu = { .id = "menu", .layer = HOST_PAGE_MODAL };
    setup();
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, 1280, 700);
    CHECK(host_osd_init(&g_pages) == 0 && save_ui_init(&g_pages) == 0 &&
          host_pages_register(&g_pages, &menu, NULL) == 0);
    save_service_on_file(used);
    CHECK(go(SAVE_OP_SAVE, "a.pla", 0).result == SAVE_OK && !strcmp(g_used, "a.pla"));
    CHECK(go(SAVE_OP_SAVE, "auto.pla", SAVE_KEEP_UNSAVED).result == SAVE_OK && g_uses == 1);
    CHECK(go(SAVE_OP_LOAD, "missing.pla", 0).result == SAVE_FAIL_NOT_FOUND && g_uses == 1);

    /* The game's question is asked until it was answered, and only then skipped.
     * The stand-in's native_load() counts it and goes on, as after a right answer. */
    g_cpu.mem[DG(0x7C0C)] = 0;
    guest.natives = 0;
    CHECK(save_ui_open("a.pla", "a.pla"));
    passes();
    CHECKF(guest.natives == 1 && !strcmp(osd(), "Loaded: a.pla (Testworld)"), "%d, %s",
           guest.natives, osd());
    CHECK(g_uses == 2 && !strcmp(g_used, "a.pla"));
    guest.natives = 0;
    CHECK(save_ui_load("a.pla", "x"));          /* a quick-load does not ask */
    passes();
    CHECK(guest.natives == 0);

    /* Refused: the planet stays, and it is no error. */
    host_osd_hide();
    guest.refuse = 1;
    CHECK(save_ui_open("a.pla", "a.pla"));
    passes();
    guest.refuse = 0;
    CHECKF(get16(DG(0x0ABE)) == 1 && !osd()[0] && !save_service_busy(), "%s", osd());

    /* At the title or behind a dialog it waits, with a hint, and pages close.  A
     * newer file takes its place. */
    guest.busy = 1;
    host_pages_open(&g_pages, "menu");
    CHECK(save_ui_open("missing.pla", "missing.pla") && !host_pages_modal_open(&g_pages));
    for (int i = 0; i < 40; i++) pass();
    CHECK(save_service_busy());
    CHECK(save_ui_open("a.pla", "a.pla"));
    for (int i = 0; i < 20; i++) pass();
    CHECKF(strstr(osd(), "Close the game's message"), "%s", osd());
    guest.busy = 0;
    passes();
    CHECK(!strcmp(osd(), "Loaded: a.pla (Testworld)"));

    /* The same question about unsaved progress; another file replaces it too. */
    step();
    CHECK(save_ui_open("missing.pla", "missing.pla"));
    passes();
    CHECK(!host_pages_modal_open(&g_pages) && strstr(osd(), "missing.pla"));
    CHECK(save_ui_open("auto.pla", "auto.pla"));
    passes();
    CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE) && get16(DG(0x0AC0)) == 41);
    CHECK(save_ui_open("a.pla", "a.pla"));
    passes();
    CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE));
    host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
    host_pages_key(&g_pages, HOST_UI_KEY_ENTER, 0);
    passes();
    CHECK(get16(DG(0x0AC0)) == 40 && !strcmp(osd(), "Loaded: a.pla (Testworld)"));

    /* Not while the player is asked about leaving. */
    step();
    CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 0);
    pass();
    CHECK(!save_ui_open("a.pla", "a.pla") && host_pages_is_open(&g_pages, SAVE_UI_PAGE));
    host_pages_key(&g_pages, HOST_UI_KEY_ESCAPE, 0);
    passes();
    CHECK(get16(DG(0x0AC0)) == 41 && !save_ui_leave_ready());
    save_service_on_file(NULL);
}

static struct { int calls, result; const char *path; char title[300]; } g_dialog;

static int ask_name(const char *title, char *out, size_t n)
{
    snprintf(g_dialog.title, sizeof g_dialog.title, "%s", title ? title : "");
    g_dialog.calls++;
    snprintf(out, n, "%s", g_dialog.path);
    return g_dialog.result;
}

/* Ask to leave and press keys: T = Tab, E = Enter, X = Esc.  Cancel has the
 * focus, so T is Save and TT is Don't save. */
static SaveUiLeave leave(SaveUiLeave how, const char *keys)
{
    CHECK(save_ui_may_leave(&g_cpu, how) == 0);
    CHECK(!host_pages_modal_open(&g_pages) && !save_ui_leave_ready());
    pass();
    CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE));
    CHECK(save_ui_may_leave(&g_cpu, how) == 0);     /* closed again: same one */
    for (; *keys; keys++)
        host_pages_key(&g_pages, *keys == 'T' ? HOST_UI_KEY_TAB :
                       *keys == 'E' ? HOST_UI_KEY_ENTER : HOST_UI_KEY_ESCAPE, 0);
    for (int i = 0; i < 20; i++) {
        pass();
        SaveUiLeave ready = save_ui_leave_ready();
        if (ready) return ready;
    }
    CHECK(!host_pages_modal_open(&g_pages));
    return (SaveUiLeave)0;
}

static void test_leave(void)
{
    HwRect r;
    setup();
    host_pages_init(&g_pages, NULL);
    host_pages_set_client(&g_pages, 1280, 700);
    CHECK(host_osd_init(&g_pages) == 0 && save_ui_init(&g_pages) == 0);
    save_ui_set_ask_name(ask_name);
    memset(&g_dialog, 0, sizeof g_dialog);
    g_dialog.path = "asked.pla";

    put16(DG(0x0ABE), 0);
    CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 1);   /* no planet */
    put16(DG(0x0ABE), 1);

    CHECK(!leave(SAVE_UI_CLOSE, "E") && !leave(SAVE_UI_CLOSE, "X"));
    CHECK(!leave(SAVE_UI_RESTART, "TTTE"));
    CHECK(leave(SAVE_UI_RESTART, "TTE") == SAVE_UI_RESTART);
    CHECK(leave(SAVE_UI_CLOSE, "TTE") == SAVE_UI_CLOSE);
    CHECK(g_dialog.calls == 0 && file_size("asked.pla") < 0);

    /* Save, without a file: cancelled, no dialog, refused, failed, saved. */
    CHECK(!strcmp(save_service_current_file(), ""));
    g_dialog.result = FILE_DIALOG_RESULT_CANCELLED;
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && g_dialog.calls == 1);
    CHECK(!strcmp(osd(), "Not saved, so the game stays open."));
    g_dialog.result = FILE_DIALOG_RESULT_UNAVAILABLE;
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && strstr(osd(), "Save dialog did not work"));
    g_dialog.result = FILE_DIALOG_RESULT_CHOSEN;
    CHECK(mkdir_p("game"));
    g_game_dir = "game";
    g_dialog.path = "game/asked.pla";
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && strstr(osd(), "original game folder"));
    g_game_dir = "";
    rmdir("game");
    g_dialog.path = "asked.pla";
    static char on[] = "SIMEARTH_SAVE_FAULT=short:20000",
                off[] = "SIMEARTH_SAVE_FAULT=";
    putenv(on);
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && strstr(osd(), "disk may be full"));
    putenv(off);
    guest.busy = 1;
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && strstr(osd(), "menu or dialog"));
    guest.busy = 0;
    CHECK(save_service_unsaved(&g_cpu) && file_size("asked.pla") < 0);
    CHECK(leave(SAVE_UI_CLOSE, "TE") == SAVE_UI_CLOSE);
    CHECK(file_size("asked.pla") == PLA_FILE_SIZE);
    CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 1);   /* nothing to lose */

    /* The planet's own file is used without asking, and backed up. */
    strcpy((char *)g_cpu.mem + 0x69000, "LVLKS001.PLA");
    CHECK(!g_dialog.title[0]);
    damage("asked.pla", "own.pla", 5000, -1, 0);
    CHECK(native_save() == 1 && !strcmp(save_service_current_file(), "own.pla"));
    CHECK(save_service_file_change() == SAVE_FILE_SAME);
    step();
    int calls = g_dialog.calls, had = backups();
    /* Unless somebody else changed or removed it: then ask, and say why. */
    for (int i = 0; i < 2; i++) {
        if (i) remove("own.pla");
        else damage("asked.pla", "own.pla", 6000, -1, 0);
        CHECK(save_service_file_change() == (i ? SAVE_FILE_GONE : SAVE_FILE_CHANGED));
        g_dialog.result = FILE_DIALOG_RESULT_CANCELLED;
        CHECK(!leave(SAVE_UI_CLOSE, "TE") && g_dialog.calls == ++calls);
        CHECK(strstr(g_dialog.title, i ? "own.pla is no longer there"
                                       : "own.pla was changed"));
        CHECK(file_size("own.pla") == (i ? -1 : 6000) && backups() == had);
    }
    g_dialog.result = FILE_DIALOG_RESULT_CHOSEN;
    damage("asked.pla", "own.pla", 5000, -1, 0);
    CHECK(native_save() == 1);
    step();
    static char no_copy[] = "SIMEARTH_SAVE_FAULT=backup";
    putenv(no_copy);
    CHECK(!leave(SAVE_UI_CLOSE, "TE") && strstr(osd(), "could not be backed up"));
    putenv(off);
    CHECK(file_size("own.pla") == 5000 && backups() == had);
    CHECK(leave(SAVE_UI_CLOSE, "TE") == SAVE_UI_CLOSE);
    CHECK(g_dialog.calls == calls && backups() == had + 1);
    CHECK(file_size("own.pla") == PLA_FILE_SIZE);
    /* A quick-load or a new planet has no file. */
    CHECK(save_ui_load("asked.pla", "x"));
    passes();
    CHECK(!strcmp(save_service_current_file(), ""));
    strcpy((char *)g_cpu.mem + 0x69000, "LVLKS001.PLA");
    CHECK(native_save() == 1 && save_service_current_file()[0]);
    uint16_t v[4] = { 0, 0, 0, 0 };
    enter(0x0BA9, "fn_03D4C", 4, v);
    pass();
    CHECK(!strcmp(save_service_current_file(), ""));

    /* Nor while the new planet is being set up, or after a load that failed. */
    static const struct { uint16_t cs; const char *fn; } gone[] = {
        { 0x0BA9, "fn_03D4C" }, { 0x2E55, "fn_094B3" } };
    for (int i = 0; i < 2; i++) {
        strcpy((char *)g_cpu.mem + 0x69000, "LVLKS001.PLA");
        CHECK(native_save() == 1 && save_service_current_file()[0]);
        remove("own.pla");
        damage("asked.pla", "own.pla", 5000, -1, 0);
        step();
        enter(gone[i].cs, gone[i].fn, 4, v);
        guest.busy = 1;                     /* fn_04CA4 has not run yet */
        calls = g_dialog.calls;
        g_dialog.result = FILE_DIALOG_RESULT_CANCELLED;
        CHECK(!leave(SAVE_UI_CLOSE, "TE") && g_dialog.calls == calls + 1);
        CHECK(file_size("own.pla") == 5000);
        guest.busy = 0;
        pass();
    }

    /* No page may stay open: it would cover the reason why nothing was saved. */
    static const HostPageDef menu = { .id = "menu", .layer = HOST_PAGE_MODAL },
                             child = { .id = "child", .layer = HOST_PAGE_MODAL };
    CHECK(host_pages_register(&g_pages, &menu, NULL) == 0 &&
          host_pages_register(&g_pages, &child, NULL) == 0);
    step();
    for (int i = 0; i < 2; i++) {
        host_pages_open(&g_pages, "menu");
        host_pages_open(&g_pages, "child");
        g_dialog.result = i ? FILE_DIALOG_RESULT_CHOSEN : FILE_DIALOG_RESULT_CANCELLED;
        if (i) putenv(on);
        CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_RESTART) == 0);
        pass();
        host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
        host_pages_key(&g_pages, HOST_UI_KEY_ENTER, 0);
        passes();
        putenv(off);
        CHECK(!host_pages_modal_open(&g_pages) && !save_ui_leave_ready());
        CHECK(strstr(osd(), i ? "disk may be full" : "stays open"));
    }

    /* It replaces an open load question. */
    step();
    CHECK(save_ui_load("asked.pla", "x"));
    passes();
    CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE));
    host_pages_tick(&g_pages, 7000);
    CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 0);
    passes();
    for (int i = 0; i < 3; i++) {
        static const int size[][2] = { { 320, 200 }, { 640, 350 }, { 2560, 1440 } };
        host_pages_set_client(&g_pages, size[i][0], size[i][1]);
        for (int b = 0; b < 3; b++)
            CHECK(save_ui_button(b, &r) && r.x >= 0 && r.x + r.w <= size[i][0]);
    }
    CHECK(save_ui_button(1, &r));
    for (int i = 0; i < 2; i++) {       /* a double-click must not discard it */
        host_pages_tick(&g_pages, i ? 7400 : 7300);
        host_pages_mouse(&g_pages, HW_MOUSE_DOWN, r.x + 4, r.y + 4, 0, 0);
        pass();
        CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE) == !i);
    }
    CHECK(save_ui_leave_ready() == SAVE_UI_CLOSE && !save_ui_leave_ready());

    /* And a confirmed load that still waits for the game. */
    for (int i = 0; i < 2; i++) {
        uint16_t was = get16(DG(0x0AC0));
        CHECK(save_ui_load("asked.pla", "x"));
        passes();
        guest.busy = 1;
        host_pages_key(&g_pages, HOST_UI_KEY_TAB, 0);
        host_pages_key(&g_pages, HOST_UI_KEY_ENTER, 0);
        for (int k = 0; k < 20; k++) pass();
        CHECK(save_service_busy());
        CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_RESTART) == 0);
        passes();
        CHECK(host_pages_is_open(&g_pages, SAVE_UI_PAGE) && save_ui_button(2, &r));
        host_pages_key(&g_pages, HOST_UI_KEY_ESCAPE, 0);
        guest.busy = 0;
        passes();
        CHECK(!save_service_busy() && get16(DG(0x0AC0)) == was);
    }

    /* Nobody is asked once a quick-save has saved everything. */
    step();
    save_ui_quick_save(3);
    save_ui_poll(g_now);
    CHECK(save_service_busy() && save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 0);
    passes();
    CHECK(!host_pages_modal_open(&g_pages) && save_ui_leave_ready() == SAVE_UI_CLOSE);

    /* With nothing unsaved, a quick-save still finishes before the game ends,
     * whether it has been handed over yet or not.  If it fails, the game stays. */
    for (int i = 0; i < 4; i++) {
        CHECK(!save_service_unsaved(&g_cpu));
        remove("work/quick/slot_3.pla");
        guest.busy = i >= 2;
        save_ui_quick_save(3);
        if (i & 1) save_ui_poll(g_now);
        CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 0);
        SaveUiLeave ready = (SaveUiLeave)0;
        for (int k = 0; k < 20 && !ready; k++) {
            pass();
            ready = save_ui_leave_ready();
        }
        CHECK(!host_pages_modal_open(&g_pages) && !save_service_busy());
        CHECKF(ready == (i < 2 ? SAVE_UI_CLOSE : 0) &&
               (file_size("work/quick/slot_3.pla") == PLA_FILE_SIZE) == (i < 2),
               "case %d: %d, %s", i, (int)ready, osd());
        CHECK(i < 2 || strstr(osd(), "menu or dialog"));
    }
    guest.busy = 0;
    CHECK(save_ui_may_leave(&g_cpu, SAVE_UI_CLOSE) == 1);
}

/* ---- autosaves ---------------------------------------------------------- */

static void autosave_settings(int on, int minutes, int years, int quit, int slots)
{
    static HostSettingValue v[HOST_UI_SET_COUNT];
    v[HOST_UI_SET_AUTOSAVE].i = on;
    v[HOST_UI_SET_AUTOSAVE_MINUTES].i = minutes;
    v[HOST_UI_SET_AUTOSAVE_YEARS].i = years;
    v[HOST_UI_SET_AUTOSAVE_QUIT].i = quit;
    v[HOST_UI_SET_AUTOSAVE_SLOTS].i = slots;
    autosave_start(v);
}

static SaveArchiveList g_list;

static int autosaves(void)
{
    save_archive_free(&g_list);
    CHECK(save_archive_list(SAVE_ARCHIVE_AUTOSAVE, 1, &g_list));
    return g_list.n;
}

static void clear_autosaves(void)
{
    for (int i = autosaves(); i-- > 0; ) remove(g_list.items[i].path);
    CHECK(autosaves() == 0);
}

/* The next n main loop passes come after this much time. */
static void wait_ms(unsigned long ms, int n)
{
    g_now += ms;
    for (int i = 0; i < n; i++) pass();
}

static void put_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) { fputs(text, f); fclose(f); }
}

static void test_autosave(void)
{
    static char full[] = "SIMEARTH_SAVE_FAULT=full:20000",
                publish[] = "SIMEARTH_SAVE_FAULT=publish",
                off[] = "SIMEARTH_SAVE_FAULT=";
    const unsigned long MIN = 60000;
    setup();
    host_pages_init(&g_pages, NULL);
    CHECK(host_osd_init(&g_pages) == 0 && save_ui_init(&g_pages) == 0);
    strcpy((char *)g_cpu.mem + 0x3B2D0 + 0xFF3D, "St. Test/1");
    clear_autosaves();
    int copies = backups();

    /* Off: nothing at all, however long. */
    autosave_settings(0, 10, 0, 1, 3);
    for (int i = 0; i < 5; i++) { step(); wait_ms(20 * MIN, 3); }
    CHECK(autosaves() == 0 && guest.calls == 0);
    CHECK(autosave_leave(&g_cpu, 0, g_now) == 1);

    /* Every 10 minutes, and only the planet's own state changes nothing. */
    autosave_settings(1, 10, 0, 0, 3);
    set_name("C:\\MINE.PLA");
    g_cpu.mem[DG(0x138E)] = 1;
    pass();
    pass();
    wait_ms(9 * MIN, 3);
    CHECK(autosaves() == 0);
    guest.prompts = guest.natives = 0;
    wait_ms(MIN, 4);
    CHECK(autosaves() == 1 && guest.prompts == 0 && guest.natives == 0);
    CHECK(name_is("C:\\MINE.PLA") && g_cpu.mem[DG(0x138E)] == 1);
    CHECK(save_service_unsaved(&g_cpu) && !strcmp(osd(), "Autosaved"));
    CHECK(g_list.items[0].checked && !g_list.items[0].errors &&
          !strcmp(g_list.items[0].planet, "Testworld") &&
          g_list.items[0].meta.clock_age == 97);
    CHECKF(!strncmp(g_list.items[0].path, "work/autosaves/St._Test_1_20", 28), "%s",
           g_list.items[0].path);
    CHECK(backups() == copies);

    /* Paused and unchanged: no more of them.  Paused and edited: one. */
    wait_ms(60 * MIN, 4);
    CHECK(autosaves() == 1);
    g_cpu.mem[0x20123] ^= 1;
    wait_ms(11 * MIN, 4);
    CHECK(autosaves() == 2);

    /* A dialog, such as the game's own Save, is never disturbed. */
    int calls = guest.calls;
    step();
    guest.busy = 1;
    wait_ms(11 * MIN, 50);
    CHECK(autosaves() == 2 && guest.calls == calls && save_service_busy());
    /* The player's own request goes first, and the autosave comes later. */
    save_ui_quick_save(1);
    pass();
    guest.busy = 0;
    passes();
    CHECK(file_size("work/quick/slot_1.pla") == PLA_FILE_SIZE && autosaves() == 2);
    step();
    wait_ms(5000, 4);
    CHECK(autosaves() == 3);

    /* A failure keeps what is there and is told once. */
    char kept[HOST_PATH_MAX];
    snprintf(kept, sizeof kept, "%s", g_list.items[0].path);
    host_osd_hide();
    for (int i = 0; i < 2; i++) {
        putenv(i ? publish : full);
        step();
        wait_ms(11 * MIN, 4);
        CHECK(autosaves() == 3 && pla_file_check(kept, NULL) == 0);
        CHECKF(!strncmp(osd(), i ? "" : "Autosave: Not saved: the disk", i ? 1 : 29),
               "%s", osd());
        host_osd_hide();
    }
    putenv(off);
    CHECK(host_error_total() == 0);

    /* Rotation: the oldest of this name goes, everything else stays. */
    put_file("work/autosaves/Other_20200101-000000-000-001.pla", "x");
    put_file("work/autosaves/St._Test_1.pla", "the player's");
    put_file("work/autosaves/St._Test_1_20200101-000000-000-001.txt", "x");
    step();
    wait_ms(11 * MIN, 4);
    CHECK(autosaves() == 4);        /* three and Other */
    /* An old one with a new date: the player saved over it. */
    const char *own = "work/autosaves/St._Test_1_20200101-000000-000-002.pla";
    put_file(own, "x");
    step();
    wait_ms(11 * MIN, 4);
    CHECK(autosaves() == 5 && file_size("work/autosaves/St._Test_1.pla") == 12);
    CHECK(file_size(own) == 1);
    int other = 0;
    for (int i = 0; i < g_list.n; i++)
        if (!strcmp(g_list.items[i].group, "Other"))
            other = g_list.items[i].errors == PLA_ERR_SIZE;
    CHECK(other);
    remove("work/autosaves/St._Test_1.pla");
    remove("work/autosaves/St._Test_1_20200101-000000-000-001.txt");
    clear_autosaves();

    /* By the planet's years, but at most once a minute. */
    autosave_settings(1, 0, 7, 0, 3);       /* 10 million */
    pass();
    pass();
    step();
    put16(DG(0x0CFC), 106);
    wait_ms(2 * MIN, 4);
    CHECK(autosaves() == 0);
    put16(DG(0x0CFC), 107);
    wait_ms(300, 4);
    CHECK(autosaves() == 1);
    put16(DG(0x0CFC), 207);
    wait_ms(MIN / 2, 4);
    CHECK(autosaves() == 1);
    wait_ms(MIN / 2, 4);
    CHECK(autosaves() == 2);

    /* Another planet starts its own interval. */
    uint16_t v[4] = { 0, 0, 0, 0 };
    autosave_settings(1, 10, 0, 0, 3);
    pass();
    pass();
    wait_ms(9 * MIN, 2);
    enter(0x0BA9, "fn_03D4C", 4, v);
    wait_ms(300, 1);
    wait_ms(2 * MIN, 4);
    CHECK(autosaves() == 2);
    wait_ms(8 * MIN, 4);
    CHECK(autosaves() == 3);
    clear_autosaves();

    /* Closing: once, not after a save, and never stuck behind a dialog. */
    for (int i = 0; i < 4; i++) {
        autosave_settings(1, 0, 0, i != 3, 3);
        guest.busy = i == 1;
        step();
        int n = 0;
        while (!autosave_leave(&g_cpu, i == 2, g_now) && ++n < 40) pass();
        CHECKF(autosaves() == (i == 0) && (i > 1) == (n == 0) && n < 20,
               "case %d: %d after %d", i, g_list.n, n);
        guest.busy = 0;
        clear_autosaves();
    }

    /* The game's own Quit, but not the same function from elsewhere. */
    autosave_settings(1, 0, 0, 1, 3);
    step();
    CHECK(!enter(0x0BA9, "fn_0C629", 0, NULL) && autosaves() == 0);
    CHECK(!enter(0x048D, "fn_0C629", 0, NULL) && autosaves() == 1);
    CHECK(!enter(0x048D, "fn_0C629", 0, NULL) && autosaves() == 1);
    step();
    SaveRequest r = { SAVE_OP_SAVE, 0, "q.pla", 0 };
    SaveTicket t = save_service_request(&r);
    CHECK(!enter(0x048D, "fn_0C629", 0, NULL) && autosaves() == 1);
    CHECK(save_service_cancel(t) == 0);
    save_service_on_quit(NULL);
    autosave_settings(0, 0, 0, 0, 1);
    clear_autosaves();
    save_archive_free(&g_list);
    rmdir("work/autosaves");
}

static void test_names(void)
{
    static const struct { const char *name; size_t n; } c[] = {
        { "Mars_20260102-030405-006-001.pla", 4 },
        { "a_b_20260102-030405-006-1000.pla", 3 },
        { "_20260102-030405-006-001.pla", 0 },
        { "Mars.pla", 0 }, { "", 0 }, { ".pla", 0 },
        { "Mars_20260102-030405-006-001.pla.bak", 0 },
        { "Mars_2026010x-030405-006-001.pla", 0 },
        { "Mars_20260102-030405-006-01.pla", 0 },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++)
        CHECKF(save_archive_group_len(c[i].name) == c[i].n, "%s", c[i].name);
}

int main(void)
{
    static const char *const files[] = {
        "a.pla", "auto.pla", "bad.pla", "asked.pla", "own.pla", "work/quick/slot_1.pla",
        "work/quick/slot_2.pla", "work/quick/slot_3.pla" };
    for (int i = 0; i < 2; i++) {
        (void)host_list_dir("work/backups", count_backup, &g_cpu);
        for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) remove(files[f]);
        if (i) break;
        test_save();
        test_load();
        test_queue();
        test_other_planet();
        test_player();
        test_ui();
        test_open();
        test_leave();
        test_names();
        test_autosave();
    }
    rmdir("work/backups");
    rmdir("work/quick");
    rmdir("work");
    save_service_reset();
    return ht_finish("save_service_test");
}
