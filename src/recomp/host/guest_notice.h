/*
 * guest_notice.h - what the game is about to tell the player (issue #55).
 *
 * Decodes the arguments of the guest functions that show a notice, at their
 * entry.  Reads guest RAM only: it never writes, never runs guest code and does
 * not care whether the notice will be shown (Options > Messages).  Only notices
 * whose meaning is confirmed are decoded; docs/EVENT_LOG.md lists them.
 */
#ifndef LOVELOCK_GUEST_NOTICE_H
#define LOVELOCK_GUEST_NOTICE_H

#include "guest_state.h"

/* Filter order on the event log page. */
typedef enum GuestNoticeKind {
    GUEST_NOTICE_STORY = 0,     /* pages and boxes about life and civilization */
    GUEST_NOTICE_ALERT,         /* one-line warnings of the game's advisor */
    GUEST_NOTICE_WAR,           /* a war begins or ends */
    GUEST_NOTICE_MAP,           /* an event starts in a map cell */
    GUEST_NOTICE_KINDS
} GuestNoticeKind;

typedef struct GuestNotice {
    GuestNoticeKind kind;
    /* Same kind and id = same notice.  Stories: page number, or DGROUP offset of
     * the box text (0x40 and up).  Alerts: notice number.  Map: event type. */
    uint16_t id;
    /* The game raises it again for as long as its cause lasts. */
    int repeats;
    GuestState when;            /* the planet and its date at that moment */
    char text[128];             /* the game's wording, UTF-8, one line; "" if unreadable */
    char detail[480];           /* rest of a story page, or "" */
} GuestNotice;

/* fn is the guest function being entered, with ss:sp at its return address.
 * Returns 1 with *out filled, or 0 if this is not a confirmed notice. */
int guest_notice_decode(const uint8_t *mem, size_t mem_size, const char *fn,
                        uint16_t ss, uint16_t sp, GuestNotice *out);

/* The game shows a box only for some wars, so they are read from its flags.  Call
 * at each step until it returns 0.  *wars is the caller's; set it to -1 when the
 * planet changes, so that a war that was already on is no news. */
int guest_notice_war(const uint8_t *mem, size_t mem_size, int *wars, GuestNotice *out);

#endif /* LOVELOCK_GUEST_NOTICE_H */
