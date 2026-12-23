#ifndef PAIR_REQUEST_H
#define PAIR_REQUEST_H

/* The server's remote pairing trigger (#40; owner decision 2026-11-17,
 * docs/open-questions.md row 28a): tanoclo's CON POST
 * d/I/IB0000FT0100<digits>/pair opens the pairing window the pair button
 * opens (#19, src/pair.h), or with duration 0 closes it. Hardware
 * independent: the request's checks, the CoAP code of each outcome and the
 * duplicate cache (tests/host/test_pair_request.c). src/server/session.c
 * answers the request; what the radio makes of it is in src/pair_remote.h.
 *
 * The request, from tanoclo's pushDevicePair() (tanoclo/ws-server/lib/
 * commands/device.js:341-388), sent through internalPushViabridge() to the
 * bridge's own address (the IPv6 address of the bridge's `devices` row,
 * lib/command-api.js:102-157):
 *   CON POST, options 7 = ff ff and 12 = 2a (42), Uri-Path
 *   d / I / IB0000FT0100<serial without its leading "IB"> / pair,
 *   payload 01 04 00 00 <dur u16 BE> 02 01 00: one-byte tags and lengths,
 *   tag 0x01 the duration in seconds (u32 BE; 1..65535, default 300; 0 to
 *   close), tag 0x02 of unknown meaning (ignored).
 * tanoclo resends it 6, 13, 26, 50 and 90 s apart (6, 19, 45, 95 and
 * 185 s after the first send) until an ACK with its Message ID comes back;
 * it reads neither code nor payload (lib/coap-transport.js:35, 195-265).
 * It runs its own timer and sends duration 0 after the duration it asked
 * for (device.js:357-376); a close of its own clears that timer first
 * (device.js:344). */

#include "bridge_manage.h" /* enum bridge_pairing_result */
#include "coap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The path segment before the serial digits (device.js:383). */
#define PAIR_REQUEST_PREFIX  "IB0000FT0100"
#define PAIR_REQUEST_TAG_DUR 0x01u
/* The longest serial: the identity record's (STORE_ID_SERIAL_MAX, src/store.h;
 * src/server/session.c checks that they agree). */
#define PAIR_REQUEST_SERIAL_MAX  16u
#define PAIR_REQUEST_SEGMENT_MAX (sizeof PAIR_REQUEST_PREFIX - 1u + PAIR_REQUEST_SERIAL_MAX)

/* The bridge's own path segment: PAIR_REQUEST_PREFIX followed by serial
 * without a leading "IB", as tanoclo builds it for the pair request
 * (device.js:383) and the stock bridge for its joiner report,
 * d/I/<segment>/pair/found (P8.2 capture B, #55; src/pair_found.h). Writes
 * it to out (no NUL) and returns its length; 0 for an empty serial or one
 * longer than PAIR_REQUEST_SERIAL_MAX. */
size_t pair_request_segment(const char *serial, char out[PAIR_REQUEST_SEGMENT_MAX]);

/* Uri-Path is exactly four segments d / I / <any> / pair. */
bool pair_request_path(const struct coap_msg *m);

/* What the checks below find, after the bridge's own outcomes (enum
 * bridge_pairing_result): an outcome is one or the other. */
enum {
    PAIR_REQUEST_FORWARD = BRIDGE_PAIRING_RESULT_COUNT, /* for the radio (never answered as such) */
    PAIR_REQUEST_NOT_OURS,                              /* the path names another serial */
    PAIR_REQUEST_METHOD,                                /* not a POST */
    PAIR_REQUEST_MALFORMED,                             /* no well-formed duration */
    PAIR_REQUEST_RC_COUNT,
};

/* What a request on that path asks, in this order: a path for another
 * serial (the segment must be PAIR_REQUEST_PREFIX followed by serial without
 * a leading "IB", as tanoclo builds it; an empty serial matches nothing)
 * is NOT_OURS; a method other than POST is METHOD; a payload that is not a
 * list of one-byte tag, one-byte length, value, with exactly one tag 0x01
 * of four bytes, is MALFORMED (other tags are skipped); a duration above 0
 * in a receive-only image is RX_ONLY. Otherwise FORWARD, *open = duration
 * above 0, *dur_s = the duration. *dur_s is set whenever the duration was
 * read (also on RX_ONLY), else 0. Until #62 a build without a named
 * device answered NO_TARGET (5.01); every transmitting image can pair
 * now. */
unsigned pair_request_check(
    const struct coap_msg *m, const char *serial, bool tx_allowed, bool *open, uint32_t *dur_s);

/* The answer's code to each outcome. */
uint8_t pair_request_code(unsigned rc);
/* A short text for the log; the bridge's own outcomes as pair_remote_text(). */
const char *pair_request_text(unsigned rc);

/* --- Duplicates (RFC 7252 4.5) --------------------------------------------- */
/* One request, as all its copies carry it: tanoclo resends the very frame
 * it sent first (lib/coap-transport.js:195-234, the same wsFrame at 222),
 * and gives each new request a new random token of 1-8 bytes
 * (lib/command-api.js:115-118) and the duration it asks for. dur_s 0 is a
 * close, above 0 an open, so it also holds the open/close flag. The Message
 * ID alone is not enough: tanoclo starts its IDs at a random point after a
 * restart (coap-transport.js:44), so a new request may reuse the ID of one
 * acted on less than PAIR_REQUEST_LIFETIME_MS ago; with another token or
 * duration it is a new request. */
struct pair_request_key {
    uint16_t mid;
    uint8_t  tkl, token[8];
    uint32_t dur_s;
};

/* The key of m, which pair_request_check() found FORWARD with dur_s. */
void pair_request_key_of(const struct coap_msg *m, uint32_t dur_s, struct pair_request_key *k);
/* Same Message ID, token and duration. */
bool pair_request_same(const struct pair_request_key *a, const struct pair_request_key *b);

/* The requests the radio task acted on, by key, for
 * PAIR_REQUEST_LIFETIME_MS (EXCHANGE_LIFETIME, RFC 7252 4.8.2; tanoclo's
 * resends end 185 s after the first send). A resent copy gets the answer
 * of the first, and nothing is done again: so a late copy of an "open"
 * never reopens a window a later "close" closed. Kept across sessions:
 * tanoclo resends by bridge, also over a new connection. Refusals the net
 * task decides alone (NOT_OURS to RX_ONLY) are not kept: a copy is
 * checked again and gets the same answer, or a better one. */
#define PAIR_REQUEST_SEEN        8u
#define PAIR_REQUEST_LIFETIME_MS 247000u

struct pair_request_seen {
    struct {
        bool                    used;
        struct pair_request_key k;
        uint8_t                 rc;
        uint32_t                secs, at_ms;
    } e[PAIR_REQUEST_SEEN];
    unsigned next;
};

/* A request with this key was acted on less than PAIR_REQUEST_LIFETIME_MS
 * ago: its outcome. */
bool pair_request_seen_find(const struct pair_request_seen *s,
                            const struct pair_request_key  *k,
                            uint32_t                        now_ms,
                            enum bridge_pairing_result     *rc,
                            uint32_t                       *secs);
/* Remember one. It replaces an entry with the same Message ID (the same
 * request after its lifetime, or a new request that reuses the ID: the old
 * one's copies ended with the server's restart), else the oldest when
 * full. */
void pair_request_seen_add(struct pair_request_seen      *s,
                           const struct pair_request_key *k,
                           enum bridge_pairing_result     rc,
                           uint32_t                       secs,
                           uint32_t                       now_ms);

/* What to do with a request that passed the checks, key k, against the
 * cache and the request in work (in_work, NULL if none). */
enum pair_request_sort {
    PAIR_REQUEST_NEW,          /* hand it to the radio task */
    PAIR_REQUEST_COPY_DONE,    /* a copy of one acted on: *rc and *secs, its answer again */
    PAIR_REQUEST_COPY_IN_WORK, /* a copy of the one in work: answered when that is done */
    PAIR_REQUEST_WAIT,         /* another request is in work: no ACK, the server resends it */
};
/* WAIT gets no answer at all, as an in-work copy gets none yet
 * (fw-reviewer L1 of #40): tanoclo stops resending on any ACK with its
 * Message ID and reads no code (lib/coap-transport.js:237-265), so a
 * 5.03 would lose the request, for example a close sent while an open
 * is in work. Without an ACK tanoclo sends it again 6, 19, 45, 95 and
 * 185 s after the first send (RETRY_INTERVALS 6, 13, 26, 50, 90 s,
 * coap-transport.js:35, 195-234); a request is in work at most about
 * 11 s (src/server/session.c, PAIR_WAIT_MS 10 s unclaimed plus a claimed
 * request's at most 0.8 s), so the copy at 19 s at the latest is taken. */
enum pair_request_sort pair_request_sort(const struct pair_request_seen *s,
                                         const struct pair_request_key  *in_work,
                                         const struct pair_request_key  *k,
                                         uint32_t                        now_ms,
                                         enum bridge_pairing_result     *rc,
                                         uint32_t                       *secs);

#endif
