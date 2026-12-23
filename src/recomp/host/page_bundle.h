/*
 * page_bundle.h - the "Import and export" page (issue #39).
 *
 * It first lists the planets that can go into a bundle.  After Import has read one,
 * it lists what is in it and what will happen to each file; nothing is copied before
 * the player says so.  See docs/SAVE_BUNDLES.md.
 *
 * To open it from elsewhere: host_pages_open(pages, HOST_PAGE_BUNDLE).
 */
#ifndef LOVELOCK_HOST_PAGE_BUNDLE_H
#define LOVELOCK_HOST_PAGE_BUNDLE_H

#include "host_pages.h"
#include "host_path.h"
#include "save_bundle.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_BUNDLE "bundle"

/* Tab order. */
typedef enum BundleArea {
    BUNDLE_LIST = 0,
    BUNDLE_OPTION,              /* export: with backups; import: if a name is taken */
    BUNDLE_ALL,                 /* choose all or none */
    BUNDLE_GO,                  /* Export... or Import */
    BUNDLE_OTHER,               /* Import from file... or Cancel */
    BUNDLE_CLOSE,
    BUNDLE_AREAS
} BundleArea;

typedef struct BundleHost {
    void *user;
    const char *game_dir;
    /* Ask for a file name: 1 with a full path in out, 0 if cancelled, or -1 with a
     * reason in err.  suggest is a file name, or NULL to open a file. */
    int (*choose)(void *user, const char *suggest, char *out, size_t n,
                  char *err, size_t err_n);
    void (*log)(void *user, const char *line);
} BundleHost;

/* Register the page.  Returns 0, or -1 like host_pages_register(). */
int bundle_page_init(HostPages *pages, const BundleHost *host);

/* Does what was asked for: file windows and copying.  Call from the UI poll. */
void bundle_page_poll(void);

/* For tests; rects are client px and the functions return 0 if not visible. */
int bundle_page_importing(void);
const SaveBundle *bundle_page_items(void);
const char *bundle_page_message(void);
int bundle_page_row_rect(int row, HwRect *out);
int bundle_page_button_rect(int area, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PAGE_BUNDLE_H */
