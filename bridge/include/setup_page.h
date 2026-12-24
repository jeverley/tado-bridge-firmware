#ifndef SETUP_PAGE_H
#define SETUP_PAGE_H

/* Setting up rooms and devices in a browser (docs/setup-page.md), with no server. The board has the
 * connection on port 80, the button and the light; what is asked and answered is here. An image
 * with it answers the status page through it too.
 *
 * So far it has the lock, the list of the home and the changes. The page itself follows.
 *
 * Net task only, but for setup_page_press() and setup_page_light_is_on(). Host test
 * tests/host/test_setup_page.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETUP_PAGE_PIECE_MAX 320u /* the longest piece of an answer, with its NUL */
#define SETUP_PAGE_LINE_MAX  64u  /* of a request; the rest of a longer line is not kept */
#define SETUP_PAGE_BODY_MAX  96u  /* a change, with its NUL; a longer one is refused */

/* A request, taken in as it arrives; all zero at first. */
struct setup_page_request {
    char        line[SETUP_PAGE_LINE_MAX];
    uint8_t     n;
    bool        is_cut;  /* the line is longer than that */
    bool        started; /* its first line is in */
    uint8_t     asks;    /* what for */
    uint8_t     host;    /* of each header: 0 not seen, 1 good, 2 bad */
    uint8_t     header;
    bool        has_key;
    uint8_t     key[16];
    uint8_t     length; /* its body's: 0 not seen, 1 good, 2 bad */
    uint8_t     body_n; /* of the body: bytes that it has, and that are in */
    uint8_t     in_n;
    bool        in_body;
    char        body[SETUP_PAGE_BODY_MAX];
    bool        is_done; /* what it asks for, once */
    uint8_t     answer;
    uint8_t     state; /* of the lock, for the answer */
    uint8_t     room;
    const char *word;
};
/* True once the whole request is in. */
bool setup_page_input(struct setup_page_request *r, const uint8_t *p, size_t n);
/* The answer's next piece with its header, into out (SETUP_PAGE_PIECE_MAX bytes). The first call
 * does what the request asks for, once. *at starts as 0, and the same one gives the same piece
 * again. Returns its length, 0 at the end. */
size_t setup_page_next(struct setup_page_request *r, unsigned *at, char *out);

/* Every pass. */
void setup_page_poll(uint32_t now_ms);

/* From any task: a short press of the bridge's button. A press that opened the pairing window is
 * none. */
void setup_page_press(void);
/* From any task: whether the board's light is on now. While a browser waits for the press it has
 * two flashes of 200 ms every 2 s, unlike a pairing window's. */
bool setup_page_light_is_on(uint32_t now_ms);

#endif
