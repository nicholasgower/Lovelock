/*
 * extension_packs.h - folders with extras made by other players (issue #77).
 * The format is described in docs/EXTENSION_PACKS.md.
 *
 * A pack holds data only: reference topics, a shortcut profile, picture settings.
 * Everything in it is untrusted.  A pack is read completely and checked before any
 * of it is used; if something is wrong, all of it is refused with a reason.  Nothing
 * here writes a file, and nothing in a pack can name a file outside its folder.
 */
#ifndef LOVELOCK_EXTENSION_PACKS_H
#define LOVELOCK_EXTENSION_PACKS_H

#include "host_actions.h"
#include "reference_entries.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PACK_FORMAT 1                   /* the newest that can be read */
#define PACK_MANIFEST "pack.ini"

#define PACKS_MAX 20
#define PACK_ID_MAX 32                  /* folder name */
#define PACK_FILE_MAX (64 * 1024)       /* bytes, each file */
#define PACK_PATH_MAX 100               /* path of a file inside the pack */
#define PACK_TOPICS_MAX 16
#define PACK_TOPIC_TEXT_MAX 1200        /* bytes */

/* Capabilities: a pack says which it needs, and gets no others. */
enum { PACK_GUIDE = 1u, PACK_SHORTCUTS = 2u, PACK_PICTURE = 4u };

typedef enum PackState {
    PACK_OK = 0,
    PACK_BAD,                           /* damaged, or not allowed */
    PACK_INCOMPATIBLE                   /* made for a newer Lovelock */
} PackState;

typedef struct PackTopic {
    char id[80], title[96], words[128];
    char body[PACK_TOPIC_TEXT_MAX + 200];
} PackTopic;

typedef struct PackShortcut { char id[32], keys[64]; } PackShortcut;

/* The settings a pack may name.  To allow another, add it to g_picture[]. */
#define PACK_PICTURE_MAX 8

typedef struct Pack {
    char id[PACK_ID_MAX + 1];           /* folder name, "?" for odd characters */
    PackState state;
    char why[256];                      /* unless PACK_OK */
    int on;
    int changed;                        /* was on, but its files are others now */
    /* The rest counts only for PACK_OK. */
    char name[96], version[24], author[96], about[400];
    unsigned caps;
    uint32_t mark;                      /* of the contents */
    int topics;
    PackTopic *topic;
    char profile[HOST_PROFILE_NAME_MAX + 1];
    int shortcuts;
    PackShortcut shortcut[HOST_ACTIONS_MAX];
    int picture[PACK_PICTURE_MAX];      /* by packs_picture_setting(); -1 = not named */
} Pack;

/* folder is absolute UTF-8 and need not exist.  log gets one line for each pack that
 * is on or cannot be used; it may be NULL.  Call after registering the host actions. */
void packs_init(const char *folder, void (*log)(const char *line));
const char *packs_folder(void);

/* The saved list of packs that are on: "name:mark, name:mark", or "none".  A pack is
 * on only while its contents are the ones that the player turned on. */
void packs_set_enabled(const char *list);
/* The same list, with pack index turned on or off. */
void packs_enabled_with(int index, int on, char *out, size_t outsz);

/* Read the folder again.  Topics of packs that are on go to the reference. */
void packs_scan(void);
int packs_count(void);
const Pack *packs_get(int index);       /* sorted by folder name; NULL if out of range */
int packs_left_out(void);               /* there were more than PACKS_MAX */

/* HostUiSettingId of picture entry i, or -1 after the last. */
int packs_picture_setting(int i);

/* Add the pack's shortcuts as a profile and select it; see host_profile_add(). */
int packs_use_shortcuts(int index, char *err, size_t errsz);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_EXTENSION_PACKS_H */
