#ifndef STATUS_PAGE_H
#define STATUS_PAGE_H

/* The status page (docs/coordinator.md "Logs and the status page"): what the
 * bridge knows of its network, as plain text over HTTP, for an owner with no
 * debug probe. It is made line by line as it is sent, from what is kept
 * anyway, so it costs no RAM and writes nothing.
 *
 * It takes no sign-in, so it holds nothing private: no home number, serial,
 * device address, key or zone name. Devices go by their number in the device
 * list, and zones by theirs. Only GET / is answered with it, and nothing can
 * be changed through it.
 *
 * Net task only. Hardware independent: what it shows of the image comes through
 * port_image_get() (framework/include/framework_port.h), the connection is
 * src/status/status_tcp.c. Host test
 * tests/host/test_exchange.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* What port_image_get() fills in. */
struct status_page_image {
    const char *build;  /* the commit it is built from */
    const char *server; /* "with no server" */
    uint32_t    up_s;
};

#endif
