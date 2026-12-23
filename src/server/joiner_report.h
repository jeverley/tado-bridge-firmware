#ifndef JOINER_REPORT_H
#define JOINER_REPORT_H

/* The joiner report (#41; owner decision 2026-11-20, docs/open-questions.md
 * row 28a): after a device has taken the network key (the target's 2.04
 * to d/pair, LINK_RX_PAIRED, src/pair.h), the bridge tells the server with
 * CON POST d/I/IB0000FT0100<digits>/pair/found, the stock bridge's URI
 * (P8.2 capture B, #55; #59), so that the device gets its `devices` row
 * without manual work. As stock since #59 (owner decision 3, 2026-12-08):
 * options Uri-Path, 12 = 42, 2048; payload 05 10 <the device's IPv6
 * address> 06 10 <the network key it was handed> (36 bytes; one-byte tags
 * and lengths); and a second copy of the report, with a new Message ID,
 * 10 s after the first (capture B, B1: both answered 2.03) [V]. Our 4-byte
 * CoAP token stays (stock: TKL 0; owner decision 7). The key is the one
 * the pairing window handed out (pair_net_key()); a 2.04 that comes after
 * its window closed is reported without it (05 10 only), never with
 * another key. Hardware independent:
 * the order of the copies, the request's bytes, the
 * reading of the answer and the retransmission schedule
 * (tests/host/test_joiner_report.c). src/server/session.c sends.
 *
 * What tanoclo does with it (docs/server-api.md "Joiner report"):
 * tanoclo/ws-server/lib/handlers/path-classifier.js:59 routes any path with
 * a segment "found" (and none of the keywords tested before it; the stock
 * URI above classifies as pair_found, run against the classifier, and
 * tanoclo answered the stock bridge's report 2.03, capture B) to
 * handlePairFound() (lib/handlers.js:158-212), which takes the 16 bytes
 * after the first 05 10 in the payload as the joiner's address and answers
 * with a piggybacked ACK: 2.05 with 06 10 <16-byte factory key> if a
 * `devices` row has that address and a factory key, else 2.03 [D]. The
 * stock bridge asks this before d/pair, to wrap the network key in the
 * factory key (TLV 0x07, tanoclo/docs/pairing.md:11-14, 41-42) [I]; we
 * hand the key over in plaintext (TLV 0x12) and send the report after the
 * device has paired, so a factory key in the answer is not used (and never
 * logged). Upstream tanoclo creates no row from the report; the local
 * patch bench/found-register in ../tanoclo does (lib/joiner-registry.js):
 * the device's own auth request from that address, with its serial, then
 * creates the row.
 *
 * The address is the one the device's uplinks carry in the frame header
 * (src/relay.c, relay_uplink(): link-local, from the 2.04's own source),
 * which is the one tanoclo keys the device by.
 *
 * Not kept across a restart: the queue is RAM only, as the window and its
 * copy of the network key are. A report lost to a restart before it was
 * answered means the device is registered by hand, as before #41.
 *
 * The network key goes to the server in plaintext inside the TLS session,
 * as stock sends it; tanoclo logs the payload in hex at info level
 * (lib/handlers.js:172, PAIR_FOUND received ... payloadHex) [D]. The
 * bridge never logs it; the queue slot and the request bytes are wiped
 * once the report is done. */

#include "coap.h"
#include "pair_request.h"
#include "server_port.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JOINER_REPORT_TAG_IPV6    0x05u /* tanoclo lib/handlers.js:177-185 */
#define JOINER_REPORT_TAG_KEY     0x06u /* tanoclo lib/handlers.js:197-203; stock's found (B1) */
#define JOINER_REPORT_PAYLOAD_MAX 36u   /* 05 10 <address> 06 10 <key> */
#define JOINER_REPORT_TOKEN_LEN   4u
#define JOINER_REPORT_SESSION_LEN 8u
/* The second copy of a report, this long after the first one's send
 * (stock: 10.0 s, capture B, B1) [V]. */
#define JOINER_REPORT_AGAIN_MS 10000u
/* Header 4, token 4, Uri-Path "d" 2, "I" 2, the segment 2 + up to
 * PAIR_REQUEST_SEGMENT_MAX (28), "pair" 5, "found" 6, option 12 of one
 * byte 2, option 2048 of 8 bytes 11, marker 1, payload 36: 103 (97 for
 * an IB serial of 12). */
#define JOINER_REPORT_COAP_MAX                                                                   \
    (4u + JOINER_REPORT_TOKEN_LEN + 2u + 2u + 2u + PAIR_REQUEST_SEGMENT_MAX + 5u + 6u + 2u + 11u \
     + 1u + JOINER_REPORT_PAYLOAD_MAX)

/* --- Order of the copies, net task (#62 review L1) ---------------------------
 * Several devices may pair a few seconds apart (#62), and tanoclo refuses
 * a device's auth request that comes before its report (#41 review L1,
 * docs/server-api.md "Joiner report"). So every report's first copy goes
 * before any report's second copy: a report whose first copy was answered
 * leaves the queue for the second copies, each due JOINER_REPORT_AGAIN_MS
 * after its first copy's send. One copy is in flight at a time (the
 * caller's business); a second copy gives way to a first copy that
 * becomes due (#62 review L-a): one in flight was sent, so the caller
 * ends it (joiner_report_second_done(), never a third copy, #62 delta review
 * L1); one not sent yet stays and goes later. The net task holds back a
 * device's uplinks while its report's first copy has not been sent
 * (server_port_joiner_is_waiting(), src/server/uplink_hold.h, at most UPLINK_HOLD_MS each). */
#define JOINER_REPORT_SECONDS 8u

enum joiner_report_next {
    JOINER_REPORT_NEXT_NONE,   /* nothing to send now */
    JOINER_REPORT_NEXT_FIRST,  /* the queue's oldest report (pair_found_peek()): its first copy */
    JOINER_REPORT_NEXT_SECOND, /* the oldest second copy (joiner_report_second_peek()), due */
};
/* Which copy goes next: a first copy while the queue has a report and the
 * second copies have room for it, else the oldest second copy once due. */
enum joiner_report_next joiner_report_next(uint32_t now_ms);

/* The first copy of the queue's oldest report is over. second: it was
 * answered (not refused), so the report moves to the second copies, due
 * at due_ms (joiner_report_next() chose it, so there is room); otherwise it
 * is dropped. Its queue slot is wiped either way. */
void joiner_report_first_done(bool second, uint32_t due_ms);

/* The oldest second copy, copied to r (the caller wipes r): false if none. */
bool joiner_report_second_peek(struct server_port_joiner *r);
/* Its copy is over (answered or given up): dropped, its entry wiped. */
void joiner_report_second_done(void);

/* --- The request and its answer --------------------------------------------- */
/* CON POST d/I/<the bridge's segment>/pair/found (pair_request_segment()
 * of serial, the bridge's own), token (JOINER_REPORT_TOKEN_LEN bytes), option
 * 12 = 42, the session token as option 2048 if session is not NULL (as
 * the bridge's other requests, src/server/session_req.h), payload 05 10 <r's
 * address> and, if r->has_key, 06 10 <r's key>. Returns its length, or 0
 * (and out zeroed) if cap is too small or serial gives no segment. The
 * caller wipes out once the report is done: it holds the key. */
size_t joiner_report_build(uint8_t                         *out,
                           size_t                           cap,
                           uint16_t                         mid,
                           const uint8_t                    token[JOINER_REPORT_TOKEN_LEN],
                           const uint8_t                   *session,
                           const char                      *serial,
                           const struct server_port_joiner *r);

enum joiner_report_answer {
    JOINER_REPORT_ANS_KEY,     /* 2.xx with 06 10 <16 bytes>: tanoclo has a factory key for it */
    JOINER_REPORT_ANS_NO_KEY,  /* 2.xx without it (tanoclo: 2.03; a resent copy: 2.04) */
    JOINER_REPORT_ANS_EMPTY,   /* an empty ACK (code 0.00) */
    JOINER_REPORT_ANS_REFUSED, /* 4.xx, 5.xx, or a Reset */
};
/* What an answer that joiner_report_tx_match() took says. */
enum joiner_report_answer joiner_report_answer(const struct coap_msg *m);

/* --- Retransmission (RFC 7252 4.2, 4.8) -------------------------------------- */
/* ACK_TIMEOUT 2 s, ACK_RANDOM_FACTOR 1.5, MAX_RETRANSMIT 4: sends at 0, T,
 * 3T, 7T and 15T, given up at 31T, T 2-3 s (62-93 s, MAX_TRANSMIT_WAIT). */
#define JOINER_REPORT_ACK_TIMEOUT_MS 2000u
#define JOINER_REPORT_SENDS          5u

struct joiner_report_tx {
    bool     active;
    uint16_t mid;
    uint8_t  token[JOINER_REPORT_TOKEN_LEN];
    uint8_t  sends; /* sent so far, the first included */
    uint32_t first_ms, last_ms, timeout_ms;
};

/* The first send of a request with mid and token went (or was tried) at
 * now_ms; rnd: a random number for the first timeout. */
void joiner_report_tx_start(struct joiner_report_tx *tx,
                            uint16_t                 mid,
                            const uint8_t            token[JOINER_REPORT_TOKEN_LEN],
                            uint32_t                 now_ms,
                            uint32_t                 rnd);

enum joiner_report_due {
    JOINER_REPORT_WAIT,    /* nothing to do yet (or no request active) */
    JOINER_REPORT_RESEND,  /* send the same bytes again now (counted) */
    JOINER_REPORT_GIVE_UP, /* JOINER_REPORT_SENDS sent, the last timed out: tx is no longer active
                            */
};
enum joiner_report_due joiner_report_tx_due(struct joiner_report_tx *tx, uint32_t now_ms);

/* m answers the active request: an ACK with its Message ID and token, or
 * an empty ACK or a Reset with its Message ID (they carry no token). */
bool joiner_report_tx_match(const struct joiner_report_tx *tx, const struct coap_msg *m);

#endif
