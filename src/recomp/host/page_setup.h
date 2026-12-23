/*
 * page_setup.h - first-run setup for a copy started without a launcher
 * (issue #21): choose the SimEarth folder, see which files are missing or
 * damaged, choose where saves go, optionally copy old saves, then play.
 *
 * It runs in the pre-boot window (host/preboot.h) and touches no files itself.
 * Every folder is UTF-8 here; the callbacks convert and do the work, so tests
 * can replace them.
 */
#ifndef LOVELOCK_PAGE_SETUP_H
#define LOVELOCK_PAGE_SETUP_H

#include "game_files.h"
#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_SETUP "setup"
#define PAGE_SETUP_PATH 1024

typedef enum PageSetupFile {
    PAGE_SETUP_UNKNOWN = 0,
    PAGE_SETUP_FOUND,
    PAGE_SETUP_MISSING,
    PAGE_SETUP_DAMAGED
} PageSetupFile;

/* In the order of LOVELOCK_GAME_FILES. */
#define PAGE_SETUP_FILES 10

typedef enum PageSetupFolder {
    PAGE_SETUP_PICK_GAME = 0,
    PAGE_SETUP_PICK_DATA,
    PAGE_SETUP_PICK_SAVES
} PageSetupFolder;

/* msg is UTF-8, shown in the page, and may be left empty. */
typedef struct PageSetupHost {
    void *user;
    /* Ask for a folder.  1 = chosen, 0 = cancelled, -1 = failed. */
    int (*choose)(void *user, PageSetupFolder what, const char *initial,
                  char *out, size_t outsz, char *msg, size_t msgsz);
    /* Fill in every file.  Returns 1 if the game can start from the folder. */
    int (*check)(void *user, const char *game, PageSetupFile *files,
                 char *msg, size_t msgsz);
    /* Where saves should go unless the player says otherwise. */
    void (*suggest_data)(void *user, const char *game, char *out, size_t outsz);
    /* What copying the saves would do.  Returns how many would be copied. */
    int (*scan_saves)(void *user, const char *saves, const char *data,
                      char *msg, size_t msgsz);
    /* Do it: nothing is written before this.  saves may be "".  Returns 1, or 0
     * to stay in setup. */
    int (*finish)(void *user, const char *game, const char *data,
                  const char *saves, char *msg, size_t msgsz);
    void (*log)(void *user, const char *line);
} PageSetupHost;

typedef struct PageSetup {
    PageSetupHost host;
    HostPages *pages;
    char skip_hint[1400];       /* how to do without this page */
    const char *data_fixed;     /* why the save folder cannot change, or NULL */
    int only_saves;             /* the game folder is known: second screen only */
    char why[PAGE_SETUP_PATH + 512];    /* then: why it is asked */
    char old_note[2 * PAGE_SETUP_PATH + 256];   /* and which saves are there, or "" */
    char old_folder[PAGE_SETUP_PATH];   /* where Copy old saves starts, or "" */
    int screen;                 /* 0 = game folder, 1 = saves */
    char game[PAGE_SETUP_PATH], data[PAGE_SETUP_PATH], saves[PAGE_SETUP_PATH];
    HwTextField field;          /* over game or data */
    PageSetupFile file[PAGE_SETUP_FILES];
    int usable;                 /* the game folder passed the check */
    int data_edited;
    int stale;                  /* ticks until a typed folder is looked at */
    int focus, hover;
    int busy;                   /* a folder window is open */
    int done;                   /* finished, as opposed to cancelled */
    char status[512], save_note[512];
    int status_is_error;
} PageSetup;

/* prefs is the settings file shown in the hint; "" if there is none.  data is a
 * save folder fixed by data_fixed (a short reason), else both are NULL.
 * Returns 0, or -1. */
int page_setup_init(PageSetup *ps, const PageSetupHost *host, HostPages *pages,
                    const char *prefs, const char *data, const char *data_fixed);
/* Ask only for the save folder; before page_setup_open().  game is the game folder.
 * The other texts are described in PageSetup. */
void page_setup_only_saves(PageSetup *ps, const char *game, const char *why,
                           const char *old_note, const char *old_folder);
void page_setup_open(PageSetup *ps);

/* For preboot_set_tick() and preboot_set_drop().  A dropped path must be a
 * folder, or on the page for saves also a save. */
void page_setup_tick(void *page);
void page_setup_drop(PageSetup *ps, const char *folder);

/* Buttons, for tests. */
typedef enum PageSetupItem {
    PAGE_SETUP_FIELD = 0,
    PAGE_SETUP_CHOOSE,
    PAGE_SETUP_SAVES,
    PAGE_SETUP_NO_SAVES,
    PAGE_SETUP_QUIT,
    PAGE_SETUP_BACK,
    PAGE_SETUP_NEXT,            /* Start on the second screen */
    PAGE_SETUP_ITEMS
} PageSetupItem;
/* 0 if it is not shown. */
int page_setup_item_rect(const PageSetup *ps, HwView v, PageSetupItem item,
                         HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_SETUP_H */
