#include "config_page.h"

#include "bridge_listener.h"

#include "config/config_change.h"
#include "config/config_home.h"
#include "config/config_lock.h"
#include "config/config_schedule.h"
#include "config/config_status.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

_Static_assert(LOCK_KEY_LEN == sizeof((struct config_page_request *)0)->key, "config_page.h");
_Static_assert(CHANGE_TEXT_MAX == PAGE_BODY_MAX, "config_page.h");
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
    ASKS_HOME,
    ASKS_CHANGE,
    ASKS_SCHEDULES,
    ASKS_SCHEDULE, /* one room's */
    ASKS_PAGE
};
enum answer {
    NOT_FOUND,
    REFUSED,
    STATUS,
    LISTENER,
    LISTENER_LOG,
    STATE,
    HOME,
    RESULT,
    SCHEDULES,
    SCHEDULE,
    PAGE
};
enum header { NOT_SEEN, GOOD, BAD };

/* --- The request ------------------------------------------------------------- */
/* The room at the end of "GET /api/schedule/12 ". */
static bool room_read(const char *s, uint8_t *room) {
    unsigned v = 0, digits = 0;
    for (; *s >= '0' && *s <= '9' && digits < 3u; s++, digits++) {
        v = v * 10u + (unsigned)(*s - '0');
    }
    *room = (uint8_t)v;
    return digits != 0 && *s == ' ' && v <= BRIDGE_ZONE_NUMBER_MAX;
}

/* A place in the listener's log. */
static bool place_read(const char *s, uint64_t *place) {
    unsigned digits = 0;
    for (*place = 0; *s >= '0' && *s <= '9' && digits < 18u; s++, digits++) {
        *place = *place * 10u + (unsigned)(*s - '0');
    }
    return digits != 0 && *s == ' ';
}

static uint8_t asks_for(const char *line, uint8_t *room, uint64_t *place) {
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
        {"GET /api/home ", ASKS_HOME},
        {"POST /api/change ", ASKS_CHANGE},
        {"GET /api/schedules ", ASKS_SCHEDULES},
    };
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        if (strncmp(line, ALL[i].start, strlen(ALL[i].start)) == 0) {
            return ALL[i].asks;
        }
    }
    static const char ONE[] = "GET /api/schedule/", LOG[] = "GET /api/log/";
    if (strncmp(line, LOG, sizeof LOG - 1u) == 0 && place_read(line + sizeof LOG - 1u, place)) {
        return ASKS_LOG_FROM;
    }
    return strncmp(line, ONE, sizeof ONE - 1u) == 0 && room_read(line + sizeof ONE - 1u, room)
               ? ASKS_SCHEDULE
               : ASKS_OTHER;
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

/* PAGE_BODY_MAX for one that is too long or no number. */
static unsigned length_read(const char *s) {
    unsigned v = 0;
    if (*s == '\0') {
        return PAGE_BODY_MAX;
    }
    for (; *s >= '0' && *s <= '9' && v < PAGE_BODY_MAX; s++) {
        v = v * 10u + (unsigned)(*s - '0');
    }
    return *s == '\0' && v < PAGE_BODY_MAX ? v : PAGE_BODY_MAX;
}

static void line_take(struct config_page_request *r) {
    const char *v;
    if (!r->started) {
        r->started = true;
        r->asks    = asks_for(r->line, &r->room, &r->log_from);
        r->is_1_1  = !r->is_cut && r->n > 9u && strcmp(r->line + r->n - 9u, " HTTP/1.1") == 0;
    } else if ((v = value_of(r->line, "host")) != NULL) {
        r->host = r->host == NOT_SEEN && !r->is_cut && is_address(v) ? GOOD : BAD;
    } else if ((v = value_of(r->line, "x-config-key")) != NULL) {
        r->has_key = !r->is_cut && key_read(r->key, v);
        r->header  = r->header == NOT_SEEN && (r->has_key || strcmp(v, "none") == 0) ? GOOD : BAD;
    } else if ((v = value_of(r->line, "content-length")) != NULL) {
        const unsigned n = length_read(v);
        r->length        = r->length == NOT_SEEN && n < sizeof r->body ? GOOD : BAD;
        r->body_n        = r->length == GOOD ? (uint16_t)n : 0u;
    } else if (value_of(r->line, "transfer-encoding") != NULL
               || ((v = value_of(r->line, "connection")) != NULL
                   && strstr(v, "eep-") == NULL)) { /* "keep-alive", or it is closed */
        r->is_alone = true;
    }
}

static void change(struct config_page_request *r) {
    struct config_result out = {"not_a_change", 0};
    /* A NUL would hide what follows it. */
    if (r->length == GOOD && memchr(r->body, '\0', r->body_n) == NULL
        && config_change_make(r->body, clock_ms, &out) && strcmp(out.word, "ok") == 0) {
        config_lock_changed(clock_ms);
    }
    r->answer = RESULT;
    r->word   = out.word;
    r->room   = out.room;
}

/* Read once, so that a piece sent again is the same. */
static void schedule(struct config_page_request *r) {
    size_t n  = 0;
    r->word   = config_schedule_read(r->room, (uint8_t *)r->body, &n);
    r->room   = 0;
    r->body_n = (uint16_t)n;
    r->answer = strcmp(r->word, "ok") == 0 ? SCHEDULE : RESULT;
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

/* A browser sends a header of ours for another website only if the bridge agrees to it, when asked
 * with OPTIONS. It never does: that is answered with 404. */
static void act(struct config_page_request *r) {
    if (r->asks == ASKS_OTHER || r->asks == ASKS_STATUS) {
        r->answer = r->asks == ASKS_STATUS ? STATUS : NOT_FOUND;
        return;
    }
    if (r->asks == ASKS_LISTENER || r->asks == ASKS_LOG || r->asks == ASKS_LOG_FROM) {
        act_listener(r);
        return;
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
        } else if (r->asks == ASKS_HOME && r->state == LOCK_UNLOCKED) {
            r->answer = HOME;
        } else if (r->asks == ASKS_CHANGE && r->state == LOCK_UNLOCKED) {
            change(r);
        } else if (r->asks == ASKS_SCHEDULES && r->state == LOCK_UNLOCKED) {
            r->answer = SCHEDULES;
        } else if (r->asks == ASKS_SCHEDULE && r->state == LOCK_UNLOCKED) {
            schedule(r);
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
            r->body[r->in_n++] = (char)p[i];
            r->is_in           = r->in_n == r->body_n;
        } else if (p[i] == '\n') {
            if (r->n != 0 && r->line[r->n - 1u] == '\r') {
                r->n--;
            }
            if (r->n == 0 && r->started) {
                r->in_body = r->body_n != 0;
                r->is_in   = !r->in_body;
                continue;
            }
            r->line[r->n] = '\0';
            line_take(r);
            r->n      = 0;
            r->is_cut = false;
        } else if (r->n < sizeof r->line - 1u) {
            r->line[r->n++] = (char)p[i];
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
            || r->answer == HOME)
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

static size_t head(const struct config_page_request *r, char *out) {
    const bool ok = r->asks == ASKS_UNLOCK ? r->state == LOCK_WAITING
                                           : r->asks == ASKS_LOCK_STATE || r->asks == ASKS_LOCK;
    switch (r->answer) {
        case PAGE: /* it runs its own script alone, and in no other site's frame */
            return text(out,
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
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
        case HOME:
            return text(out, r->keeps ? JSON_OPEN KEEPS "\r\n" : JSON("200 OK"));
        case SCHEDULES:
        case SCHEDULE:
            return text(out, JSON("200 OK"));
        case STATE:
            return text(out,
                        ok                       ? JSON("200 OK")
                        : r->asks == ASKS_UNLOCK ? JSON("409 Conflict")
                                                 : JSON("403 Forbidden"));
        case RESULT:
            return text(out, strcmp(r->word, "ok") == 0 ? JSON("200 OK") : JSON("409 Conflict"));
        case REFUSED:
            return text(out,
                        "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        default:
            return text(out,
                        "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    }
}

extern const char config_html[], config_html_end[]; /* config_html.S */
#define PAGE_PIECE 300u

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
        for (unsigned i = 0; i < LOCK_KEY_LEN; i++) {
            n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "%02x", r->key[i]);
        }
        n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "\"");
    }
    n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "}\n");
    return (size_t)n;
}

static size_t result(const struct config_page_request *r, char *out) {
    const int n = snprintf(out, PAGE_PIECE_MAX, "{\"result\":\"%s\"", r->word);
    const int m =
        r->room != 0 ? snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, ",\"room\":%u", r->room) : 0;
    return (size_t)(n + m) + text(out + n + m, "}\n");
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
    } else if (r->answer == HOME) {
        n = config_home_next(&in, out);
    } else if (r->answer == SCHEDULES) {
        n = config_schedules_next(&in, clock_ms, out);
    } else if (r->answer == SCHEDULE) {
        n = config_schedule_next(&in, (const uint8_t *)r->body, r->body_n, out);
    } else if ((r->answer == STATUS || r->answer == LISTENER || r->answer == STATE
                || r->answer == RESULT)
               && in == 0) {
        n  = r->answer == STATUS     ? config_status_text(out)
             : r->answer == LISTENER ? config_listener_text(out)
             : r->answer == STATE    ? state(r, out)
                                     : result(r, out);
        in = 1;
    }
    *at = in + 1u;
    return n;
}

size_t config_page_next(struct config_page_request *r, unsigned *at, char *out) {
    static const char END[] = "0\r\n\r\n";
    if (!r->is_done) {
        r->is_done = true;
        act(r);
        r->keeps = may_keep(r);
    }
    if (*at == 0) {
        *at = 1;
        return head(r, out);
    }
    if (!r->keeps) {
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
