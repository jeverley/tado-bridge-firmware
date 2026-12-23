#ifndef BRIDGE_PAIRING_H
#define BRIDGE_PAIRING_H

/* A request to open or close the pairing window, from the net task to the
 * radio task: the hand-over, and what can become of it. With a server it is
 * the server's (src/server/pair_request.h, #40). src/radio_pair.c opens or
 * closes the window, with every guard of the button (test channel only, any
 * tado device or a channel-26 build's named device only, airtime budget,
 * identity), and its log uses the same texts. Hardware independent
 * (tests/host/test_pair_remote.c). */

#include "bridge_manage.h" /* enum bridge_pairing_result */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The window length for a duration above 0: dur_s seconds, at most
 * PAIR_WINDOW_MS (src/pair.h). */
uint32_t pair_remote_window_ms(uint32_t dur_s);

/* A short text for the log ("no identity", ...); the button's log lines
 * use the same texts (src/radio_pair.c). */
const char *pair_remote_text(enum bridge_pairing_result rc);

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
bool pair_remote_result(enum bridge_pairing_result *rc, uint32_t *secs);

/* Runner. A request is posted and not yet claimed. */
bool pair_remote_pending(void);
/* Runner. Take the posted request; false if there is none (or it was
 * withdrawn a moment ago). */
bool pair_remote_claim(bool *open, uint32_t *window_ms);
/* Runner. The claimed request's outcome; secs: the window's length
 * (OPENED) or the time it has left (WAS_OPEN), else 0. */
void pair_remote_finish(enum bridge_pairing_result rc, uint32_t secs);

#endif
