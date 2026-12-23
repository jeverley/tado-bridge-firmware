#ifndef PAIR_REMOTE_H
#define PAIR_REMOTE_H

/* A request to open or close the pairing window, from the net task to the
 * radio task: the hand-over, and what can become of it. With a server it is
 * the server's (src/server/pair_request.h, #40). src/radio_pair.c opens or
 * closes the window, with every guard of the button (test channel only, any
 * tado device or a channel-26 build's named device only, airtime budget,
 * identity), and its log uses the same texts. Hardware independent
 * (tests/host/test_pair_remote.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Outcomes of one request, each with its CoAP code (pair_request_code()).
 * Success is 2.05, as the stock bridge answers tanoclo's request, opening
 * and closing alike (P8.2 capture B, #55: ACK 2.05, option 12 = 2a, no
 * payload) [V]; what stock answers when it refuses is not known [I]. */
enum pair_remote_rc {
    PAIR_REMOTE_FORWARD,     /* checks passed: for the radio task (never answered as such) */
    PAIR_REMOTE_OPENED,      /* 2.05: a window opened */
    PAIR_REMOTE_WAS_OPEN,    /* 2.05: a window was open already; left as it is */
    PAIR_REMOTE_CLOSED,      /* 2.05: the open window closed */
    PAIR_REMOTE_WAS_CLOSED,  /* 2.05: no window was open */
    PAIR_REMOTE_NOT_OURS,    /* 4.04: the path names another serial */
    PAIR_REMOTE_METHOD,      /* 4.05: not a POST */
    PAIR_REMOTE_MALFORMED,   /* 4.00: no well-formed duration */
    PAIR_REMOTE_RX_ONLY,     /* 5.01: receive-only image (RADIO_TX_ALLOWED 0) */
    PAIR_REMOTE_SELF_TARGET, /* 5.01: a channel-26 build's named device is the bridge itself */
    PAIR_REMOTE_NO_FLASH,    /* 5.03: flash not ready at boot */
    PAIR_REMOTE_NO_IDENTITY, /* 5.03 */
    PAIR_REMOTE_RADIO,       /* 5.03: radio not ready to transmit */
    PAIR_REMOTE_QUEUED,      /* 5.03: frames of the last window still queued */
    PAIR_REMOTE_NETWORK,     /* 5.03: a network record exists but is not in use */
    PAIR_REMOTE_OPEN_FAILED, /* 5.03: key, random numbers or target refused */
    PAIR_REMOTE_NO_RADIO,    /* 5.03: the radio task did not take it in time */
    PAIR_REMOTE_RC_COUNT,
};

/* The window length for a duration above 0: dur_s seconds, at most
 * PAIR_WINDOW_MS (src/pair.h). */
uint32_t pair_remote_window_ms(uint32_t dur_s);

/* A short text for the log ("no identity", ...); the button's log lines
 * use the same texts (src/radio_pair.c). */
const char *pair_remote_text(enum pair_remote_rc rc);

/* --- Hand-over, net task (poster) to radio task (runner) -------------------- */
/* One request at a time, four states:
 *   empty -> posted      pair_remote_post(), poster
 *   posted -> claimed    pair_remote_claim(), runner: it acts on it
 *   posted -> empty      pair_remote_withdraw(), poster: it is never acted on
 *   claimed -> done      pair_remote_finish(), runner
 *   done -> empty        pair_remote_result(), poster
 * The two changes out of "posted" are compare-and-swap, so exactly one
 * wins (as src/handoff.c). No lock and no critical section: the radio
 * task's ACK interrupt is never masked. The poster never waits. */

/* Poster. False if the slot is not empty. */
bool pair_remote_post(bool open, uint32_t window_ms);
/* Poster. True if the request was still unclaimed and is now withdrawn. */
bool pair_remote_withdraw(void);
/* Poster. The runner's outcome, once; the slot is then empty. */
bool pair_remote_result(enum pair_remote_rc *rc, uint32_t *secs);

/* Runner. A request is posted and not yet claimed. */
bool pair_remote_pending(void);
/* Runner. Take the posted request; false if there is none (or it was
 * withdrawn a moment ago). */
bool pair_remote_claim(bool *open, uint32_t *window_ms);
/* Runner. The claimed request's outcome; secs: the window's length
 * (OPENED) or the time it has left (WAS_OPEN), else 0. */
void pair_remote_finish(enum pair_remote_rc rc, uint32_t secs);

#endif
