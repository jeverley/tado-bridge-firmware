#include "config_page.h"

#include "bridge_listener.h"
#include "bridge_manage.h"

#include "board_interface.h"
#include "config/config_access.h"
#include "config/config_change.h"
#include "config/config_edit.h"
#include "config/config_lock.h"
#include "config/config_schedule.h"
#include "config/config_state.h"
#include "config/config_status.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

_Static_assert(LOCK_KEY_LEN == sizeof((struct config_page_request *)0)->key, "config_page.h");
_Static_assert(BRIDGE_UPDATE_BLOCK == PAGE_BLOCK_MAX, "a block fits in its place");
_Static_assert(BRIDGE_SCHEDULE_MAX <= PAGE_BODY_MAX, "a week fits in its place");

static uint32_t      clock_ms; /* the last pass's */
static volatile bool pressed, waiting;

enum asks {
    ASKS_OTHER,
    ASKS_STATUS,   /* what anyone may read */
    ASKS_LISTENER, /* these three as well, while it listens, but by an address */
    ASKS_LOG,
    ASKS_LOG_FROM,
    ASKS_UNLOCK,
    ASKS_LOCK_STATE,
    ASKS_LOCK,
    ASKS_PAGE,
    ASKS_UPDATE, /* a block of the bridge's new image, from the unlocked page alone */
    ASKS_API     /* the API: a program with the key, or the unlocked page */
};
enum answer {
    NOT_FOUND,
    REFUSED,
    STATUS,
    LISTENER,
    LISTENER_LOG,
    STATE,
    PAGE,
    API,
    API_SAME, /* it has that already */
    API_NOT_SHOWN,
    API_SAYS, /* its code, and a word that says more */
    API_MADE  /* a change, and maybe something new */
};
enum header { NOT_SEEN, GOOD, BAD };

/* --- The request ------------------------------------------------------------- */
/* A place in the listener's log. */
static bool place_read(const char *s, uint64_t *place) {
    unsigned digits = 0;
    for (*place = 0; *s >= '0' && *s <= '9' && digits < 18u; s++, digits++) {
        *place = *place * 10u + (unsigned)(*s - '0');
    }
    return digits != 0 && *s == ' ';
}

/* A request of the API, "PUT /api/v1/zones/3 HTTP/1.1", kept as "PUT:/api/v1/zones/3". */
static const char API_ROOT[] = "/api/v1/";
static bool       api_read(const char *line, char out[PAGE_API_MAX]) {
    const size_t method = strcspn(line, " ");
    if (line[method] == '\0' || strncmp(line + method + 1u, API_ROOT, sizeof API_ROOT - 1u) != 0) {
        return false;
    }
    const size_t n = method + 1u + strcspn(line + method + 1u, " ");
    if (n < PAGE_API_MAX) { /* else it stays empty, and is not there */
        memcpy(out, line, n);
        out[n]      = '\0';
        out[method] = ':';
    }
    return true;
}

static uint8_t asks_for(const char *line, uint64_t *place) {
    static const struct {
        const char *start;
        uint8_t     asks;
    } ALL[] = {
        {"GET / ", ASKS_PAGE},
        {"GET /api/status ", ASKS_STATUS},
        {"GET /api/listener ", ASKS_LISTENER},
        {"GET /api/log ", ASKS_LOG},
        {"POST /api/unlock ", ASKS_UNLOCK},
        {"GET /api/unlock ", ASKS_LOCK_STATE},
        {"POST /api/lock ", ASKS_LOCK},
    };
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        if (strncmp(line, ALL[i].start, strlen(ALL[i].start)) == 0) {
            return ALL[i].asks;
        }
    }
    static const char LOG[] = "GET /api/log/";
    return strncmp(line, LOG, sizeof LOG - 1u) == 0 && place_read(line + sizeof LOG - 1u, place)
               ? ASKS_LOG_FROM
               : ASKS_OTHER;
}

static bool number_read(const char **s, char end, uint16_t *v) {
    uint32_t n     = 0;
    unsigned digit = 0;
    for (; **s >= '0' && **s <= '9' && digit < 5u; ++*s, digit++) {
        n = n * 10u + (unsigned)(**s - '0');
    }
    *v = (uint16_t)n;
    return digit != 0 && n <= UINT16_MAX && *(*s)++ == end;
}

/* "POST /api/update/12/350 ": block 12, where 350 is the last one. */
static bool update_read(const char *line, struct config_page_request *r) {
    static const char START[] = "POST /api/update/";
    const char       *s       = line + sizeof START - 1u;
    return strncmp(line, START, sizeof START - 1u) == 0 && number_read(&s, '/', &r->block_at)
           && number_read(&s, ' ', &r->block_last) && r->block_at <= r->block_last;
}

/* The value of a header of this name, or NULL. Its case does not matter. */
static const char *value_of(const char *line, const char *name) {
    for (; *name; name++, line++) {
        const char c = *line >= 'A' && *line <= 'Z' ? (char)(*line + 'a' - 'A') : *line;
        if (c != *name) {
            return NULL;
        }
    }
    if (*line++ != ':') {
        return NULL;
    }
    while (*line == ' ' || *line == '\t') {
        line++;
    }
    return line;
}

/* The bridge is called by its address, four numbers, and maybe a port. A website that points its
 * own name at the bridge has the browser send that name. */
static bool is_address(const char *s) {
    for (unsigned part = 0; part < 4u; part++) {
        unsigned v = 0, digits = 0;
        for (; *s >= '0' && *s <= '9' && digits < 4u; s++, digits++) {
            v = v * 10u + (unsigned)(*s - '0');
        }
        if (digits == 0 || v > 255u || (part < 3u && *s++ != '.')) {
            return false;
        }
    }
    if (*s == ':') {
        s++;
        while (*s >= '0' && *s <= '9') {
            s++;
        }
    }
    return *s == '\0';
}

static int hex(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* False if it is no key. */
static bool key_read(uint8_t key[LOCK_KEY_LEN], const char *s) {
    for (unsigned i = 0; i < LOCK_KEY_LEN; i++, s += 2) {
        const int a = hex(s[0]);
        const int b = a < 0 ? -1 : hex(s[1]);
        if (b < 0) {
            return false;
        }
        key[i] = (uint8_t)(a << 4 | b);
    }
    return *s == '\0';
}

/* The first of "W/"5f3a91c2", "..."", as an answer has it. */
static bool tag_read(const char *s, uint32_t *tag) {
    unsigned i = 0;
    s += strcspn(s, "\"");
    for (*tag = 0; *s != '\0' && i < 8u; i++) {
        const int v = hex(*++s);
        if (v < 0) {
            return false;
        }
        *tag = *tag << 4 | (uint32_t)v;
    }
    return i == 8u && s[1] == '"';
}

/* max for one that is as long or no number. */
static unsigned length_read(const char *s, unsigned max) {
    unsigned v = 0;
    if (*s == '\0') {
        return max;
    }
    for (; *s >= '0' && *s <= '9' && v < max; s++) {
        v = v * 10u + (unsigned)(*s - '0');
    }
    return *s == '\0' && v < max ? v : max;
}

static void line_take(struct config_page_request *r) {
    char *const line = r->body;
    const char *v;
    if (!r->started) {
        r->started = true;
        r->asks    = api_read(line, r->api) ? ASKS_API
                     : update_read(line, r) ? ASKS_UPDATE
                                            : asks_for(line, &r->log_from);
        r->is_1_1  = !r->is_cut && r->n > 9u && strcmp(line + r->n - 9u, " HTTP/1.1") == 0;
    } else if ((v = value_of(line, "host")) != NULL) {
        r->host = r->host == NOT_SEEN && !r->is_cut && is_address(v) ? GOOD : BAD;
    } else if ((v = value_of(line, "x-config-key")) != NULL) {
        r->has_key = !r->is_cut && key_read(r->key, v);
        r->header  = r->header == NOT_SEEN && (r->has_key || strcmp(v, "none") == 0) ? GOOD : BAD;
    } else if ((v = value_of(line, "content-length")) != NULL) {
        /* One that is only somewhat too long for the API is taken in, or the program that still
         * sends it might not see the answer. */
        const unsigned max = r->asks == ASKS_API      ? UINT16_MAX
                             : r->asks == ASKS_UPDATE ? PAGE_BLOCK_MAX + 1u
                                                      : PAGE_BODY_MAX;
        const unsigned n   = length_read(v, max);
        r->length          = r->length == NOT_SEEN && n < max ? GOOD : BAD;
        r->is_too_long     = r->is_too_long || r->length == BAD || n > EDIT_BODY_MAX;
        r->body_n          = r->length == GOOD ? (uint16_t)n : 0u;
    } else if (r->asks == ASKS_API && (v = value_of(line, "x-bridge-api")) != NULL) {
        r->has_api = *v != '\0';
    } else if (r->asks == ASKS_API && (v = value_of(line, "if-none-match")) != NULL) {
        r->has_tag = tag_read(v, &r->tag);
    } else if (r->asks == ASKS_API && (v = value_of(line, "authorization")) != NULL) {
        r->auth = r->auth != 0 || r->is_cut
                      ? 1u + ACCESS_NO
                      : 1u + (uint8_t)config_access_check(line + (v - line), r->api);
    } else if (value_of(line, "transfer-encoding") != NULL) {
        r->is_alone = r->is_unmeasured = true;
    } else if ((v = value_of(line, "connection")) != NULL
               && strstr(v, "eep-") == NULL) { /* "keep-alive", or it is closed */
        r->is_alone = true;
    }
}

/* The button is out of reach from afar, so the log needs no key (fork owner, 2026-12-27). A website
 * still cannot read it, as it can only call the bridge by a name. */
static void act_listener(struct config_page_request *r) {
    const struct bridge_listener *l = bridge_listener_get();
    if (l == NULL || !l->is_on()) {
        r->answer = NOT_FOUND;
    } else if (r->host != GOOD) {
        r->answer = REFUSED;
    } else if (r->asks == ASKS_LISTENER) {
        r->answer = LISTENER;
    } else {
        r->answer           = LISTENER_LOG;
        const uint64_t from = r->log_from;
        l->log_range_get(r->asks == ASKS_LOG_FROM, &r->log_from, &r->log_to);
        if (r->asks == ASKS_LOG_FROM && from > r->log_from && from <= r->log_to) {
            r->log_from = from; /* else it is gone, or from before a restart: all that is there */
        }
    }
}

/* Its text may change while it is sent, and change back. The next checksum of the same text is then
 * another one, so that what was sent in between is not taken for it. It starts anywhere, or one
 * from before a restart would fit again. */
static uint32_t moves;
static size_t
api_piece(const struct config_page_request *r, unsigned *in, char *out, uint32_t *sum) {
    if (r->of_kind == STATE_SCHEDULE) {
        const size_t n = config_week_next(
            in, (uint8_t)r->of_one, (const uint8_t *)r->body, r->body_n, r->ends, out);
        *sum = config_state_sum(*sum, out, n);
        return n;
    }
    const struct state_of of = {r->of_kind, r->of_one, r->is_owner, clock_ms};
    return config_state_next(&of, in, out, sum);
}

/* piece is a place to make them in, PAGE_PIECE_MAX bytes. */
static uint32_t sum_of(const struct config_page_request *r, char *piece) {
    uint32_t sum = STATE_SUM_START;
    unsigned in  = 0;
    while (api_piece(r, &in, piece, &sum) != 0) {
    }
    return sum ^ moves;
}

static void says(struct config_page_request *r, uint16_t code, const char *word) {
    r->answer = API_SAYS;
    r->code   = code;
    r->word   = word;
}

/* A week is read once, so that a piece sent again is the same. */
static bool week_read(struct config_page_request *r) {
    size_t         n = 0;
    enum bridge_rc rc =
        bridge_schedule_ends_get((uint8_t)r->of_one, &r->ends); /* this may be busy first */
    rc = rc == BRIDGE_OK ? bridge_schedule_get((uint8_t)r->of_one, (uint8_t *)r->body, &n) : rc;
    r->body_n = (uint16_t)n;
    if (rc != BRIDGE_OK) {
        says(r, rc == BRIDGE_NO_ZONE ? 404u : config_edit_code(rc), config_change_word(rc));
    }
    return rc == BRIDGE_OK;
}

static void api_read_it(struct config_page_request *r, char *piece) {
    if (r->of_kind == STATE_SCHEDULE && !week_read(r)) {
        return;
    }
    r->piece = 0;
    r->sent  = STATE_SUM_START;
    if (moves == 0) {
        board_random_get((uint8_t *)&moves, sizeof moves);
    }
    r->sum    = sum_of(r, piece);
    r->answer = r->has_tag && r->tag == r->sum ? API_SAME : API;
}

/* Whether it may: the unlocked page with its key, or a program that shows that it has the other
 * one. A program needs a header as well, which is for browsers: one that knows the key would add
 * that by itself to what another website asks for, but not the header. So without it the answer
 * does not ask for the key either. False if the answer is made. */
static bool api_may(struct config_page_request *r) {
    uint8_t key[ACCESS_KEY_LEN];
    r->answer = REFUSED;
    if (r->host != GOOD) {
        return false;
    }
    if (r->header != NOT_SEEN) {
        if (r->header != GOOD || !r->has_key) {
            return false;
        }
        r->state    = config_lock_get(clock_ms, r->key);
        r->answer   = STATE;
        r->is_owner = r->state == LOCK_UNLOCKED;
        return r->is_owner;
    }
    if (!r->has_api || !config_access_get(key)) {
        return false;
    }
    if (r->api[0] != '\0' && r->auth != 1u + ACCESS_OK) {
        r->answer = API_NOT_SHOWN;
        r->nonce  = config_access_nonce_next();
        return false;
    }
    return true; /* a path that is longer than any there is needs no key to be told so */
}

static bool is_listening(void) {
    const struct bridge_listener *l = bridge_listener_get();
    return l != NULL && l->is_on();
}

/* All headers are in. From here on it is known who asks, and what the body is good for. */
static void api_start(struct config_page_request *r) {
    struct state_of of     = {0};
    char           *method = r->api;
    char           *path   = strchr(r->api, ':');
    if (!api_may(r)) {
        return;
    }
    if (path == NULL || !config_state_find(path + sizeof API_ROOT, &of)) {
        says(r, 404, "not_found");
        return;
    }
    *path       = '\0';
    r->of_kind  = of.kind;
    r->of_one   = of.one;
    r->is_reads = strcmp(method, "GET") == 0;
    if (r->is_reads ? of.kind >= STATE_READABLE : !config_edit_start(&r->edit, &of, method)) {
        says(r, 405, "not_allowed");
    } else if (is_listening() && of.kind != STATE_BRIDGE && of.kind != STATE_LISTENER_KEY) {
        says(r, 409, "listening"); /* it has no home of its own */
    } else if (!r->is_reads && (r->is_too_long || r->is_unmeasured)) {
        says(r, r->is_too_long ? 413u : 411u, r->is_too_long ? "too_long" : "no_length");
    } else {
        r->may     = true;
        r->is_edit = !r->is_reads;
    }
}

static void api_change(struct config_page_request *r, char *piece) {
    struct edit_result out;
    config_edit_make(&r->edit, r->is_owner, clock_ms, (uint8_t *)piece, &out);
    if (out.code >= 300u) {
        says(r, out.code, out.word);
        return;
    }
    r->answer   = API_MADE;
    r->code     = out.code;
    r->zone     = out.zone;
    r->made_key = out.made_key;
    if (r->is_owner) {
        config_lock_changed(clock_ms);
    }
}

/* What the path named can go while the body comes, and another device get its place. */
static bool is_still_there(const struct config_page_request *r) {
    struct state_of of = {0};
    return config_state_find(r->api + strlen(r->api) + sizeof API_ROOT, &of)
           && of.kind == r->of_kind && of.one == r->of_one;
}

static void act_api(struct config_page_request *r, char *piece) {
    if (!r->may) {
        return;
    }
    if (r->is_owner) { /* it may have been locked while the body came */
        r->state = config_lock_get(clock_ms, r->key);
        if (r->state != LOCK_UNLOCKED) {
            r->answer = STATE;
            return;
        }
    }
    if (!is_still_there(r)) {
        says(r, 404, "not_found");
    } else if (r->is_edit) {
        api_change(r, piece);
    } else {
        api_read_it(r, piece);
    }
}

/* --- An update of the bridge ------------------------------------------------------ */
/* docs/coordinator.md "Updating the bridge". The unlocked page sends the image in blocks, each a
 * request of its own that is answered once the block is in the flash. One that was sent again, as
 * its answer was lost, gets the same answer. Only this sends one in an image with no server. */
enum { BLOCK_NEW, BLOCK_READY, BLOCK_OUT, BLOCK_ANSWERED };
static uint32_t turn; /* for the whole image */

static bool block_may(struct config_page_request *r) {
    r->answer = REFUSED;
    if (r->host != GOOD || r->header != GOOD || !r->has_key) {
        return false;
    }
    r->state  = config_lock_get(clock_ms, r->key);
    r->answer = STATE;
    if (r->state != LOCK_UNLOCKED) {
        return false;
    }
    if (r->length != GOOD || r->is_unmeasured) {
        says(r, r->is_too_long ? 413u : 411u, r->is_too_long ? "too_long" : "no_length");
        return false;
    }
    config_lock_changed(clock_ms);
    return true;
}

/* False if there is no answer yet. */
static bool block_result(struct config_page_request *r) {
    static char               why[96]; /* one request at a time */
    enum bridge_update_result rc;
    if (!bridge_update_result_take(turn, &rc, why, sizeof why)) {
        if (!bridge_update_is_held(turn)) {
            says(r, 503, "busy");
            return true;
        }
        return false;
    }
    if (rc == BRIDGE_UPDATE_CONTINUE || rc == BRIDGE_UPDATE_DONE) {
        r->answer = API_MADE;
        r->code   = 204;
    } else {
        says(r, rc == BRIDGE_UPDATE_BAD ? 400u : rc == BRIDGE_UPDATE_TOO_LARGE ? 413u : 409u, why);
    }
    return true;
}

/* False until the block is on its way. */
static bool block_hand_over(const struct config_page_request *r) {
    enum bridge_update_result rc;
    if (!bridge_update_is_held(turn)) {
        turn = bridge_update_begin(clock_ms);
    }
    /* The outcome of a block whose browser has gone. */
    (void)bridge_update_result_take(turn, &rc, NULL, 0);
    return bridge_update_block(
        turn, clock_ms, r->block_at, r->block_at < r->block_last, r->block, r->body_n, true);
}

bool config_page_waits(struct config_page_request *r) {
    if (r->asks != ASKS_UPDATE || r->update == BLOCK_ANSWERED) {
        return false;
    }
    if (r->update == BLOCK_NEW) {
        r->update = block_may(r) ? BLOCK_READY : BLOCK_ANSWERED;
    }
    if (r->update == BLOCK_READY && block_hand_over(r)) {
        r->update = BLOCK_OUT;
    }
    if (r->update == BLOCK_OUT && block_result(r)) {
        r->update = BLOCK_ANSWERED;
    }
    return r->update != BLOCK_ANSWERED;
}

/* A browser sends a header of ours for another website only if the bridge agrees to it, when asked
 * with OPTIONS. It never does: that is answered with 404. */
static void act(struct config_page_request *r, char *piece) {
    if (r->asks == ASKS_OTHER || r->asks == ASKS_STATUS) {
        r->answer = r->asks == ASKS_STATUS ? STATUS : NOT_FOUND;
        return;
    }
    if (r->asks == ASKS_LISTENER || r->asks == ASKS_LOG || r->asks == ASKS_LOG_FROM) {
        act_listener(r);
        return;
    }
    if (r->asks == ASKS_API) {
        act_api(r, piece);
        return;
    }
    if (r->asks == ASKS_UPDATE) {
        return; /* config_page_waits() has made it */
    }
    if (r->asks == ASKS_PAGE) {
        r->answer = PAGE; /* there is nothing of the home in it */
        return;
    }
    r->answer = REFUSED;
    if (r->host != GOOD || r->header != GOOD || r->has_key != (r->asks != ASKS_UNLOCK)) {
        return;
    }
    r->answer = STATE;
    if (r->asks == ASKS_UNLOCK) {
        r->state = config_lock_ask(clock_ms, r->key);
        if (r->state == LOCK_WAITING) {
            pressed = false; /* one from before it asked */
        }
    } else {
        r->state = config_lock_get(clock_ms, r->key);
        if (r->asks == ASKS_LOCK) {
            config_lock_close(clock_ms, r->key);
            r->state = LOCK_LOCKED;
        }
    }
    waiting = config_lock_is_waiting();
}

bool config_page_input(struct config_page_request *r, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (r->is_in) {
            r->has_more = true;
            break;
        }
        if (r->in_body) {
            if (r->is_edit) {
                config_edit_put(&r->edit, (char)p[i]);
            } else if (r->asks == ASKS_UPDATE) {
                r->block[r->in_n] = p[i]; /* body_n is no more than it holds */
            }
            r->is_in = ++r->in_n == r->body_n;
        } else if (p[i] == '\n') {
            if (r->n != 0 && r->body[r->n - 1u] == '\r') {
                r->n--;
            }
            if (r->n == 0 && r->started) {
                r->in_body = r->body_n != 0;
                r->is_in   = !r->in_body;
                memset(r->body, 0, sizeof r->body);
                if (r->asks == ASKS_API) {
                    api_start(r);
                }
                continue;
            }
            r->body[r->n] = '\0';
            line_take(r);
            r->n      = 0;
            r->is_cut = false;
        } else if (r->n < sizeof r->body - 1u) {
            r->body[r->n++] = (char)p[i];
        } else {
            r->is_cut = true;
        }
    }
    return r->is_in;
}

/* Only what the page itself reads leaves the connection open. Another website can send a request
 * with a body, but never our header. If the connection went on after one, the body could be read as
 * the next request, with any header in it. */
static bool may_keep(const struct config_page_request *r) {
    return (r->answer == STATUS || r->answer == LISTENER || r->answer == LISTENER_LOG
            || r->answer == API)
           && r->is_1_1 && r->host == GOOD && r->header == GOOD && r->length == NOT_SEEN
           && !r->is_alone && !r->has_more;
}

bool config_page_keeps(const struct config_page_request *r) {
    return r->keeps && !r->has_more;
}

/* --- The answer --------------------------------------------------------------- */
static size_t text(char *out, const char *s) {
    const size_t n = strlen(s);
    memcpy(out, s, n + 1u);
    return n;
}

#define JSON(code)                                                                       \
    "HTTP/1.1 " code "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n" \
    "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n"

#define JSON_OPEN                                                                      \
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n" \
    "X-Content-Type-Options: nosniff\r\n"
/* Each piece then has its length before it, as the end no longer closes the connection. */
#define KEEPS  "Transfer-Encoding: chunked\r\nKeep-Alive: timeout=4\r\n"
#define CLOSES "Connection: close\r\n"

#define LOG_TEXT                                                                                \
    "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n" \
    "X-Content-Type-Options: nosniff\r\n"

static const char *code_text(uint16_t code) {
    return code == 201u   ? "201 Created"
           : code == 400u ? "400 Bad Request"
           : code == 403u ? "403 Forbidden"
           : code == 404u ? "404 Not Found"
           : code == 405u ? "405 Method Not Allowed"
           : code == 411u ? "411 Length Required"
           : code == 413u ? "413 Content Too Large"
           : code == 503u ? "503 Service Unavailable\r\nRetry-After: 1"
                          : "409 Conflict";
}
#define JSON_CLOSES                                                     \
    "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n" \
    "X-Content-Type-Options: nosniff\r\n" CLOSES

/* What it takes in place of what it was asked. */
static size_t head_says(const struct config_page_request *r, char *out) {
    char   methods[EDIT_METHODS_MAX];
    size_t n = (size_t)snprintf(out, PAGE_PIECE_MAX, "HTTP/1.1 %s" JSON_CLOSES, code_text(r->code));
    if (r->code == 405u) {
        config_edit_methods_get(r->of_kind, methods);
        n += (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "Allow: %s\r\n", methods);
    }
    return n + (size_t)snprintf(out + n, PAGE_PIECE_MAX - n, "\r\n{\"error\":\"%s\"}\n", r->word);
}

/* Not taken from a cache, but what changed is asked for with the tag. */
static size_t head_api(const struct config_page_request *r, char *out) {
    char nonce[ACCESS_NONCE_MAX];
    switch (r->answer) {
        case API:
            return (size_t)snprintf(out,
                                    PAGE_PIECE_MAX,
                                    JSON_OPEN "ETag: W/\"%08lx\"\r\n%s\r\n",
                                    (unsigned long)r->sum,
                                    r->keeps        ? KEEPS
                                    : r->is_chunked ? "Transfer-Encoding: chunked\r\n" CLOSES
                                                    : CLOSES);
        case API_SAME:
            return (size_t)snprintf(out,
                                    PAGE_PIECE_MAX,
                                    "HTTP/1.1 304 Not Modified\r\nETag: W/\"%08lx\"\r\n" CLOSES
                                    "\r\n",
                                    (unsigned long)r->sum);
        case API_SAYS:
            return head_says(r, out);
        case API_MADE:
            return r->code == 204u ? text(out, "HTTP/1.1 204 No Content\r\n" CLOSES "\r\n")
                                   : (size_t)snprintf(out,
                                                      PAGE_PIECE_MAX,
                                                      "HTTP/1.1 %s" JSON_CLOSES "\r\n",
                                                      code_text(r->code));
        default:
            config_access_nonce_text(r->nonce, nonce);
            return (size_t)snprintf(out,
                                    PAGE_PIECE_MAX,
                                    "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Digest "
                                    "realm=\"" ACCESS_REALM "\", qop=\"auth\", algorithm=SHA-256, "
                                    "nonce=\"%s\"%s\r\nContent-Length: 0\r\n" CLOSES "\r\n",
                                    nonce,
                                    r->auth == 1u + ACCESS_STALE ? ", stale=true" : "");
    }
}

static size_t head(const struct config_page_request *r, char *out) {
    const bool ok = r->asks == ASKS_UNLOCK ? r->state == LOCK_WAITING
                                           : r->asks == ASKS_LOCK_STATE || r->asks == ASKS_LOCK;
    switch (r->answer) {
        /* It runs its own script alone, and in no other site's frame. It is there only compressed,
         * which every browser reads. */
        case PAGE:
            return text(out,
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                        "Content-Encoding: gzip\r\n"
                        "Cache-Control: no-store\r\nContent-Security-Policy: default-src "
                        "'none';img-src data:;"
                        "style-src 'unsafe-inline';script-src 'unsafe-inline';connect-src 'self';"
                        "frame-ancestors 'none';base-uri 'none';form-action 'none'\r\nConnection: "
                        "close\r\n\r\n");
        case LISTENER_LOG:
            /* Where the text begins, for the page to go on after it. */
            return (size_t)snprintf(out,
                                    PAGE_PIECE_MAX,
                                    LOG_TEXT "%sX-Log-At: %llu\r\n\r\n",
                                    r->keeps ? KEEPS : CLOSES,
                                    (unsigned long long)r->log_from);
        case STATUS:
        case LISTENER:
            return text(out, r->keeps ? JSON_OPEN KEEPS "\r\n" : JSON("200 OK"));
        case STATE:
            return text(out,
                        ok                       ? JSON("200 OK")
                        : r->asks == ASKS_UNLOCK ? JSON("409 Conflict")
                                                 : JSON("403 Forbidden"));
        case REFUSED:
            return text(out,
                        "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        case API:
        case API_SAME:
        case API_NOT_SHOWN:
        case API_SAYS:
        case API_MADE:
            return head_api(r, out);
        default:
            return text(out,
                        "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    }
}

extern const char config_html[], config_html_end[]; /* config_html.S, compressed */
#define PAGE_PIECE 300u

/* The page's key, or the integrations'. */
_Static_assert(LOCK_KEY_LEN == ACCESS_KEY_LEN, "one function writes both");
static int key_text(char *out, const uint8_t key[LOCK_KEY_LEN]) {
    for (unsigned i = 0; i < LOCK_KEY_LEN; i++) {
        snprintf(out + 2u * i, 3, "%02x", key[i]);
    }
    return 2 * (int)LOCK_KEY_LEN;
}

static size_t state(const struct config_page_request *r, char *out) {
    static const char *const NAMES[] = {
        [LOCK_LOCKED]   = "locked",
        [LOCK_WAITING]  = "waiting",
        [LOCK_UNLOCKED] = "unlocked",
        [LOCK_IN_USE]   = "in_use",
        [LOCK_CLASH]    = "clash",
        [LOCK_REST]     = "rest",
    };
    int n = snprintf(out, PAGE_PIECE_MAX, "{\"state\":\"%s\"", NAMES[r->state]);
    if (r->asks == ASKS_UNLOCK && r->state == LOCK_WAITING) {
        n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, ",\"key\":\"");
        n += key_text(out + n, r->key);
        n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "\"");
    }
    n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "}\n");
    return (size_t)n;
}

/* What was made: a zone, or a key. */
static size_t created(const struct config_page_request *r, char *out) {
    uint8_t key[ACCESS_KEY_LEN];
    if (r->code == 204u) {
        return 0;
    }
    if (!r->made_key || !config_access_get(key)) {
        return (size_t)snprintf(out, PAGE_PIECE_MAX, "{\"id\":%u}\n", r->zone);
    }
    const size_t n = text(out, "{\"key\":\"");
    const size_t k = (size_t)key_text(out + n, key);
    return n + k + text(out + n + k, "\"}\n");
}

/* The part ends where the log did when it was asked for, or it would never end. It ends sooner if
 * the lines have gone meanwhile: the page then sees the gap when it goes on. */
static size_t log_next(struct config_page_request *r, unsigned *in, char *out) {
    const uint64_t skip = (uint64_t)*in * PAGE_PIECE;
    uint64_t       at   = r->log_from + skip;
    if (at >= r->log_to) {
        return 0;
    }
    const uint64_t left = r->log_to - at;
    const size_t   n    = bridge_listener_get()->log_read(
        &at, out, left < PAGE_PIECE ? (size_t)left : (size_t)PAGE_PIECE);
    if (at != r->log_from + skip + n) {
        return 0;
    }
    ++*in;
    return n;
}

/* A piece that could not be sent is asked for again, and counts as it is then. If more than one is,
 * the tag is no good, and the program only gets a full answer once more than it had to. */
static size_t api_next(struct config_page_request *r, unsigned *in, char *out) {
    if (*in != r->piece) {
        r->sent  = r->now;
        r->piece = *in;
    }
    r->now         = r->sent;
    const size_t n = api_piece(r, in, out, &r->now);
    if (n == 0 && (r->now ^ moves) != r->sum) {
        moves++;
    }
    return n;
}

/* What the answer has at *at, after its header. */
static size_t part_next(struct config_page_request *r, unsigned *at, char *out) {
    unsigned in = *at - 1u; /* of the part's own */
    size_t   n  = 0;
    if (r->answer == PAGE) {
        const size_t all  = (size_t)(config_html_end - config_html);
        const size_t from = (size_t)in * PAGE_PIECE;
        if (from < all) {
            n = all - from < PAGE_PIECE ? all - from : PAGE_PIECE;
            memcpy(out, config_html + from, n);
            in++;
        }
    } else if (r->answer == LISTENER_LOG) {
        n = log_next(r, &in, out);
    } else if (r->answer == API) {
        n = api_next(r, &in, out);
    } else if ((r->answer == STATUS || r->answer == LISTENER || r->answer == STATE
                || r->answer == API_MADE)
               && in == 0) {
        n  = r->answer == STATUS     ? config_status_text(out)
             : r->answer == LISTENER ? config_listener_text(out)
             : r->answer == STATE    ? state(r, out)
                                     : created(r, out);
        in = 1;
    }
    *at = in + 1u;
    return n;
}

size_t config_page_next(struct config_page_request *r, unsigned *at, char *out) {
    static const char END[] = "0\r\n\r\n";
    if (!r->is_done) {
        r->is_done = true;
        act(r, out);
        r->keeps      = may_keep(r);
        r->is_chunked = r->keeps || (r->answer == API && r->is_1_1); /* a cut answer shows */
    }
    if (*at == 0) {
        *at = 1;
        return head(r, out);
    }
    if (!r->is_chunked) {
        return part_next(r, at, out);
    }
    if (*at == UINT_MAX) {
        return 0;
    }
    char         length[6];
    const size_t n = part_next(r, at, out + 5);
    if (n == 0) {
        *at = UINT_MAX;
        return text(out, END);
    }
    snprintf(length, sizeof length, "%03x\r\n", (unsigned)n & 0xFFFu);
    memcpy(out, length, 5);
    memcpy(out + 5 + n, "\r\n", 2);
    return n + 7u;
}

/* --- The board's side ---------------------------------------------------------- */
void config_page_poll(uint32_t now_ms) {
    clock_ms = now_ms;
    config_lock_poll(now_ms);
    if (pressed) {
        pressed = false;
        config_lock_press(now_ms);
    }
    waiting = config_lock_is_waiting();
}

void config_page_press(void) {
    pressed = true;
}

bool config_page_is_waiting(void) {
    return waiting;
}

bool config_page_light_is_on(uint32_t now_ms) {
    const uint32_t t = now_ms % 2000u;
    return waiting && (t < 200u || (t >= 400u && t < 600u));
}
