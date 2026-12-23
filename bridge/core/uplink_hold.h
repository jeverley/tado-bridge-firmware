#ifndef UPLINK_HOLD_H
#define UPLINK_HOLD_H

/* The messages of a new device, held back until the server knows of it (#41
 * review L1, #62 review L-a). The framework's task alone (bridge/core/relay.c;
 * tests/host/test_uplink_hold.c).
 *
 * Why: tanoclo refuses a device's auth request that comes before the
 * bridge's report of that device (src/server/joiner_report.h,
 * docs/server-api.md "Joiner report"), so its messages wait while the
 * report's first copy has not been sent. Which devices wait is the server's
 * rule: held() asks it.
 *
 * How (#62 review L-a): only the held device's messages wait. The board's
 * queue is first in, first out, so a message of a held device at its head is
 * moved aside, into this hold, and those behind it, of other devices, go on
 * at once. A device's messages keep their order: while it has some in the
 * hold, its next ones go into the hold behind them. Every one is held at most
 * UPLINK_HOLD_MS, counted from when it first waited, then it goes whether
 * or not the report went (the server may be silent for up to 93 s per
 * copy, and the auth request then simply comes first, as before #41). If the
 * hold has no room for the next message of a held device, that one waits at
 * the queue's head, and every one behind it with it, again at most
 * UPLINK_HOLD_MS. So none waits more than twice UPLINK_HOLD_MS: once behind a
 * blocked head, once in the hold [I].
 *
 * Without a connection the server's rule holds no device: whatever the hold
 * has goes to deliver() at once, and the server drops it as any other. */

#include "board_interface.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The longest any one uplink is held (#62 review L-a: about 10 s). A
 * report's first copy normally goes within one pass of the 2.04 and is
 * answered within a few milliseconds (capture B, B1) [V]; 10 s covers a
 * slow answer to another joiner's first copy in flight (RFC 7252 resends
 * after 2-3 s and 6-9 s) and is short against the device's CoAP retries
 * of its auth request [I]. */
#define UPLINK_HOLD_MS 10000u
/* Each held message: 2-byte length, 4-byte time it first waited, the
 * device's address, its UDP port, and the CoAP message. */
#define UPLINK_HOLD_ENTRY 24u
/* Room for the largest message, and for a few of the usual ones (a new
 * device's auth request is about 100 bytes [I]). */
#define UPLINK_HOLD_BYTES 1536u
_Static_assert(UPLINK_HOLD_BYTES >= UPLINK_HOLD_ENTRY + BOARD_SEND_MAX, "the largest one fits");

struct uplink_hold {
    uint8_t *buf; /* UPLINK_HOLD_BYTES, borrowed while an uplink is held; else NULL */
    size_t   used;
    bool     head_waits;             /* the queue's head, a held device's, found no room here */
    uint32_t head_t0;                /* since when */
    uint32_t held, released, capped; /* since boot: moved aside; handed on from here or the head */
};

/* How an uplink that was held goes on. */
struct uplink_hold_rel {
    uint32_t held_ms; /* how long it waited */
    bool     capped;  /* UPLINK_HOLD_MS reached while its device was still held */
};

/* The caller's side (bridge/core/relay.c). */
struct uplink_hold_io {
    void *ctx;
    /* The queue's oldest message, false if there is none; it stays queued
     * until pop(), and u->coap in place until the next peek(). */
    bool (*peek)(void *ctx, struct board_uplink *u);
    void (*pop)(void *ctx);
    /* The messages of the device at ipv6 are to wait. */
    bool (*held)(void *ctx, const uint8_t ipv6[16]);
    /* One message goes on: false if it cannot go now (the server's send
     * queue is full); it is then kept where it is, in order, and offered
     * again on the next run. rel: NULL for one that was never held. */
    bool (*deliver)(void *ctx, const struct board_uplink *u, const struct uplink_hold_rel *rel);
    /* A message was moved into the hold (for the log). */
    void (*on_hold)(void *ctx, const struct board_uplink *u);
    /* The hold's memory: asked for when the first message is to be moved
     * aside, given back once none is held. NULL if there is none now: the
     * message then waits at the queue's head, as when the hold is full, and
     * the next run asks again. */
    void *(*borrow)(void *ctx, size_t n);
    void (*give_back)(void *ctx, void *p);
};

/* One pass: first the held messages whose device is no longer held, or that
 * have waited UPLINK_HOLD_MS, in order; then the queue, oldest first, each
 * one handed on, moved aside or (no room aside) left waiting at the head.
 * Stops at the first deliver() that fails. h starts as all zeros. */
void uplink_hold_run(struct uplink_hold *h, const struct uplink_hold_io *io, uint32_t now_ms);

/* Messages in the hold now. */
unsigned uplink_hold_count(const struct uplink_hold *h);

#endif
