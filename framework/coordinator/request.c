/* What a device gets for a request with no server
 * (framework/coordinator/request.h). */
#include "coordinator/request.h"

#include <string.h>

#define COAP_DELETE COAP_CODE(0, 4)

#define TAG_SESSION  0x025Eu
#define TAG_LIFETIME 0x025Fu
#define TIME_TAG     0x0Du /* protobuf field 1, fixed32 (PROTOCOL.md:1385) */
/* As the cloud's: a device signs in again 2 minutes before it ends. */
#define LIFETIME_MIN 1440u

#define SEGS_MAX 6u
#define ETAG_MAX 8u

struct seg {
    const uint8_t *p;
    size_t         n;
};

struct path {
    struct seg s[SEGS_MAX];
    unsigned   n;
};

/* The Uri-Path segments; one too long for any known request has n = 0. */
static void path_of(const struct coap_msg *m, struct path *p) {
    size_t         pos = 0, vl;
    unsigned       num = 0;
    const uint8_t *v;
    p->n = 0;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num != COAP_OPT_URI_PATH) {
            continue;
        }
        if (p->n == SEGS_MAX) {
            p->n = 0;
            return;
        }
        p->s[p->n++] = (struct seg){v, vl};
    }
}

static bool is(const struct path *p, unsigned i, const char *name) {
    return i < p->n && p->s[i].n == strlen(name) && memcmp(p->s[i].p, name, p->s[i].n) == 0;
}

static bool last_is(const struct path *p, const char *name) {
    return p->n != 0 && is(p, p->n - 1u, name);
}

static bool option(const struct coap_msg *m, unsigned want, const uint8_t **v, size_t *vl) {
    size_t   pos = 0;
    unsigned num = 0;
    while (coap_next_option(m, &pos, &num, v, vl)) {
        if (num == want) {
            return true;
        }
    }
    *v  = NULL;
    *vl = 0;
    return false;
}

/* What a device sends unasked: its own reports under d/<serial>, the
 * zone's and the circuit's activity and all of h/<home>/hvac. */
static bool report(const struct path *p) {
    static const char *const names[] = {"sen",
                                        "act",
                                        "mnt",
                                        "err",
                                        "fallback",
                                        "neighbors",
                                        "drv",
                                        "beep",
                                        "currentlog",
                                        "factoryreset"};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (last_is(p, names[i])) {
            return true;
        }
    }
    return (last_is(p, "state") && is(p, p->n - 2u, "fw"))
           || (last_is(p, "result") && is(p, p->n - 2u, "selftest"))
           || (is(p, 0, "h") && (is(p, 2, "hvac") || is(p, 2, "heatsource")));
}

static void begin(struct coap_writer *w, uint8_t *out, const struct coap_msg *m, uint8_t code) {
    coap_begin(w, out, REQUEST_ANSWER_MAX, COAP_ACK, code, m->mid, m->token, m->tkl);
}

static size_t bare(uint8_t *out, const struct coap_msg *m, uint8_t code) {
    struct coap_writer w;
    begin(&w, out, m, code);
    return w.overflow ? 0u : w.len;
}

/* 2.03 as the cloud's: the request's ETag and, if block, its Block2. */
static size_t
valid(uint8_t *out, const struct coap_msg *m, const uint8_t *tag, size_t tl, bool block) {
    struct coap_writer w;
    const uint8_t     *v;
    size_t             vl;
    begin(&w, out, m, COAP_VALID);
    if (tl != 0) {
        coap_option(&w, COAP_OPT_ETAG, tag, tl);
    }
    if (block && option(m, COAP_OPT_BLOCK2, &v, &vl) && vl <= 3u) {
        coap_option(&w, COAP_OPT_BLOCK2, v, vl);
    }
    return w.overflow ? 0u : w.len;
}

static size_t sign_in(uint8_t *out, const struct coap_msg *m, const uint8_t iid[8]) {
    /* The device's own address as the session ID: always the same, so a
     * restart of the bridge changes nothing. */
    uint8_t            b[16];
    size_t             n       = 0;
    const uint8_t      life[2] = {LIFETIME_MIN >> 8, LIFETIME_MIN & 0xFFu};
    struct coap_writer w;
    (void)tlv_put(b, sizeof b, &n, TAG_SESSION, iid, 8);
    (void)tlv_put(b, sizeof b, &n, TAG_LIFETIME, life, sizeof life);
    begin(&w, out, m, COAP_CONTENT);
    coap_payload(&w, b, n);
    return w.overflow ? 0u : w.len;
}

static size_t time_is(uint8_t *out, const struct coap_msg *m, uint32_t t) {
    const uint8_t b[5] = {
        TIME_TAG, (uint8_t)t, (uint8_t)(t >> 8), (uint8_t)(t >> 16), (uint8_t)(t >> 24)};
    struct coap_writer w;
    begin(&w, out, m, COAP_CONTENT);
    coap_payload(&w, b, sizeof b);
    return w.overflow ? 0u : w.len;
}

/* The first read of a document the device already holds: from block 0, with
 * its ETag. One without an ETag is new or was reset, and one at a later
 * block was cut off in the middle of the server's; a 2.03 would leave
 * either with half a configuration. */
static bool holds(const struct coap_msg *m, const uint8_t **tag, size_t *tl) {
    uint32_t           num  = 0;
    bool               more = false;
    unsigned           szx  = 0;
    enum coap_block_rc b    = coap_block(m, COAP_OPT_BLOCK2, &num, &more, &szx);
    return option(m, COAP_OPT_ETAG, tag, tl) && *tl >= 1u && *tl <= ETAG_MAX && b != COAP_BLOCK_BAD
           && num == 0;
}

enum request_kind request_answer(const uint8_t          iid[8],
                                 const struct coap_msg *m,
                                 const uint32_t        *unix_s,
                                 uint8_t                out[REQUEST_ANSWER_MAX],
                                 size_t                *len) {
    struct path    p;
    const uint8_t *tag = NULL;
    size_t         tl  = 0;
    *len               = 0;
    if (m->type != COAP_CON) {
        return REQUEST_NOTHING;
    }
    if (m->code == 0 || m->code >> 5 >= 2u) {
        /* A ping (RFC 7252 4.3) or a separate response (5.2.2), such as
         * one to a server that is gone: without this it comes again. */
        struct coap_writer w;
        coap_begin(&w,
                   out,
                   REQUEST_ANSWER_MAX,
                   m->code == 0 ? COAP_RST : COAP_ACK,
                   0,
                   m->mid,
                   (const uint8_t *)"",
                   0);
        *len = w.len;
        return REQUEST_CLOSED;
    }
    path_of(m, &p);
    const bool get = m->code == COAP_GET, put = m->code == COAP_PUT || m->code == COAP_POST;
    const bool zone = p.n == 5u && is(&p, 0, "h") && is(&p, 2, "z");

    if (m->code == COAP_POST && p.n == 2u && is(&p, 0, "auth")
        && (is(&p, 1, "token") || is(&p, 1, "key"))) {
        *len = sign_in(out, m, iid);
        return REQUEST_SIGN_IN;
    }
    if (get && p.n == 1u && is(&p, 0, "time")) {
        if (unix_s == NULL) {
            return REQUEST_NO_TIME;
        }
        *len = time_is(out, m, *unix_s);
        return REQUEST_TIME;
    }
    if (get
        && ((p.n == 3u && is(&p, 0, "d"))
            || (p.n == 5u && is(&p, 0, "h") && (is(&p, 2, "z") || is(&p, 2, "c"))))
        && last_is(&p, "config")) {
        if (!holds(m, &tag, &tl)) {
            *len = bare(out, m, COAP_UNAVAILABLE);
            return REQUEST_NO_DOCUMENT;
        }
        *len = valid(out, m, tag, tl, true);
        return REQUEST_KEEP;
    }
    /* The schedule and the child lock: 2.03 with or without an ETag. An empty
     * schedule would stop the stored one (PROTOCOL.md:582-585), and a lock
     * state is not known here, so none is claimed. */
    if (get && (last_is(&p, "sched") || (p.n == 3u && is(&p, 0, "d") && is(&p, 2, "lock")))) {
        if (option(m, COAP_OPT_ETAG, &tag, &tl) && tl > ETAG_MAX) {
            tl = 0;
        }
        *len = valid(out, m, tag, tl, last_is(&p, "lock"));
        return REQUEST_KEEP;
    }
    if (get && zone && is(&p, 4, "s")) {
        *len = bare(out, m, COAP_CONTENT);
        return REQUEST_ZONE_STATE;
    }
    if (zone && (m->code == COAP_PUT || m->code == COAP_DELETE)
        && (is(&p, 4, "overlay") || is(&p, 4, "ow"))) {
        *len = bare(out, m, COAP_CONTENT);
        return is(&p, 4, "ow") ? REQUEST_WINDOW : REQUEST_DIAL;
    }
    if (put && report(&p)) {
        *len = bare(out, m, COAP_CHANGED);
        return REQUEST_REPORT;
    }
    *len = bare(out, m, COAP_NOT_FOUND);
    return REQUEST_UNKNOWN;
}

void request_path_format(const struct coap_msg *m, char *out, size_t cap) {
    size_t         pos = 0, vl, n = 0;
    unsigned       num = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num != COAP_OPT_URI_PATH) {
            continue;
        }
        unsigned digits = 0;
        for (size_t i = 0; i < vl; i++) {
            digits += v[i] >= '0' && v[i] <= '9';
        }
        if (digits >= 3u) {
            v  = (const uint8_t *)"*";
            vl = 1;
        }
        if (n + vl + 2u > cap) {
            break;
        }
        if (n) {
            out[n++] = '/';
        }
        for (size_t i = 0; i < vl; i++) {
            out[n++] = v[i] > 0x20u && v[i] < 0x7Fu ? (char)v[i] : '?';
        }
    }
    if (cap) {
        out[n] = 0;
    }
}
