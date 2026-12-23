#ifndef COORD_ANSWER_H
#define COORD_ANSWER_H

/* What a device gets for a request with no server (SERVER_MODE=none,
 * docs/coordinator.md "What each request gets", stage H6a). Every device
 * keeps the configuration it has: its conditional reads get 2.03 with the
 * ETag it sent, and nothing here writes to a device.
 *
 * An answer depends on the request alone, the time aside, so a repeated
 * request gets the same answer again and nothing needs to be remembered.
 * The options are the cloud's (freedo docs/PROTOCOL.md:1376-1390): no
 * Content-Format, and none at all on auth/token and time.
 *
 * Hardware independent; host test tests/host/test_coordinator.c. */

#include "coap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum request_kind {
    REQUEST_NOTHING,     /* not a request, or one that wants no answer */
    REQUEST_NO_TIME,     /* GET time and no time yet: no answer, so that it asks again */
    REQUEST_SIGN_IN,     /* auth/token, auth/key: 2.05, the session ID and its lifetime */
    REQUEST_TIME,        /* 2.05, Unix seconds */
    REQUEST_REPORT,      /* 2.04 */
    REQUEST_KEEP,        /* 2.03: keep what you have */
    REQUEST_NO_DOCUMENT, /* 5.03: it holds no configuration, or is in the middle of one */
    REQUEST_ZONE_STATE,  /* 2.05 with no payload, which changes nothing in the device */
    REQUEST_DIAL,        /* an overlay from the device, or its end: 2.05 */
    REQUEST_WINDOW,      /* its window detector: 2.05 */
    REQUEST_CLOSED,      /* a ping gets its Reset, a separate response its empty ACK */
    REQUEST_UNKNOWN,     /* 4.04 */
    REQUEST_KINDS
};

/* Header 4, token 8, ETag 1 + 8, Block2 2 + 3, marker 1, payload 16. */
#define REQUEST_ANSWER_MAX 43u

/* The answer to m from the device with this interface identifier; unix: the
 * time, or NULL if not known. *len is 0 when nothing is to be sent. */
enum request_kind request_answer(const uint8_t          iid[8],
                                 const struct coap_msg *m,
                                 const uint32_t        *unix_s,
                                 uint8_t                out[REQUEST_ANSWER_MAX],
                                 size_t                *len);

/* The request's path for the log. A segment with three digits or more is
 * written "*": it is a serial or the home's number. */
void request_path_format(const struct coap_msg *m, char *out, size_t cap);

#endif
