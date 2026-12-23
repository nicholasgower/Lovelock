/*
 * save_service.c - see save_service.h; the design and its evidence are in
 * docs/SAVE_SERVICE.md.
 *
 * The game's writer (ovl24_2E747) and reader (ovl24_2E550) do all the work.
 * During a host call their file functions are answered from memory instead of
 * DOS: a save is collected and published in one step through save_txn.h, and a
 * load is served from a copy that was checked first.  So no disk error can
 * leave a half-loaded planet.
 */
#include "save_service.h"

#include "guest_command.h"
#include "guest_state.h"
#include "host_error.h"
#include "host_path.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_backup.h"
#include "save_sync.h"
#include "save_txn.h"
#include "../file_dialog.h"
#include "../runtime16.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Guest addresses (analysis/semantic_symbols.toml, docs/SAVE_SERVICE.md). */
#define DGROUP              0x5169u
#define D_PLANET            0x0ABEu     /* word: timescale, 0 = no planet */
#define D_STEP              0x0AC0u     /* word: simulation step counter */
#define D_AGE               0x0CFCu     /* dword: million years */
#define D_LOOP_ACTIVE       0x10D4u     /* word: event loop is running */
#define D_UNSAVED           0x138Eu     /* byte: set by the map tools */
#define D_FILE_CMD          0x1396u     /* byte, in the segment at C472 */
#define D_FILE_CMD_SEG      0xC472u
#define D_CHUNKS            0x6BDCu     /* 8 bytes: offset, segment, count, size */
#define D_UNSAVED_TEXT      0x6B10u     /* "Save changes before loading ..." */
#define D_SAVED_FORMAT      0x6F54u     /* "%s\nSaved correctly" */
#define D_ANSWERED          0x7C0Cu     /* byte: copy-protection question passed */
#define NAME_SEG            0x4B2Du     /* file name that Save Planet reuses */
#define NAME_OFF            0x5D84u
#define NAME_SIZE           104u

#define THUNK_SEG           0x29D9u
#define THUNK_SAVE          0x0E32u     /* (ask: 0 = always ask for a name) */
#define THUNK_LOAD          0x0E3Cu     /* (0, 0) */
#define REFRESH_SEG         0x0862u     /* fn_094B3: redraw after a load */
#define REFRESH_OFF         0x0E93u

/* Return segments that identify a caller. */
#define CS_MAIN_LOOP        0x0D85u     /* fn_0D850 */
#define CS_EVENT_LOOP       0x048Du     /* fn_04CA4 */
#define CS_FILE_MENU        0x0BA9u     /* fn_0BEF5: New Planet */
#define CS_SAVE_LOAD        0x2E55u     /* the save and load overlay */
#define CS_NEW_PLANET       0x2E55u     /* ovl23, same place: other planets */

#define FAKE_NAME           "LOVELOCK.PLA"  /* seen by the guest only */
#define FAKE_FD             0x7F
#define CHUNK_WORLD_FIRST   1           /* map and other grids ... */
#define CHUNK_WORLD_LAST    10          /* ... and the planet's parameters */

/* What the planet looked like at some moment.  The date's fraction and tenths
 * are left out: the game also advances them when it redraws the date. */
typedef struct Progress {
    int known;
    uint32_t age, world;
    uint16_t step;
} Progress;

static struct {
    SaveTicket id;              /* unfinished request, or 0 */
    SaveTicket last_id;
    SaveOp op;
    unsigned flags;
    char path[HOST_PATH_MAX];
    GuestCmdTicket cmd;
    int running;                /* inside the guest call */
    int opened, published;
    uint8_t *data;              /* the whole file */
    size_t pos;
    SaveResult result;          /* set by the file functions */
    char planet[SAVE_PLANET_MAX];
    int64_t time_utc;
    SaveBackupRecord backup;
    struct { SaveTicket id; SaveOutcome out; } done[SAVE_HISTORY];

    Progress player, any;       /* since the player's save; since any save */
    uint32_t planet_no;         /* changes with every new or loaded planet */
    uint32_t asked_no;          /* the one the request was made for */
    int new_planet;             /* started; take both once it is set up */
    char file[HOST_PATH_MAX];   /* save_service_current_file() */
    HostStat file_stat;         /* of it, when it was loaded or saved */
    char opening[HOST_PATH_MAX];
    HostStat opening_stat;
    char why[400];              /* SaveOutcome.why */
    const char *seen[2][16];    /* hooks that have fired, for the trace */
    unsigned saves;             /* save_service_player_saves() */
    char saved[HOST_PATH_MAX];  /* save_service_player_saved() */
} g;

static void (*g_on_quit)(CPU *cpu);
static void (*g_on_file)(const char *path);

void save_service_on_file(void (*fn)(const char *path)) { g_on_file = fn; }

static void used_file(const char *path)
{
    if (g_on_file && path[0]) g_on_file(path);
}

/* ---- guest memory ------------------------------------------------------- */

static uint32_t at(uint32_t seg, uint32_t off) { return seg * 16u + off; }

static uint16_t rd16(const CPU *cpu, uint32_t a)
{
    return (uint16_t)(cpu->mem[a] | cpu->mem[a + 1] << 8);
}

static void wr16(CPU *cpu, uint32_t a, unsigned v)
{
    cpu->mem[a] = (uint8_t)v;
    cpu->mem[a + 1] = (uint8_t)(v >> 8);
}

/* Word n of the guest stack: 0 return IP, 1 return CS, 2... arguments. */
static uint16_t stack_word(CPU *cpu, unsigned n)
{
    return mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2u * n));
}

static int planet_running(const CPU *cpu)
{
    unsigned t = rd16(cpu, at(DGROUP, D_PLANET));
    return t >= 1 && t <= 6;
}

/* ---- unsaved progress --------------------------------------------------- */

static Progress progress_now(const CPU *cpu)
{
    Progress p = { 1, 0, 2166136261u, rd16(cpu, at(DGROUP, D_STEP)) };
    p.age = rd16(cpu, at(DGROUP, D_AGE)) |
            (uint32_t)rd16(cpu, at(DGROUP, D_AGE + 2)) << 16;
    for (unsigned i = CHUNK_WORLD_FIRST; i <= CHUNK_WORLD_LAST; i++) {
        uint32_t e = at(DGROUP, D_CHUNKS + 8 * i);
        uint32_t a = at(rd16(cpu, e + 2), rd16(cpu, e));
        uint32_t n = (uint32_t)rd16(cpu, e + 4) * rd16(cpu, e + 6);
        for (; n && a < MEM_SIZE; n--)
            p.world = (p.world ^ cpu->mem[a++]) * 16777619u;
    }
    return p;
}

static int changed_since(const CPU *cpu, const Progress *p)
{
    if (!planet_running(cpu)) return 0;
    if (!p->known) return 1;
    Progress now = progress_now(cpu);
    return now.age != p->age || now.step != p->step || now.world != p->world;
}

int save_service_unsaved(const CPU *cpu)
{
    return planet_running(cpu) && (cpu->mem[at(DGROUP, D_UNSAVED)] ||
                                   changed_since(cpu, &g.player));
}

int save_service_game_asks(const CPU *cpu)
{
    return planet_running(cpu) && cpu->mem[at(DGROUP, D_UNSAVED)] != 0;
}

int save_service_autosave_due(const CPU *cpu)
{
    return changed_since(cpu, &g.any);
}

/* ---- requests ----------------------------------------------------------- */

static int run(void *user, CPU *cpu);

static void finish(SaveResult result, unsigned file_errors, int planet_lost)
{
    unsigned i = g.id % SAVE_HISTORY;
    if (result == SAVE_OK && g.op == SAVE_OP_SAVE && !(g.flags & SAVE_KEEP_UNSAVED)) {
        g.saves++;
        snprintf(g.saved, sizeof g.saved, "%s", g.path);
    }
    g.done[i].id = g.id;
    g.done[i].out.result = result;
    g.done[i].out.file_errors = file_errors;
    g.done[i].out.planet_lost = planet_lost;
    memcpy(g.done[i].out.planet, g.planet, sizeof g.planet);
    g.done[i].out.time_utc = g.time_utc;
    g.done[i].out.backup = g.backup;
    memcpy(g.done[i].out.why, g.why, sizeof g.why);
    g.why[0] = 0;
    g.planet[0] = 0;
    g.time_utc = 0;
    memset(&g.backup, 0, sizeof g.backup);
    g.id = 0;
    if (trace_enabled())
        trace_log("[SERVICE] %s '%s' result=%d errors=%u lost=%d\n",
                  g.op == SAVE_OP_SAVE ? "save" : "load", g.path, (int)result,
                  file_errors, planet_lost);
}

/* Notice when the queue turned the request down. */
static void settle(void)
{
    GuestCmdReason why;
    if (!g.id || g.running) return;
    GuestCmdState s = guest_command_state(g.cmd, &why);
    if (s == GUEST_CMD_PENDING) return;
    finish(why == GUEST_CMD_NO_PLANET ? SAVE_FAIL_NO_PLANET :
           why == GUEST_CMD_TIMED_OUT ? SAVE_FAIL_TIMED_OUT :
           why == GUEST_CMD_OTHER_PLANET ? SAVE_FAIL_OTHER_PLANET :
                                        SAVE_FAIL_CANCELLED, 0, 0);
}

SaveTicket save_service_request(const SaveRequest *req)
{
    settle();
    if (g.id && req && (g.flags & SAVE_KEEP_UNSAVED) &&
        !(req->flags & SAVE_KEEP_UNSAVED))
        (void)save_service_cancel(g.id);        /* the player goes first */
    if (g.id || !req || !req->path || !req->path[0] ||
        strlen(req->path) >= sizeof g.path ||
        (req->op != SAVE_OP_SAVE && req->op != SAVE_OP_LOAD)) return 0;
    if (req->op == SAVE_OP_SAVE && !SAVE_TXN_SUPPORTED) return 0;
    GuestCmdTicket cmd = guest_command_submit_call(
        run, NULL, req->op == SAVE_OP_SAVE ? GUEST_CMD_NEEDS_PLANET : 0,
        req->max_wait_ms);
    if (!cmd) return 0;
    if (!++g.last_id) g.last_id = 1;
    g.id = g.last_id;
    g.cmd = cmd;
    g.op = req->op;
    g.flags = req->flags;
    g.asked_no = g.planet_no;
    strcpy(g.path, req->path);
    return g.id;
}

SaveState save_service_poll(SaveTicket t, SaveOutcome *out)
{
    settle();
    if (!t) return SAVE_STATE_UNKNOWN;
    if (t == g.id) return g.running ? SAVE_STATE_RUNNING : SAVE_STATE_PENDING;
    if (g.done[t % SAVE_HISTORY].id != t) return SAVE_STATE_UNKNOWN;
    if (out) *out = g.done[t % SAVE_HISTORY].out;
    return SAVE_STATE_DONE;
}

int save_service_cancel(SaveTicket t)
{
    if (!t || t != g.id || g.running || guest_command_cancel(g.cmd) != 0)
        return -1;
    settle();
    return 0;
}

int save_service_busy(void)
{
    settle();
    return g.id != 0;
}

uint32_t save_service_planet(void) { return g.planet_no; }

const char *save_outcome_text(const SaveOutcome *o)
{
    switch (o->result) {
        case SAVE_OK: return "";
        case SAVE_FAIL_CANCELLED:
            return host_text("save.cancelled", "Cancelled.");
        case SAVE_FAIL_TIMED_OUT:
            return host_text("osd.busy", "Not available right now");
        case SAVE_FAIL_NO_PLANET:
            return host_text("osd.no_planet", "No planet is loaded");
        case SAVE_FAIL_UNSAVED:
            return host_text("save.unsaved",
                             "The current planet has unsaved progress.");
        case SAVE_FAIL_NOT_FOUND:
            return host_text("save.not_found", "There is no save here.");
        case SAVE_FAIL_BAD_FILE:
            return pla_load_error_text(o->file_errors);
        case SAVE_FAIL_OTHER_PLANET:
            return host_text("save.other_planet", "Not saved: another planet was "
                             "started or loaded first.");
        case SAVE_FAIL_REFUSED:
            return host_text("save.refused", "Not saved: Lovelock does not "
                             "write to the original game folder.");
        case SAVE_FAIL_NOT_WRITABLE:
            return host_text("save.not_writable",
                             "Not saved: the file or folder is read-only.");
        case SAVE_FAIL_NO_FOLDER:
            return host_text("save.no_folder", "Not saved: the folder is missing. "
                             "Is its drive connected?");
        case SAVE_FAIL_BACKUP:
            return host_text("save.backup_failed", "Not saved: the old save "
                             "could not be backed up, so it was kept.");
        case SAVE_FAIL_WRITE:
            return host_text("save.write_failed", "Not saved: the disk may be "
                             "full. The old save is unchanged.");
        case SAVE_FAIL_BUSY:
            return host_text("save.busy", "Another program is using the file. "
                             "Try again in a moment.");
        case SAVE_FAIL_READ: break;
    }
    if (o->why[0]) return o->why;
    return o->planet_lost ? host_text("save.planet_lost", "Loading failed and "
                                      "the planet was lost.")
                          : pla_load_error_text(PLA_ERR_IO);
}

/* ---- the guest call ----------------------------------------------------- */

static void far_call(CPU *cpu, uint16_t seg, uint16_t off)
{
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
}

/* Call the save or load routine as fn_04CA4 does for the File menu.  Returns
 * its AX. */
static uint16_t call_guest(CPU *cpu, uint16_t off, int args, uint8_t file_cmd)
{
    uint32_t loop = at(DGROUP, D_LOOP_ACTIVE);
    uint32_t cmd = at(rd16(cpu, at(DGROUP, D_FILE_CMD_SEG)), D_FILE_CMD);
    uint16_t old_loop = rd16(cpu, loop);
    uint8_t old_cmd = cpu->mem[cmd];
    wr16(cpu, loop, 1);
    cpu->mem[cmd] = file_cmd;
    g.pos = 0;
    g.opened = g.published = 0;
    g.running = 1;
    for (int i = 0; i < args; i++) push16(cpu, 0);
    far_call(cpu, THUNK_SEG, off);
    uint16_t ax = cpu->ax;
    if (off == THUNK_LOAD && ax && !cpu->halted)
        far_call(cpu, REFRESH_SEG, REFRESH_OFF);
    g.running = 0;
    cpu->sp = (uint16_t)(cpu->sp + 2 * args);
    wr16(cpu, loop, old_loop);
    cpu->mem[cmd] = old_cmd;
    return ax;
}

static void do_save(CPU *cpu)
{
    uint8_t *name = cpu->mem + at(NAME_SEG, NAME_OFF), old_name[NAME_SIZE];
    uint8_t *flag = cpu->mem + at(DGROUP, D_UNSAVED), old_flag = *flag;
    if (g.asked_no != g.planet_no) {
        finish(SAVE_FAIL_OTHER_PLANET, 0, 0);
        return;
    }
    g.data = (uint8_t *)malloc(PLA_FILE_SIZE);
    if (!g.data) {
        finish(SAVE_FAIL_WRITE, 0, 0);
        return;
    }
    /* The game stores the name even when the save fails. */
    memcpy(old_name, name, sizeof old_name);
    g.result = SAVE_FAIL_WRITE;
    int ok = call_guest(cpu, THUNK_SAVE, 1, GUEST_CMD_SAVE_PLANET) != 0 &&
             g.published;
    memcpy(name, old_name, sizeof old_name);
    if (!ok || (g.flags & SAVE_KEEP_UNSAVED)) *flag = old_flag;
    if (ok) {
        PlaMeta meta;
        if (pla_read_meta(g.data, PLA_FILE_SIZE, &meta))
            guest_cp437_to_utf8(meta.name, g.planet, sizeof g.planet);
        g.time_utc = (int64_t)time(NULL);
        g.any = progress_now(cpu);
        if (!(g.flags & SAVE_KEEP_UNSAVED)) {
            g.player = g.any;
            used_file(g.path);
        }
    }
    finish(ok ? SAVE_OK : g.result, 0, 0);
}

static void do_load(CPU *cpu)
{
    uint8_t *name = cpu->mem + at(NAME_SEG, NAME_OFF), old_name[NAME_SIZE];
    uint8_t *flag = cpu->mem + at(DGROUP, D_UNSAVED);
    size_t size = 0;
    errno = 0;
    g.data = pla_file_read(g.path, &size);
    if (g.data && save_read_fault()) { free(g.data); g.data = NULL; }
    if (!g.data) {
        int err = errno;
        if (err != ENOENT) save_read_problem(g.path, err, g.why, sizeof g.why);
        errno = err;
        finish(errno == ENOENT ? SAVE_FAIL_NOT_FOUND :
               errno == EBUSY ? SAVE_FAIL_BUSY : SAVE_FAIL_READ, 0, 0);
        return;
    }
    PlaMeta meta;
    unsigned errors = pla_load_check(g.data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size,
                                     &meta);   /* old downloads can be padded */
    guest_cp437_to_utf8(meta.name, g.planet, sizeof g.planet);
    if (errors) {
        finish(SAVE_FAIL_BAD_FILE, errors, 0);
        return;
    }
    if (!(g.flags & SAVE_DISCARD_UNSAVED) && save_service_unsaved(cpu)) {
        finish(SAVE_FAIL_UNSAVED, 0, 0);
        return;
    }
    memcpy(old_name, name, sizeof old_name);
    int ok = call_guest(cpu, THUNK_LOAD, 2, GUEST_CMD_LOAD_PLANET) != 0 &&
             g.pos == PLA_FILE_SIZE;
    if (!ok && !g.opened) {                 /* the planet was not touched */
        memcpy(name, old_name, sizeof old_name);
        /* The game asked its question, and it was not answered. */
        finish((g.flags & SAVE_ASK_PROTECTION) && !cpu->mem[at(DGROUP, D_ANSWERED)] ?
               SAVE_FAIL_CANCELLED : SAVE_FAIL_READ, 0, 0);
        return;
    }
    /* No current file: Save Planet asks for a name, so it cannot overwrite the
     * loaded file or the previous planet's by accident. */
    name[0] = 0;
    g.file[0] = 0;
    *flag = 0;
    g.planet_no++;
    if (ok) {
        g.player = g.any = progress_now(cpu);
        save_service_report_copies(g.path);
        used_file(g.path);
    } else wr16(cpu, at(DGROUP, D_PLANET), 0);    /* do not run half a planet */
    finish(ok ? SAVE_OK : SAVE_FAIL_READ, 0, !ok);
}

static int run(void *user, CPU *cpu)
{
    SaveTicket id = g.id;
    (void)user;
    if (g.op == SAVE_OP_SAVE) do_save(cpu);
    else do_load(cpu);
    free(g.data);
    g.data = NULL;
    return g.done[id % SAVE_HISTORY].out.result != SAVE_OK;
}

int save_service_save_now(CPU *cpu, const SaveRequest *req, SaveOutcome *out)
{
    settle();
    if (!SAVE_TXN_SUPPORTED || !req || req->op != SAVE_OP_SAVE || !req->path ||
        !req->path[0] || strlen(req->path) >= sizeof g.path) return 0;
    if (g.id && (!(g.flags & SAVE_KEEP_UNSAVED) || save_service_cancel(g.id) != 0))
        return 0;
    if (!++g.last_id) g.last_id = 1;
    SaveTicket id = g.id = g.last_id;
    g.op = SAVE_OP_SAVE;
    g.flags = req->flags;
    g.asked_no = g.planet_no;
    strcpy(g.path, req->path);
    CPU saved = *cpu;
    cpu->ds = DGROUP;
    cpu->flags &= ~FLAG_DF;
    if (planet_running(cpu)) (void)run(NULL, cpu);
    else finish(SAVE_FAIL_NO_PLANET, 0, 0);
    int halted = cpu->halted;
    *cpu = saved;
    cpu->halted = halted;
    if (out) *out = g.done[id % SAVE_HISTORY].out;
    return 1;
}

/* ---- what the game sees during the call --------------------------------- */

/* Log the first time each hook does something.  The quick_slots playtest fails
 * when one never does, because a function missing from g_hooked_fns is silent. */
static void fired(int watching, const char *fn)
{
    if (!trace_enabled()) return;
    for (int i = 0; i < 16; i++) {
        const char **s = &g.seen[watching][i];
        if (*s && strcmp(*s, fn)) continue;
        if (!*s) trace_log("[SERVICE] hook %s %s\n", watching ? "watch" : "answer", fn);
        *s = fn;
        return;
    }
}

/* Return from a far function without running it. */
static int skip(CPU *cpu, uint16_t ax)
{
    cpu->sp = (uint16_t)(cpu->sp + 4);
    cpu->ax = ax;
    return 1;
}

/* Nobody may be watching a host save, so unlike the player's own it does not
 * replace a file that could not be backed up. */
static int backup_old(const char *path)
{
    char err[HOST_PATH_MAX + 300];
    if (!save_backup_enabled()) return 1;
    if (save_backup_make(path, sim_runtime_game_dir(), &g.backup, err, sizeof err)) {
        fprintf(stderr, "[SAVE] backup '%s' -> '%s'\n", path, g.backup.path);
        return 1;
    }
    fprintf(stderr, "[SAVE] no backup of '%s': %s\n", path, err);
    g.result = SAVE_FAIL_BACKUP;
    return 0;
}

static int publish_file(void)
{
    errno = 0;
    SaveTxn *t = save_txn_begin(g.path, sim_runtime_game_dir(), 1,
                                g.flags & SAVE_NO_BACKUP ? NULL : backup_old);
    if (!t) {
        char dir[HOST_PATH_MAX];
        g.result = errno == EPERM ? SAVE_FAIL_REFUSED :
                   errno == EBUSY ? SAVE_FAIL_BUSY :
                   host_path_dir(g.path, dir, sizeof dir) &&
                   host_path_kind(dir) != HOST_PATH_DIR ? SAVE_FAIL_NO_FOLDER
                                                        : SAVE_FAIL_NOT_WRITABLE;
        return 0;
    }
    errno = 0;
    if (!save_txn_write(t, g.data, PLA_FILE_SIZE) && errno == EBUSY &&
        g.result != SAVE_FAIL_BACKUP) g.result = SAVE_FAIL_BUSY;
    g.published = save_txn_end(t) == SAVE_TXN_PUBLISHED;
    return g.published;
}

/* Everything the game wanted to write is here: put it on disk.  Whoever asked
 * for the save reports a failure, so the error page stays closed. */
static int publish(void)
{
    host_error_mute(1);
    int ok = publish_file();
    host_error_mute(0);
    return ok;
}

/* read or write(fd, far pointer, count).  The writer checks only for -1. */
static uint16_t transfer(CPU *cpu, int write)
{
    uint32_t a = at(stack_word(cpu, 4), stack_word(cpu, 3));
    uint32_t n = stack_word(cpu, 5);
    if (n > PLA_FILE_SIZE - g.pos || a + n > MEM_SIZE) return 0xFFFF;
    if (write) memcpy(g.data + g.pos, cpu->mem + a, n);
    else memcpy(cpu->mem + a, g.data + g.pos, n);
    g.pos += n;
    if (write && n && g.pos == PLA_FILE_SIZE && !publish()) return 0xFFFF;
    return (uint16_t)n;
}

static int answer(CPU *cpu, const char *fn)
{
    int saving = g.op == SAVE_OP_SAVE;
    if (!strcmp(fn, "ovl24_2E937")) {           /* file dialog */
        uint32_t a = at(stack_word(cpu, 3), stack_word(cpu, 2));
        memcpy(cpu->mem + a, FAKE_NAME, sizeof FAKE_NAME);
        return skip(cpu, 1);
    }
    if (!strcmp(fn, "fn_254DA")) {              /* open(name, mode) */
        /* Without O_CREAT this only asks whether the file exists; saying no
         * avoids the overwrite question. */
        if (saving && !(stack_word(cpu, 4) & 0x100)) return skip(cpu, 0xFFFF);
        g.opened = 1;
        return skip(cpu, FAKE_FD);
    }
    if (!strcmp(fn, "fn_2578A")) return saving ? skip(cpu, transfer(cpu, 1)) : 0;
    if (!strcmp(fn, "fn_2568C")) return saving ? 0 : skip(cpu, transfer(cpu, 0));
    if (!strcmp(fn, "fn_25426") ||              /* close */
        !strcmp(fn, "fn_26666") ||              /* delete a failed save */
        !strcmp(fn, "fn_1A821") ||              /* "Saved correctly" */
        !strcmp(fn, "fn_1A80D"))                /* error message */
        return skip(cpu, 0);
    if (!strcmp(fn, "fn_1AB70"))                /* 1: discard the changes */
        return skip(cpu, stack_word(cpu, 2) == D_UNSAVED_TEXT);
    if (!strcmp(fn, "fn_1676C") && !cpu->mem[at(DGROUP, D_ANSWERED)] &&
        !(g.flags & SAVE_ASK_PROTECTION))
        return skip(cpu, 1);                    /* copy protection */
    return 0;
}

/* Is this the message shown after a save?  Compare with the text in memory,
 * which may be translated. */
static int is_saved_message(CPU *cpu)
{
    const char *want = (const char *)cpu->mem + at(DGROUP, D_SAVED_FORMAT) + 2;
    const char *text = (const char *)cpu->mem +
                       at(stack_word(cpu, 3), stack_word(cpu, 2));
    size_t n = strlen(want), len = strlen(text);
    return n && len >= n && !strcmp(text + len - n, want);
}

/* The game remembers the name the file dialog gave it, which stands for a host
 * path.  Names typed in the game's own picker are not resolved. */
static void remember_file(CPU *cpu, int loaded)
{
    const char *name = (const char *)cpu->mem + at(NAME_SEG, NAME_OFF);
    if (!file_dialog_lookup_mapping(name, NULL, g.file, sizeof g.file))
        g.file[0] = 0;
    if (loaded && g.file[0] && !strcmp(g.file, g.opening)) g.file_stat = g.opening_stat;
    else if (g.file[0]) (void)host_stat(g.file, &g.file_stat);
    g.opening[0] = 0;
    if (trace_enabled()) trace_log("[SERVICE] file '%s'\n", g.file);
    used_file(g.file);
}

const char *save_service_current_file(void) { return g.file; }
unsigned save_service_player_saves(void) { return g.saves; }
const char *save_service_player_saved(void) { return g.saved; }

SaveFileChange save_service_file_change(void)
{
    HostStat now;
    if (!g.file[0]) return SAVE_FILE_SAME;
    if (!host_stat(g.file, &now)) return SAVE_FILE_GONE;
    return now.kind == g.file_stat.kind && now.size == g.file_stat.size &&
           now.mtime == g.file_stat.mtime ? SAVE_FILE_SAME : SAVE_FILE_CHANGED;
}

void save_service_opening(const char *path)
{
    snprintf(g.opening, sizeof g.opening, "%s", path);
    (void)host_stat(path, &g.opening_stat);
}

void save_service_report_copies(const char *path)
{
    char text[2300];
    SaveCopyKind kind = save_copy_notice(path, text, sizeof text);
    if (!kind) return;
    fprintf(stderr, "[SAVE] %s\n", text);
    host_error_report(kind == SAVE_COPY_CONFLICT ? HOST_ERR_SYNC_COPY
                                                 : HOST_ERR_SYNC_MAYBE,
                      path, "%s", text);
}

/* Follow the player's own saves, loads and new planets. */
static void watch(CPU *cpu, const char *fn)
{
    if (!strcmp(fn, "fn_1A821")) {
        if (stack_word(cpu, 1) == CS_SAVE_LOAD && is_saved_message(cpu)) {
            g.saves++;
            g.player = g.any = progress_now(cpu);
            fired(1, fn);
            remember_file(cpu, 0);
            memcpy(g.saved, g.file, sizeof g.saved);
        }
    } else if (!strcmp(fn, "fn_094B3")) {
        /* The reader clears the old planet, and after a good load the event
         * loop refreshes again. */
        if (stack_word(cpu, 1) == CS_SAVE_LOAD || stack_word(cpu, 1) == CS_EVENT_LOOP) {
            g.planet_no++;
            g.file[0] = 0;                      /* the old planet's */
        }
        if (stack_word(cpu, 1) == CS_EVENT_LOOP) {
            g.player = g.any = progress_now(cpu);
            fired(1, fn);
            remember_file(cpu, 1);
        }
    } else if (!strcmp(fn, "fn_03D4C")) {
        /* Every other caller is a planet entering a new age. */
        uint16_t cs = stack_word(cpu, 1);
        if (cs != CS_FILE_MENU && cs != CS_NEW_PLANET) return;
        g.new_planet = 1;
        g.planet_no++;
        g.file[0] = 0;              /* now, or closing could overwrite it */
        if (trace_enabled()) trace_log("[SERVICE] new planet\n");
        fired(1, fn);
    } else if (g.new_planet && !strcmp(fn, "fn_04CA4")) {
        if (stack_word(cpu, 1) != CS_MAIN_LOOP || !planet_running(cpu)) return;
        g.new_planet = 0;
        g.player = progress_now(cpu);
        g.any.known = 0;                        /* nothing on disk yet */
        fired(1, fn);
    }
}

void save_service_on_quit(void (*fn)(CPU *cpu)) { g_on_quit = fn; }

int save_service_guest_enter(CPU *cpu, const char *fn)
{
    if (!g.running) {
        if (g_on_quit && !strcmp(fn, "fn_0C629") &&
            stack_word(cpu, 1) == CS_EVENT_LOOP) g_on_quit(cpu);
        if (fn[0] == 'f' && fn[3] <= '1') watch(cpu, fn);
        return 0;
    }
    if (stack_word(cpu, 1) != CS_SAVE_LOAD || !answer(cpu, fn)) return 0;
    fired(0, fn);
    return 1;
}

void save_service_reset(void)
{
    free(g.data);
    memset(&g, 0, sizeof g);
}
