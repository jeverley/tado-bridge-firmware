/* Being found: answers what is asked over mDNS (RFC 6762, 6763) about the
 * bridge as one that can be paired, and as one that has paired. An answer
 * always tells everything about one of them, in one message. */
#include "mt.h"

#include <string.h>

/* What is told: 0 while the window is open, then one for each app. */
#define SERVICES  (1u + MT_APPS)
#define TTL_HOST  120u
#define TTL_MORE  4500u
#define NAME_ROOM 96u

enum { T_PTR = 12, T_TXT = 16, T_AAAA = 28, T_SRV = 33, T_ANY = 255 };

static uint8_t            due;      /* which to tell everyone, a bit each */
static uint8_t            announce; /* and how often still */
static uint32_t           at;
static struct matter_addr one; /* one that asked for itself alone; port 0: none */
static uint8_t            one_due;
static uint16_t           one_id;
static uint64_t           instance; /* the name while pairing, new with each window */
/* The apps that left, until that is said. All can go at the same moment. The last one stands in for
 * a service with the number LEFT. */
#define LEFT SERVICES
static struct {
    uint64_t node;
    uint8_t  app[8];
} gone[MT_APPS];
static uint8_t gone_n;

static size_t hex(char *out, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        out[i] = "0123456789ABCDEF"[v >> (4u * (n - 1u - i)) & 15u];
    }
    return n;
}

static uint64_t big(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    while (n-- > 0u) {
        v = v << 8 | *p++;
    }
    return v;
}

static bool is_there(unsigned s) {
    return s == 0u ? matter_window_is_open() : mt_apps[s - 1u].index != 0u;
}

/* --- Names, as DNS writes them ----------------------------------------------- */
struct name {
    uint8_t p[NAME_ROOM];
    size_t  n;
};

static void label(struct name *d, const char *s, size_t n) {
    if (n > 63u || d->n + n + 2u > sizeof d->p) {
        return;
    }
    d->p[d->n++] = (uint8_t)n;
    memcpy(d->p + d->n, s, n);
    d->n += n;
    d->p[d->n] = 0;
}

static void service(struct name *d, unsigned s) {
    label(d, s == 0u ? "_matterc" : "_matter", s == 0u ? 8 : 7);
    label(d, s == 0u ? "_udp" : "_tcp", 4);
    label(d, "local", 5);
}

static void host(struct name *d) {
    char    t[12];
    uint8_t mac[6];
    matter_port_mac(mac);
    label(d, t, hex(t, big(mac, 6), 12));
    label(d, "local", 5);
}

static void whole(struct name *d, unsigned s) {
    char t[33];
    if (s == 0u) {
        label(d, t, hex(t, instance, 16));
    } else {
        const uint8_t *c = s == LEFT ? gone[gone_n - 1u].app : mt_apps[s - 1u].compressed;
        (void)hex(t, big(c, 8), 16);
        t[16] = '-';
        (void)hex(t + 17, s == LEFT ? gone[gone_n - 1u].node : mt_apps[s - 1u].node, 16);
        label(d, t, 33);
    }
    service(d, s);
}

/* The narrower lists it is in: by a part of the code, by app. */
static bool narrower(struct name *d, unsigned s, unsigned i) {
    char   t[20] = "_";
    size_t n     = 2;
    if (s != 0u) {
        if (i != 0u) {
            return false;
        }
        t[1] = 'I';
        n += hex(t + 2, big(s == LEFT ? gone[gone_n - 1u].app : mt_apps[s - 1u].compressed, 8), 16);
    } else if (i < 2u) {
        unsigned v = i == 0u ? mt_window_discriminator : mt_window_discriminator >> 8;
        char     b[4];
        unsigned k = sizeof b;
        do {
            b[--k] = (char)('0' + v % 10u);
            v /= 10u;
        } while (v != 0u);
        t[1] = i == 0u ? 'L' : 'S';
        memcpy(t + 2, b + k, sizeof b - k);
        n += sizeof b - k;
    } else if (i == 2u) {
        memcpy(t + 1, "CM", 2);
        n = 3;
    } else {
        return false;
    }
    label(d, t, n);
    label(d, "_sub", 4);
    service(d, s);
    return true;
}

/* --- Questions ---------------------------------------------------------------- */
#define LONGEST 255u /* the standard's longest */
/* Follows pointers, only ever backwards. The place after the name in the
 * message, or 0 if it is not well formed. */
static size_t name_read(struct name *d, const uint8_t *m, size_t n, size_t p) {
    size_t after = 0, last = p, length = 0;
    d->n    = 0;
    d->p[0] = 0;
    for (;;) {
        if (p >= n) {
            return 0;
        }
        uint8_t c = m[p];
        if (c >= 0xC0u) {
            if (p + 1u >= n) {
                return 0;
            }
            size_t to = (size_t)(c & 0x3Fu) << 8 | m[p + 1u];
            if (after == 0u) {
                after = p + 2u;
            }
            /* Each costs as much as a label of 8, so that a chain of them ends too. */
            length += 8u;
            if (to >= last || length > LONGEST) {
                return 0;
            }
            p = last = to;
        } else if (c > 63u) {
            return 0;
        } else if (c == 0u) {
            return after != 0u ? after : p + 1u;
        } else {
            length += 1u + (size_t)c;
            if (p + 1u + c > n || length > LONGEST) {
                return 0;
            }
            if (d->n + c + 2u > sizeof d->p) {
                d->n = sizeof d->p; /* longer than any of ours: it matches none */
            } else {
                label(d, (const char *)m + p + 1u, c);
            }
            p += 1u + (size_t)c;
        }
    }
}

static bool same(const struct name *a, const struct name *b) {
    if (a->n != b->n) {
        return false;
    }
    for (size_t i = 0; i < a->n; i++) {
        uint8_t x = a->p[i], y = b->p[i];
        x = x >= 'A' && x <= 'Z' ? (uint8_t)(x + 32) : x;
        y = y >= 'A' && y <= 'Z' ? (uint8_t)(y + 32) : y;
        if (x != y) {
            return false;
        }
    }
    return true;
}

/* Whether it can be a name of ours at all. An app may ask for a hundred kinds of
 * device in one go, and most questions end here. */
static bool may_be_ours(const struct name *q, uint16_t type) {
    if (q->p[0] == 33u) {
        /* Fabric and node: an app asks for all its devices like this. */
        uint64_t node = 0;
        for (unsigned i = 18; i < 34u; i++) {
            uint8_t c = q->p[i];
            node      = node << 4 | (c <= '9' ? c & 15u : (c & 15u) + 9u);
        }
        bool is = false;
        for (unsigned i = 0; i < MT_APPS; i++) {
            is |= mt_apps[i].index != 0u && mt_apps[i].node == node;
        }
        return is;
    }
    if (type == T_AAAA || type == T_ANY) {
        return true;
    }
    for (size_t i = 0; i < q->n; i += 1u + (size_t)q->p[i]) {
        static const char matter[] = "_matter";
        unsigned          k        = 0;
        while (k < 7u && i + 1u + k < q->n && (q->p[i + 1u + k] | 0x20) == (matter[k] | 0x20)) {
            k++;
        }
        if (k == 7u && q->p[i] >= 7u) {
            return true;
        }
    }
    return false;
}

static bool is_asked(const struct name *q, uint16_t type, unsigned s) {
    struct name d = {.n = 0};
    if (type == T_PTR || type == T_ANY) {
        service(&d, s);
        if (same(q, &d)) {
            return true;
        }
        for (unsigned i = 0;; i++) {
            d.n = 0;
            if (!narrower(&d, s, i)) {
                break;
            }
            if (same(q, &d)) {
                return true;
            }
        }
    }
    if (type == T_SRV || type == T_TXT || type == T_ANY) {
        d.n = 0;
        whole(&d, s);
        if (same(q, &d)) {
            return true;
        }
    }
    if (type == T_AAAA || type == T_ANY) {
        d.n = 0;
        host(&d);
        return same(q, &d);
    }
    return false;
}

/* So many of a datagram are compared with all names. Each app that is there asks for
 * a few at a time. */
#define LOOKED_AT 16u

void matter_mdns_receive(const struct matter_addr *from, const void *data, size_t n) {
    const uint8_t *m = data;
    if (n < 12u || (m[2] & 0xF8u) != 0u) { /* questions alone */
        return;
    }
    unsigned questions = (unsigned)(m[4] << 8 | m[5]);
    size_t   p         = 12;
    uint8_t  asked     = 0;
    unsigned looked    = 0;
    for (; questions > 0u && looked < LOOKED_AT; questions--) {
        struct name q;
        p = name_read(&q, m, n, p);
        if (p == 0u || p + 4u > n) {
            return;
        }
        uint16_t type = (uint16_t)(m[p] << 8 | m[p + 1u]);
        p += 4;
        if (!may_be_ours(&q, type)) {
            continue;
        }
        looked++;
        for (unsigned s = 0; s < SERVICES; s++) {
            if (is_there(s) && is_asked(&q, type, s)) {
                asked |= (uint8_t)(1u << s);
            }
        }
    }
    if (asked == 0u) {
        return;
    }
    if (from->port != MATTER_PORT_MDNS) {
        /* One that asks from a port of its own hears the answer there. */
        one     = *from;
        one_due = asked;
        one_id  = (uint16_t)(m[0] << 8 | m[1]);
        return;
    }
    uint32_t r;
    matter_port_random(&r, sizeof r);
    r = mt_now + 20u + r % 100u; /* others may answer too */
    if (due == 0u || (int32_t)(at - r) > 0) {
        at = r;
    }
    due |= asked;
}

/* --- Answers ------------------------------------------------------------------ */
struct record {
    struct mt_writer w;
    size_t           length;
    uint16_t         count;
};

static void put16(struct mt_writer *w, unsigned v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    mt_put_raw(w, b, 2);
}

static void name_put(struct mt_writer *w, const struct name *d) {
    mt_put_raw(w, d->p, d->n + 1u);
}

static void
begin(struct record *r, const struct name *d, uint16_t type, bool unique, uint32_t ttl) {
    name_put(&r->w, d);
    put16(&r->w, type);
    put16(&r->w, unique ? 0x8001u : 1u);
    put16(&r->w, ttl >> 16);
    put16(&r->w, ttl & 0xFFFFu);
    r->length = r->w.n;
    put16(&r->w, 0);
}

static void end(struct record *r) {
    size_t n = r->w.n - r->length - 2u;
    if (!r->w.full) {
        r->w.p[r->length]      = (uint8_t)(n >> 8);
        r->w.p[r->length + 1u] = (uint8_t)n;
        r->count++;
    }
}

static void text(struct record *r, const char *s, uint32_t v, bool number) {
    char     t[24];
    size_t   n = strlen(s);
    char     b[10];
    unsigned k = sizeof b;
    memcpy(t, s, n);
    if (number) {
        do {
            b[--k] = (char)('0' + v % 10u);
            v /= 10u;
        } while (v != 0u);
        memcpy(t + n, b + k, sizeof b - k);
        n += sizeof b - k;
    }
    const uint8_t len = (uint8_t)n;
    mt_put_raw(&r->w, &len, 1);
    mt_put_raw(&r->w, t, n);
}

static size_t compose(uint8_t *buf, size_t max, unsigned s, uint16_t id, bool bye) {
    struct record r = {.count = 0};
    struct name   d = {.n = 0}, me = {.n = 0};
    uint32_t      more = bye ? 0u : TTL_MORE, near = bye ? 0u : TTL_HOST;
    mt_writer_init(&r.w, buf, max);
    put16(&r.w, id);
    put16(&r.w, 0x8400u); /* an answer, and from the one that knows */
    for (unsigned i = 0; i < 4u; i++) {
        put16(&r.w, 0);
    }
    whole(&me, s);
    service(&d, s);
    begin(&r, &d, T_PTR, false, more);
    name_put(&r.w, &me);
    end(&r);
    for (unsigned i = 0;; i++) {
        d.n = 0;
        if (!narrower(&d, s, i)) {
            break;
        }
        begin(&r, &d, T_PTR, false, more);
        name_put(&r.w, &me);
        end(&r);
    }
    begin(&r, &me, T_SRV, true, near);
    put16(&r.w, 0);
    put16(&r.w, 0);
    put16(&r.w, MATTER_PORT);
    d.n = 0;
    host(&d);
    name_put(&r.w, &d);
    end(&r);
    begin(&r, &me, T_TXT, true, more);
    if (s == 0u) {
        text(&r, "D=", mt_window_discriminator, true);
        text(&r, "CM=", mt_window_index() == 0u ? 1u : 2u, true);
        text(&r, "VP=65521+", MT_PRODUCT, true);
        text(&r, "DT=14", 0, false);
        text(&r, "PH=33", 0, false);
    }
    text(&r, "SII=", MT_RETRY_MS, true);
    text(&r, "SAI=", MT_RETRY_MS, true);
    text(&r, "T=0", 0, false);
    end(&r);
    uint8_t ip[16];
    for (unsigned i = 0; !bye && matter_port_address(i, ip); i++) {
        begin(&r, &d, T_AAAA, true, near);
        mt_put_raw(&r.w, ip, sizeof ip);
        end(&r);
    }
    if (r.w.full) {
        return 0;
    }
    buf[6] = (uint8_t)(r.count >> 8);
    buf[7] = (uint8_t)r.count;
    return r.w.n;
}

static bool tell(const struct matter_addr *to, unsigned s, uint16_t id, bool bye) {
    /* Put together where received messages go, when none is there. */
    size_t n = compose(mt_rx.buf, sizeof mt_rx.buf, s, id, bye);
    if (n != 0u) {
        matter_port_send(to, true, mt_rx.buf, n);
    }
    return true;
}

static const struct matter_addr everyone = {
    {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfb}, MATTER_PORT_MDNS};

void mt_mdns_announce(void) {
    if (matter_window_is_open()) {
        if (instance == 0u) {
            matter_port_random(&instance, sizeof instance);
        }
    } else {
        instance = 0;
    }
    due      = (1u << SERVICES) - 1u;
    announce = 3;
    at       = mt_now;
}

void matter_address_changed(void) {
    mt_touch(0, MT_C_NETWORK);
    mt_mdns_announce();
}

/* Only noted here: it is put together where a message may be waiting, or be worked on. */
void mt_mdns_goodbye(uint64_t node, const uint8_t compressed[8]) {
    if (gone_n < MT_APPS) { /* else it is found out when the time of its record is over */
        gone[gone_n].node = node;
        memcpy(gone[gone_n].app, compressed, 8);
        gone_n++;
    }
}

bool mt_mdns_poll(void) {
    if (gone_n != 0u) {
        (void)tell(&everyone, LEFT, 0, true);
        gone_n--;
        return true;
    }
    for (unsigned s = 0; s < SERVICES; s++) {
        if ((one_due >> s & 1u) != 0u) {
            one_due &= (uint8_t)~(1u << s);
            return is_there(s) && tell(&one, s, one_id, false);
        }
    }
    if (due == 0u || !mt_due(at)) {
        return false;
    }
    for (unsigned s = 0; s < SERVICES; s++) {
        if ((due >> s & 1u) != 0u) {
            due &= (uint8_t)~(1u << s);
            if (is_there(s)) {
                (void)tell(&everyone, s, 0, false);
            }
            if (due != 0u) {
                return true;
            }
        }
    }
    if (announce != 0u && --announce != 0u) { /* three times, as one may be lost */
        due = (1u << SERVICES) - 1u;
        at  = mt_now + 1000u;
    }
    return true;
}

uint32_t mt_mdns_next(void) {
    return gone_n != 0u || one_due != 0u ? 0u
           : due == 0u                   ? UINT32_MAX
           : mt_due(at)                  ? 0u
                                         : at - mt_now;
}
