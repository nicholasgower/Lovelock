/*
 * page_guide.h - the Guide page of the F9 menu (issue #22).
 *
 * One list with a section for each guide feature.  A feature adds a GuideSection
 * and needs no page of its own.
 */
#ifndef LOVELOCK_PAGE_GUIDE_H
#define LOVELOCK_PAGE_GUIDE_H

#include "guide_panel.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_GUIDE "guide"
#define GUIDE_SECTIONS 4

typedef struct GuideRow {
    const char *label;
    const char *help;           /* shown while the row is selected */
    GuideMark mark;
    int action;                 /* Enter or a click does something */
} GuideRow;

typedef struct GuideSection {
    const char *(*title)(void *user);
    int (*count)(void *user);                           /* at least 1 */
    void (*row)(void *user, int i, GuideRow *out);      /* *out is zeroed */
    void (*activate)(void *user, int i);
    void *user;
} GuideSection;

int guide_page_init(HostPages *pages);
int guide_page_add(const GuideSection *section);        /* copied; 0 or -1 */

/* For tests.  Rows count the section titles too; positions are client px. */
int guide_page_rows(void);
int guide_page_selected(void);
const char *guide_page_label(int row);
int guide_page_row_rect(int row, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_GUIDE_H */
