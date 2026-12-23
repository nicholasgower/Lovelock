/*
 * reference_entries.h - the topics of the in-game reference (issue #23) and
 * their search.  page_reference.c shows them.
 *
 * Every topic is one row of the table in reference_entries.c.  The text is
 * original: never copy or closely rewrite the manual, the game's own Help or a
 * website.  A statement about the game needs evidence in docs/ or the lifted
 * code, named in the source field; leave out what is not known.
 */
#ifndef LOVELOCK_REFERENCE_ENTRIES_H
#define LOVELOCK_REFERENCE_ENTRIES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum HostReferenceCategory {
    HOST_REF_LOVELOCK = 0,
    HOST_REF_SAVES,
    HOST_REF_PICTURE_SOUND,
    HOST_REF_PLAYING,
    HOST_REF_PLANET,
    HOST_REF_LIFE,
    HOST_REF_PACKS,             /* topics of extension packs */
    HOST_REF_CATEGORIES
} HostReferenceCategory;

typedef struct HostReferenceEntry {
    /* Unique and permanent: [a-z0-9_].  Text keys are "reference.<id>.title"
     * and "reference.<id>.body", so other features can link to a topic. */
    const char *id;
    HostReferenceCategory category;
    const char *title;          /* English, short enough for the topic list */
    /* English.  {action_id} becomes the action's current shortcut; keep it in
     * parentheses, because it reads "no shortcut" when unbound. */
    const char *body;
    const char *words;          /* extra search words, may be "" */
    /* Host actions this describes, separated by spaces, or NULL.  Their
     * shortcuts are shown above the text. */
    const char *actions;
    const char *source;         /* evidence; not shown */
} HostReferenceEntry;

#define HOST_REFERENCE_OWN_MAX 96       /* topics in the table */
#define HOST_REFERENCE_EXTRA_MAX 320    /* topics added while running */
#define HOST_REFERENCE_MAX (HOST_REFERENCE_OWN_MAX + HOST_REFERENCE_EXTRA_MAX)
#define HOST_REFERENCE_BODY_MAX 1536    /* expanded body, bytes */

int host_reference_count(void);
const HostReferenceEntry *host_reference_entry(int index); /* NULL if out of range */
int host_reference_find(const char *id);                   /* -1 if none */

/* Topics from outside, listed after the table and replacing earlier ones.  Their
 * text is shown as it is, without host_text().  list must stay valid until the next
 * call.  The revision changes with every call: an index may then mean another topic. */
void host_reference_set_extra(const HostReferenceEntry *list, int n);
unsigned host_reference_revision(void);

/* Text as shown to the player. */
const char *host_reference_category(HostReferenceCategory c);
const char *host_reference_title(int index);
const char *host_reference_body(int index, char *out, size_t outsz);

/* Topics that contain every word of query, ignoring ASCII case, with title
 * matches first.  An empty query gives all topics in table order.  Returns how
 * many indices were stored in out. */
int host_reference_search(const char *query, int *out, int cap);

/* Does a topic describe this host action? */
int host_reference_describes(const char *action);
/* The id of a registered host action no topic describes, or NULL. */
const char *host_reference_missing_action(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_REFERENCE_ENTRIES_H */
