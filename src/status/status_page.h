#ifndef STATUS_PAGE_H
#define STATUS_PAGE_H

/* The status page (docs/coordinator.md "Logs and the status page"): what the
 * bridge knows of its network, as plain text over HTTP, for an owner with no
 * debug probe. It is made line by line as it is sent, from what is kept
 * anyway, so it costs no RAM and writes nothing.
 *
 * It takes no sign-in, so it holds nothing private: no home number, serial,
 * device address, key or room name. Devices go by their number in the device
 * list, and zones by theirs. Only GET / is answered with it, and nothing can
 * be changed through it.
 *
 * Net task only. Hardware independent: the image's facts come through the
 * port below, the connection is src/status/status_tcp.c. Host test
 * tests/host/test_zone_feed.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STATUS_PAGE_TCP_PORT 80u
#define STATUS_PAGE_LINE_MAX 160u /* the longest line, with its NUL */

/* The page's next line, with its newline, into out (STATUS_PAGE_LINE_MAX
 * bytes). *at starts as 0. Returns its length, 0 at the end. */
size_t status_page_next(unsigned *at, char *out);

/* A request, taken in as it arrives; all zero at first. */
struct status_page_request {
    uint8_t n;     /* bytes of its first line compared so far */
    bool    other; /* it asks for something else */
    uint8_t blank; /* newlines in a row */
};
/* True once the whole request is in: r->other tells whether to refuse it. */
bool status_page_input(struct status_page_request *r, const uint8_t *p, size_t n);
/* The answer's header. */
const char *status_page_header(const struct status_page_request *r);

/* --- Port (src/status/status_tcp.c) ------------------------------------------------ */
struct status_page_image {
    const char *build;     /* the commit it is built from */
    const char *server;    /* "with no server" */
    const char *configure; /* whether zones can be configured here, or why not */
    const char *schedules; /* whether the bridge can run the zones' schedules, NULL with a server */
    uint32_t    up_s;
};
void status_page_port_image(struct status_page_image *out);

/* Every pass of the net task's loop. */
void status_page_poll(uint32_t now_ms);

#endif
