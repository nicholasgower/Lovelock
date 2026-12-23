/*
 * page_saves.h - the save manager in the F9 menu (issue #34).
 *
 * Shows save_catalog.h with a tab for each kind, search, sorting, a list and a
 * grid.  Files are changed only through save_files.h, and a planet is loaded only
 * through the host's load(), which runs the game's own reader.
 * See docs/SAVE_MANAGER.md.
 */
#ifndef LOVELOCK_PAGE_SAVES_H
#define LOVELOCK_PAGE_SAVES_H

#include "host_pages.h"
#include "save_catalog.h"
#include "save_files.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_SAVES "saves"

typedef struct HostSavesHost {
    void *user;
    const char *game_dir;           /* never written to; must outlive the page */
    /* The file being played, or "". */
    const char *(*current_file)(void *user);
    /* Load a planet, asking about unsaved progress.  Called just before every page
     * closes.  Failures are reported to the player by the callee. */
    void (*load)(void *user, const char *path, const char *label);
    /* Show a file (absolute path) in the file manager.  Returns 0, or -1 with a
     * message.  NULL hides the button's effect behind an explanation. */
    int (*reveal)(void *user, const char *path, char *err, size_t err_n);
    SaveTrashFn trash;              /* NULL = this system has none */
    void *trash_user;
    void (*log)(void *user, const char *line);
} HostSavesHost;

/* Tab order.  Import and export (#39) belong between SAVES_REVEAL and
 * SAVES_CLOSE: one button each, acting on the selected file or this folder. */
typedef enum SavesArea {
    SAVES_LIST = 0,
    SAVES_TABS,
    SAVES_SEARCH,
    SAVES_SORT,
    SAVES_VIEW,
    SAVES_LOAD,
    SAVES_COPY,                 /* Restore in the Backups tab */
    SAVES_RENAME,               /* Clean up in the Autosaves and Backups tabs */
    SAVES_TRASH,
    SAVES_REVEAL,
    SAVES_CLOSE,
    SAVES_AREAS
} SavesArea;

/* The question on top of the page. */
typedef enum SavesAsk {
    SAVES_ASK_NOTHING = 0,
    SAVES_ASK_NAME,
    SAVES_ASK_TRASH,
    SAVES_ASK_DELETE,           /* no trash: delete for good? */
    SAVES_ASK_RESTORE,          /* where to? */
    SAVES_ASK_CLEAN,            /* remove these old files? */
    SAVES_ASK_CLEAN_NONE        /* says why there is nothing to remove */
} SavesAsk;

/* Returns 0, or -1 like host_pages_register(). */
int host_saves_register(HostPages *pages, const HostSavesHost *host);

/* Reads a few files at a time while the page is open.  Call from the UI poll. */
void host_saves_poll(void);

/* ---- for tests; positions are client px ---------------------------------- */
int host_saves_count(void);                     /* files shown */
const SaveEntry *host_saves_row(int row);
const SaveEntry *host_saves_selected(void);     /* NULL if none */
SaveKind host_saves_tab(void);
int host_saves_grid(void);
SavesAsk host_saves_asking(void);
const char *host_saves_message(void);
/* 0 if not visible. */
int host_saves_row_rect(int row, HwRect *out);
int host_saves_tab_rect(SaveKind kind, HwRect *out);
int host_saves_area_rect(SavesArea area, HwRect *out);
/* 0 Cancel, 1 the action, 2 Restore's New file. */
int host_saves_answer_rect(int answer, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_SAVES_H */
