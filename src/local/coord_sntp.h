#ifndef COORD_SNTP_H
#define COORD_SNTP_H

/* A time server's packets, for the bridge with no server
 * (docs/coordinator.md "The clock").
 *
 * SNTP (RFC 4330) with our own small client: lwIP's takes any server's
 * word and then waits an hour, so a router that has just started and has
 * no time yet would leave the bridge without one. The packets are built and
 * checked here, the network is in coord_port.c.
 *
 * Hardware independent; host test tests/host/test_coordinator.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
