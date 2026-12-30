#ifndef CONFIG_PAGE_H
#define CONFIG_PAGE_H

/* The config page (docs/config-page.md): zones, devices and heating in a browser, with no server.
 * The board has the connection on port 80, the button and the light; what is asked and answered
 * is here. So are the integrations' requests (docs/integration-api.md). With a server the status
 * page is in its place (status_page.h).
 *
 * Net task only, but for config_page_press() and config_page_light_is_on(). Host test
 * tests/host/test_config_page.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PAGE_PIECE_MAX 440u                  /* the longest piece of an answer, with its NUL */
#define PAGE_OUT_MAX   (PAGE_PIECE_MAX + 8u) /* with its length before it, if it is sent so */
#define PAGE_BODY_MAX  560u                  /* a header line with its NUL, or a week */
#define PAGE_BLOCK_MAX 1024u                 /* of an update of the bridge */
#define PAGE_API_MAX   48u                   /* an integration's method and path, with its NUL */

/* A change that comes by the API, as its body arrives. Its parts are for config_json.c and
 * config_edit.c. */
#define EDIT_BODY_MAX 8192u /* a longer one is refused; the longest week is about 4 KB */
#define EDIT_NAME_MAX 48u   /* with its NUL */
#define EDIT_WEEK_MAX 266u
struct config_json {
    uint8_t  at, depth, arrays; /* arrays: a bit for each level that is one */
    uint8_t  n, digits;
    bool     is_name, is_cut;
    uint16_t hex, high;
    char     text[EDIT_NAME_MAX + 8u];
};
struct config_edit {
    struct config_json json;
    uint8_t            kind, method; /* of the path, and what is to be done with it */
    uint16_t           one;
    uint8_t            in, field, wrong;
    bool               has_body;
    uint32_t           seen;    /* a bit for each field */
    uint8_t            dev;     /* what they say */
    bool               is_gone; /* there is no such device */
    bool               yes;
    uint32_t           ends; /* a manual change, BRIDGE_ENDS_ */
    int32_t            v;
    char               name[EDIT_NAME_MAX];
    uint8_t            has, last; /* of a day program: names seen, and the last one */
    uint8_t            block_has, block_last;
    bool               block_on;
    uint16_t           minute;
    uint16_t           program, n; /* where it begins in week, and how much that has */
    uint8_t            week[EDIT_WEEK_MAX];
};

/* A request, taken in as it arrives; all zero at first. */
struct config_page_request {
    uint16_t n;       /* of the line that comes in, which is in body until the headers end */
    bool     is_cut;  /* the line is longer than that */
    bool     started; /* its first line is in */
    uint8_t  asks;    /* what for */
    uint8_t  host;    /* of each header: 0 not seen, 1 good, 2 bad */
    uint8_t  header;
    bool     has_key;
    uint8_t  key[16];
    uint8_t  length; /* its body's: 0 not seen, 1 good, 2 bad */
    uint16_t body_n; /* of the body: bytes that it has, and that are in */
    uint16_t in_n;
    bool     in_body;
    bool     is_1_1;     /* HTTP/1.1 */
    bool     is_alone;   /* it wants the connection closed, or can have a body */
    bool     is_in;      /* all of it */
    bool     has_more;   /* something came after it */
    bool     keeps;      /* the answer leaves the connection open */
    bool     is_chunked; /* each piece of the answer has its length before it */
    union {
        char               body[PAGE_BODY_MAX];   /* or a zone's week, to be answered */
        struct config_edit edit;                  /* or what is made of the body, with is_edit */
        uint8_t            block[PAGE_BLOCK_MAX]; /* or a block of an update */
    };
    bool        is_reads, is_edit; /* the API is to give something, or to change it */
    bool        may;               /* what the API is asked for can be done */
    bool        is_unmeasured;     /* its body comes with no length before it */
    bool        is_too_long;
    char        api[PAGE_API_MAX]; /* an integration's: "GET:/api/v1/zones" */
    bool        has_api;           /* its header */
    uint8_t     auth;              /* 0 not said, else 1 + enum access */
    uint8_t     of_kind;           /* struct state_of */
    uint16_t    of_one;
    bool        is_owner; /* it is from the unlocked page */
    uint32_t    ends;     /* of the week in body: a manual change, BRIDGE_ENDS_ */
    uint16_t    code;     /* of the answer, with the word */
    bool        has_tag;  /* what it has already: the answer's checksum was this */
    uint32_t    tag;
    uint32_t    sum;       /* of the text when it was asked for, */
    uint32_t    sent, now; /* of the pieces sent, and with the one from piece on */
    unsigned    piece;
    uint32_t    nonce;                /* or for its next try */
    uint16_t    block_at, block_last; /* of an update: which one this is, and the last one */
    uint8_t     update;               /* how far the block is */
    bool        is_done;              /* what it asks for, once */
    uint8_t     answer;
    uint8_t     state;            /* of the lock, for the answer */
    uint8_t     zone;             /* a new one's */
    bool        made_key;         /* the integrations' */
    uint64_t    log_from, log_to; /* the listener's log, its part that is asked for */
    const char *word;
};
/* True once the whole request is in. What comes after that goes in here as well. */
bool config_page_input(struct config_page_request *r, const uint8_t *p, size_t n);
/* In each pass once the whole request is in, before its answer is asked for: true while there is
 * none yet, as a block of an update is on its way to the flash. That can take a minute, and always
 * ends. */
bool config_page_waits(struct config_page_request *r);
/* The answer's next piece with its header, into out (PAGE_OUT_MAX bytes). The first call
 * does what the request asks for, once. *at starts as 0, and the same one gives the same piece
 * again. Returns its length, 0 at the end. */
size_t config_page_next(struct config_page_request *r, unsigned *at, char *out);
/* After the end: the connection can take another request, with a request that is all zero again. An
 * open one with nothing on its way gives way to a new one, or is closed after PAGE_KEEP_MS. */
bool config_page_keeps(const struct config_page_request *r);
#define PAGE_KEEP_MS 6000u /* the browser is told 4 s, so that it stops using it first */

/* Every pass. */
void config_page_poll(uint32_t now_ms);

/* From any task: a short press of the bridge's button. A press that opened the pairing window is
 * none. */
void config_page_press(void);
/* A browser waits for the press. */
bool config_page_is_waiting(void);
/* From any task: whether the board's light is on now. While a browser waits for the press it has
 * two flashes of 200 ms every 2 s, unlike a pairing window's. */
bool config_page_light_is_on(uint32_t now_ms);

#endif
