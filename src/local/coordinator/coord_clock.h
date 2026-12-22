#ifndef COORD_CLOCK_H
#define COORD_CLOCK_H

/* The time with no server (docs/coordinator.md "The clock"): UTC, set from
 * a time server and carried on by the uptime between its answers. Local
 * time is coord_tz.h's. Net task only.
 *
 * SNTP (RFC 4330) with our own small client: lwIP's takes any server's
 * word and then waits an hour, so a router that has just started and has
 * no time yet would leave the bridge without one. The packets are built and
 * checked here, the network is in coord_port.c.
 *
 * Hardware independent; host test tests/host/test_coord.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void coord_clock_reset(void);
/* False, changing nothing, for a time before this was written. */
#define COORD_CLOCK_MIN 1796083200u /* 2026-12-01 */
bool coord_clock_set(uint32_t unix_s, uint32_t now_ms);
/* False until it was set. To be called at least every 49 days, when the
 * uptime in ms wraps; the net task does each minute. */
bool coord_clock_get(uint32_t now_ms, uint32_t *unix_s);

#define COORD_SNTP_LEN   48u
#define COORD_SNTP_NONCE 8u
/* A client's request. The nonce stands where its time would: the server
 * returns it, so an answer to it cannot be made up by someone who did not
 * see the request, and the bridge's own time is not sent. */
void coord_sntp_request(uint8_t out[COORD_SNTP_LEN], const uint8_t nonce[COORD_SNTP_NONCE]);
/* False if it is not an answer to that request, or the server says it has
 * no time to give (not synchronised, or a refusal). */
bool coord_sntp_reply(const uint8_t *p,
                      size_t         n,
                      const uint8_t  nonce[COORD_SNTP_NONCE],
                      uint32_t      *unix_s);

/* The next request: an hour after an answer (unanswered 0), else 15 s after
 * the last request, doubled each time up to 16 minutes. */
uint32_t coord_sntp_wait_ms(unsigned unanswered);

#endif
