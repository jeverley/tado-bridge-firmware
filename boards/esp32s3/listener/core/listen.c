/* The listener. See listen.h. */
#include "listen.h"

#include "coap.h"
#include "lowpan.h"
#include "pair.h"

#include "mbedtls/platform_util.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define RECEIVERS       16u /* devices whose messages in parts are joined at once */
#define NAMES           64u
#define RECENT          64u
#define FRAME_MS        10000u /* the radio sends a frame again within seconds */
#define MESSAGE_MS      60000u /* a device sends a whole message again within a minute */
#define LISTEN_LINE_MAX 6000u
#define SERIAL_KIND     2u
#define ASKED           16u /* sign-ins and pairings that wait for their answer */

/* --- State ------------------------------------------------------------------ */
struct receiver {
    bool                used;
    uint8_t             addr[MAC_EUI_LEN];
    uint32_t            used_ms;
    struct lowpan_reasm parts;
};
struct memory {
    struct receiver receiver[RECEIVERS];
    char            line[LISTEN_LINE_MAX];
};
/* What was heard lately, to know a repeat. */
struct recent {
    bool     used;
    uint32_t sum, at_ms;
    uint16_t len;
};

static struct {
    struct memory        *mem;
    struct listen_secret  secret;
    struct ccm_key        net, pairing;
    enum listen_key_state state;
    bool                  save;
    struct listen_counts  n;
    struct recent         frames[RECENT], messages[RECENT];
    unsigned              frame_at, message_at;
    struct {
        bool    used;
        uint8_t addr[MAC_EUI_LEN];
        char    kind[SERIAL_KIND + 1u];
    } names[NAMES];
    unsigned name_at;
    struct asked {
        bool     used;
        uint8_t  by[MAC_EUI_LEN], of[MAC_EUI_LEN];
        uint16_t mid;
        uint8_t  tkl, token[8];
    } asked[ASKED];
    unsigned asked_at;
} s;

size_t listen_memory_size(void) {
    return sizeof(struct memory);
}

void listen_init(void *memory, const struct listen_secret *saved) {
    mbedtls_platform_zeroize(&s, sizeof s);
    s.mem = memory;
    memset(s.mem, 0, sizeof *s.mem);
    ccm_set_key(&s.pairing, pair_static_key);
    if (saved != NULL) {
        s.secret = *saved;
        ccm_set_key(&s.net, s.secret.key);
        s.state = LISTEN_KEY_FOUND;
    }
}

enum listen_key_state listen_key_state(void) {
    return s.state;
}
const struct listen_counts *listen_counts(void) {
    return &s.n;
}
bool listen_secret_take(struct listen_secret *out) {
    if (!s.save) {
        return false;
    }
    s.save = false;
    *out   = s.secret;
    return true;
}

/* --- Repeats ---------------------------------------------------------------- */
static uint32_t sum_add(uint32_t h, const uint8_t *p, size_t n) { /* FNV-1a */
    while (n--) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

/* Heard within for_ms; if not, it is noted. */
static bool heard(struct recent        *list,
                  unsigned             *at,
                  const uint8_t         dst[MAC_EUI_LEN],
                  const uint8_t         src[MAC_EUI_LEN],
                  const struct ccm_key *key,
                  const uint8_t        *p,
                  size_t                n,
                  uint32_t              now_ms,
                  uint32_t              for_ms) {
    const uint8_t under = key == &s.pairing;
    uint32_t      sum   = sum_add(2166136261u, dst, MAC_EUI_LEN);
    sum                 = sum_add(sum, src, MAC_EUI_LEN);
    sum                 = sum_add(sum, &under, 1);
    sum                 = sum_add(sum, p, n);
    for (unsigned i = 0; i < RECENT; i++) {
        if (list[i].used && list[i].sum == sum && list[i].len == n
            && now_ms - list[i].at_ms < for_ms) {
            list[i].at_ms = now_ms;
            return true;
        }
    }
    list[*at] = (struct recent){.used = true, .sum = sum, .at_ms = now_ms, .len = (uint16_t)n};
    *at       = (*at + 1u) % RECENT;
    return false;
}

/* --- Who is who ------------------------------------------------------------- */
/* tado's serials: two letters, then 9 to 11 digits or letters (bridge/model/device.h). */
static bool is_serial(const uint8_t *p, size_t n) {
    if (n < 11u || n > 13u) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const bool letter = p[i] >= 'A' && p[i] <= 'Z';
        const bool digit  = p[i] >= '0' && p[i] <= '9';
        if (!letter && (i < SERIAL_KIND || !digit)) {
            return false;
        }
    }
    return true;
}

static const char *kind_name(const char *kind) {
    static const struct {
        char        kind[SERIAL_KIND + 1u];
        const char *name;
    } known[] = {{"VA", "valve"},
                 {"RU", "thermostat"},
                 {"SU", "sensor"},
                 {"BP", "receiver"},
                 {"BR", "receiver"}};
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (memcmp(known[i].kind, kind, SERIAL_KIND) == 0) {
            return known[i].name;
        }
    }
    return kind; /* one that is not known here: its two letters */
}

static void name_learn(const uint8_t addr[MAC_EUI_LEN], const uint8_t *serial) {
    unsigned i = 0;
    while (i < NAMES && !(s.names[i].used && memcmp(s.names[i].addr, addr, MAC_EUI_LEN) == 0)) {
        i++;
    }
    if (i == NAMES) {
        i         = s.name_at;
        s.name_at = (s.name_at + 1u) % NAMES;
    }
    s.names[i].used = true;
    memcpy(s.names[i].addr, addr, MAC_EUI_LEN);
    memcpy(s.names[i].kind, serial, SERIAL_KIND);
}

static bool is_bridge(const uint8_t addr[MAC_EUI_LEN]) {
    return s.secret.has_bridge && memcmp(addr, s.secret.bridge, MAC_EUI_LEN) == 0;
}

static void bridge_learn(const uint8_t addr[MAC_EUI_LEN]) {
    if (!is_bridge(addr)) {
        memcpy(s.secret.bridge, addr, MAC_EUI_LEN);
        s.secret.has_bridge = true;
        s.save              = s.state != LISTEN_KEY_NONE;
    }
}

/* --- The line --------------------------------------------------------------- */
struct line {
    char  *b;
    size_t n;
    bool   full;
};

static void put(struct line *l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct line *l, const char *fmt, ...) {
    va_list ap;
    if (l->full) {
        return;
    }
    va_start(ap, fmt);
    const int k = vsnprintf(l->b + l->n, LISTEN_LINE_MAX - l->n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= LISTEN_LINE_MAX - l->n) {
        l->full = true; /* what did not fit whole is left out */
    } else {
        l->n += (size_t)k;
    }
}

static void put_hex(struct line *l, const uint8_t *p, size_t n) {
    static const char digit[] = "0123456789abcdef";
    if (l->full || 2u * n >= LISTEN_LINE_MAX - l->n) {
        l->full = true;
        return;
    }
    while (n--) {
        l->b[l->n++] = digit[*p >> 4];
        l->b[l->n++] = digit[*p++ & 15u];
    }
}

/* Text from the air: only what can do no harm on a page or in a terminal. */
static void put_text(struct line *l, const uint8_t *p, size_t n) {
    for (; n > 0; n--, p++) {
        const bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')
                           || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.'
                           || *p == '=';
        if (plain) {
            put(l, "%c", *p);
        } else {
            put(l, "%%%02x", *p);
        }
    }
}

static void put_name(struct line *l, const uint8_t addr[MAC_EUI_LEN]) {
    const char *name = "device";
    if (is_bridge(addr)) {
        put(l, "bridge");
        return;
    }
    for (unsigned i = 0; i < NAMES; i++) {
        if (s.names[i].used && memcmp(s.names[i].addr, addr, MAC_EUI_LEN) == 0) {
            name = kind_name(s.names[i].kind);
        }
    }
    put(l, "%s-%02x%02x", name, addr[1], addr[0]);
}

/* A code of requests by name, any other as 2.05. */
static void put_code(struct line *l, uint8_t code) {
    static const char *const method[] = {"empty", "GET", "POST", "PUT", "DELETE"};
    if (code < sizeof method / sizeof method[0]) {
        put(l, " %s", method[code]);
    } else {
        put(l, " %u.%02u", code >> 5, code & 31u);
    }
}

/* --- What is left out ------------------------------------------------------- */
static bool is_secret_tag(uint16_t tag) {
    static const uint16_t secret[] = {0x0003, 0x0007, 0x0012, 0x025E, 0x0261, 0x0262};
    for (unsigned i = 0; i < sizeof secret / sizeof secret[0]; i++) {
        if (secret[i] == tag) {
            return true;
        }
    }
    return false;
}

static bool contains(const uint8_t *p, size_t n, const char *word) {
    const size_t w = strlen(word);
    for (size_t i = 0; i + w <= n; i++) {
        if (memcmp(p + i, word, w) == 0) {
            return true;
        }
    }
    return false;
}

static bool holds_key(const uint8_t *p, size_t n) {
    for (size_t i = 0; s.state != LISTEN_KEY_NONE && i + CCM_KEY_LEN <= n; i++) {
        if (memcmp(p + i, s.secret.key, CCM_KEY_LEN) == 0) {
            return true;
        }
    }
    return false;
}

/* In a payload that is not a whole list of tags: something that looks like a secret
 * one. It may be cut off at the end. */
static bool may_hold_secret(const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 3u <= n; i++) {
        if (is_secret_tag((uint16_t)(p[i] << 8 | p[i + 1u])) && p[i + 2u] >= 8u
            && p[i + 2u] <= 32u) {
            return true;
        }
    }
    return false;
}

static bool is_tag_list(const uint8_t *p, size_t n) {
    size_t i = 0;
    while (i + 3u <= n) {
        i += 3u + p[i + 2u];
    }
    return n > 0 && i == n;
}

/* A value that is a list of tags itself. Only a whole one, as a schedule can look like a part. */
static bool is_secret_list(const uint8_t *p, size_t n) {
    bool secret = false;
    for (size_t i = 0; i + 3u <= n; i += 3u + p[i + 2u]) {
        secret = secret || is_secret_tag((uint16_t)(p[i] << 8 | p[i + 1u]));
    }
    return secret && is_tag_list(p, n);
}

static void put_payload(struct line *l, const uint8_t *p, size_t n, bool hide) {
    if (n == 0) {
        return;
    }
    const bool list = is_tag_list(p, n);
    if (hide || holds_key(p, n) || (!list && may_hold_secret(p, n))) {
        put(l, " hidden[%u]", (unsigned)n);
        return;
    }
    if (!list) {
        put(l, " raw=");
        put_hex(l, p, n);
        return;
    }
    for (size_t i = 0; i < n; i += 3u + p[i + 2u]) {
        const uint16_t tag = (uint16_t)(p[i] << 8 | p[i + 1u]);
        const uint8_t  len = p[i + 2u];
        if (is_secret_tag(tag) || is_secret_list(p + i + 3u, len)) {
            put(l, " %04x[%u]", tag, len);
        } else {
            put(l, " %04x=", tag);
            put_hex(l, p + i + 3u, len);
        }
    }
}

/* --- Messages --------------------------------------------------------------- */
/* The network's key in a pairing: tags of one byte, and a length of one. */
static void key_learn(const struct coap_msg *m, const uint8_t bridge[MAC_EUI_LEN]) {
    if (s.state != LISTEN_KEY_NONE || !coap_path_is(m, "d/pair")) {
        return;
    }
    const uint8_t *p       = m->payload;
    size_t         i       = 0;
    bool           wrapped = false;
    while (i + 2u <= m->payload_len && i + 2u + p[i + 1u] <= m->payload_len) {
        if (p[i] == 0x12u && p[i + 1u] == CCM_KEY_LEN) {
            memcpy(s.secret.key, p + i + 2u, CCM_KEY_LEN);
            ccm_set_key(&s.net, s.secret.key);
            s.state = LISTEN_KEY_FOUND;
            s.save  = true;
            bridge_learn(bridge);
            return;
        }
        wrapped = wrapped || p[i] == 0x07u;
        i += 2u + p[i + 1u];
    }
    s.n.wrapped += wrapped;
}

/* An answer has no path. So what was asked with one that hides is kept: its answers, also later
 * ones of the same token, are hidden too. */
static bool is_same_exchange(const struct asked *a, const struct coap_msg *m) {
    return m->tkl > 0 ? a->tkl == m->tkl && memcmp(a->token, m->token, m->tkl) == 0
                      : a->mid == m->mid;
}
static void asked_note(const struct coap_msg *m, const uint8_t *by, const uint8_t *of, bool hide) {
    struct asked *a = NULL;
    for (unsigned i = 0; i < ASKED && a == NULL; i++) {
        struct asked *c = &s.asked[i];
        a = c->used && memcmp(c->by, by, MAC_EUI_LEN) == 0 && memcmp(c->of, of, MAC_EUI_LEN) == 0
                    && c->tkl == m->tkl && is_same_exchange(c, m)
                ? c
                : NULL;
    }
    if (!hide) {
        if (a != NULL) {
            a->used = false; /* its token is another request's now */
        }
        return;
    }
    if (a == NULL) {
        a          = &s.asked[s.asked_at];
        s.asked_at = (s.asked_at + 1u) % ASKED;
    }
    *a = (struct asked){.used = true, .mid = m->mid, .tkl = m->tkl};
    memcpy(a->by, by, MAC_EUI_LEN);
    memcpy(a->of, of, MAC_EUI_LEN);
    memcpy(a->token, m->token, m->tkl);
}
static bool answers_asked(const struct coap_msg *m, const uint8_t *from, const uint8_t *to) {
    for (unsigned i = 0; i < ASKED; i++) {
        const struct asked *a = &s.asked[i];
        if (a->used && memcmp(a->of, from, MAC_EUI_LEN) == 0 && memcmp(a->by, to, MAC_EUI_LEN) == 0
            && is_same_exchange(a, m)) {
            return true;
        }
    }
    return false;
}

/* In a sign-in or pairing: its known words, and of a query the name. */
static void put_hidden_part(struct line *l, const uint8_t *p, size_t n) {
    static const char *const words[] = {"auth", "pair", "token", "key", "found"};
    const uint8_t           *is      = memchr(p, '=', n);
    const size_t             name    = is != NULL ? (size_t)(is - p) : n;
    bool                     known   = false;
    for (unsigned i = 0; i < sizeof words / sizeof words[0]; i++) {
        known = known || (strlen(words[i]) == name && memcmp(words[i], p, name) == 0);
    }
    if (known) {
        put_text(l, p, name);
    }
    if (!known || is != NULL) {
        put(l, known ? "=*" : "*");
    }
}

/* The path, with serials and the home's number left out, and the options. True if
 * it is a sign-in or a pairing. */
static bool put_path(struct line *l, const struct coap_msg *m, const uint8_t sender[MAC_EUI_LEN]) {
    size_t         pos = 0, vlen;
    unsigned       num = 0, segments = 0, queries = 0;
    const uint8_t *val;
    bool           home = false, hide = false;
    while (coap_next_option(m, &pos, &num, &val, &vlen)) {
        const bool query = num == 15u;
        if (num != COAP_OPT_URI_PATH && !query) {
            continue;
        }
        hide = hide || contains(val, vlen, "auth") || contains(val, vlen, "pair");
        if (query) {
            put(l, queries++ == 0 ? "?" : "&");
        } else {
            put(l, segments++ == 0 ? " " : "/");
        }
        if (is_serial(val, vlen)) {
            put(l, "*");
            if (!is_bridge(sender)) {
                name_learn(sender, val);
            }
        } else if (home) {
            put(l, "*");
        } else if (hide) {
            put_hidden_part(l, val, vlen);
        } else {
            put_text(l, val, vlen);
        }
        home = !query && segments == 1u && vlen == 1u && val[0] == 'h';
    }
    return hide;
}

static void put_options(struct line *l, const struct coap_msg *m, bool hide) {
    size_t         pos = 0, vlen;
    unsigned       num = 0;
    const uint8_t *val;
    while (coap_next_option(m, &pos, &num, &val, &vlen)) {
        if (num == COAP_OPT_URI_PATH || num == 15u) {
            continue;
        }
        if (hide || num == COAP_OPT_SESSION || holds_key(val, vlen)) {
            put(l, " o%u[%u]", num, (unsigned)vlen);
        } else {
            put(l, " o%u=", num);
            put_hex(l, val, vlen);
        }
    }
}

/* The ends of a message as addresses on the air; false for a group. */
static bool end_of(const struct lowpan_addr *a, const uint8_t l2[MAC_EUI_LEN], uint8_t out[8]) {
    uint8_t ip[16];
    if (!lowpan_addr_ipv6(a, l2, ip)) {
        return false;
    }
    lowpan_wire_from_iid(ip + 8, out);
    return true;
}

static void on_message(const uint8_t         dst[MAC_EUI_LEN],
                       const uint8_t         src[MAC_EUI_LEN],
                       const struct ccm_key *key,
                       const uint8_t        *dgram,
                       size_t                len,
                       const char           *when,
                       uint32_t              now_ms) {
    static const char *const type[] = {"CON", "NON", "ACK", "RST"};
    struct lowpan_udp        u;
    struct coap_msg          m;
    uint8_t                  from[MAC_EUI_LEN], to[MAC_EUI_LEN];
    const bool               pairing = key == &s.pairing;
    if (!lowpan_parse_udp(dgram, len, &u) || !end_of(&u.ip.src, src, from)) {
        s.n.other++;
        return;
    }
    if (heard(s.messages, &s.message_at, dst, src, key, dgram, len, now_ms, MESSAGE_MS)) {
        s.n.repeats++;
        return;
    }
    const bool  group = u.ip.dst_multicast || !end_of(&u.ip.dst, dst, to);
    const bool  coap  = coap_parse(u.payload, u.payload_len, &m);
    struct line l     = {.b = s.mem->line};
    bool        hide  = pairing;
    /* The path once ahead: it may say what the sender is. */
    if (coap) {
        if (pairing) {
            key_learn(&m, src);
        }
        struct line probe = {.b = s.mem->line};
        hide              = put_path(&probe, &m, from) || hide;
        if (!group && m.code != 0 && m.code < 32u) {
            asked_note(&m, from, to, hide);
        } else if (!group) {
            hide = answers_asked(&m, from, to) || hide;
        }
    }
    put(&l, "%s  ", when);
    put_name(&l, from);
    put(&l, " > ");
    if (group) {
        put(&l, "all");
    } else {
        put_name(&l, to);
    }
    if (memcmp(from, src, MAC_EUI_LEN) != 0) {
        put(&l, " (by the bridge)");
    } else if (!group && memcmp(to, dst, MAC_EUI_LEN) != 0) {
        put(&l, " (to the bridge)");
    }
    put(&l, " ");
    if (coap) {
        put(&l, " %s", type[m.type]);
        put_code(&l, m.code);
        (void)put_path(&l, &m, from);
        put(&l, "  mid=%04x", m.mid);
        if (m.tkl > 0) {
            put(&l, " tok=");
            put_hex(&l, m.token, m.tkl);
        }
        put_options(&l, &m, hide);
        put(&l, " ");
        put_payload(&l, m.payload, m.payload_len, hide);
    } else { /* a kind of message that is new to us */
        put(&l, " port %u > %u ", u.sport, u.dport);
        put_payload(&l, u.payload, u.payload_len, hide);
    }
    while (l.n > 0 && l.b[l.n - 1u] == ' ') {
        l.n--;
    }
    if (l.full) {
        s.n.cut++;
        l.n = l.n < LISTEN_LINE_MAX - 5u ? l.n : LISTEN_LINE_MAX - 5u;
        memcpy(l.b + l.n, " cut", 4);
        l.n += 4u;
    }
    l.b[l.n] = '\0';
    s.n.messages++;
    listen_line(l.b, l.n);
}

/* --- Parts ------------------------------------------------------------------ */
/* The joining code goes by the sender alone, so each receiver has one of its own. */
static struct receiver *receiver_of(const uint8_t addr[MAC_EUI_LEN], uint32_t now_ms) {
    struct receiver *r = NULL;
    for (unsigned i = 0; i < RECEIVERS; i++) {
        struct receiver *c = &s.mem->receiver[i];
        if (c->used && memcmp(c->addr, addr, MAC_EUI_LEN) == 0) {
            c->used_ms = now_ms;
            return c;
        }
        if (r == NULL || (r->used && (!c->used || now_ms - c->used_ms > now_ms - r->used_ms))) {
            r = c;
        }
    }
    s.n.incomplete += r->used ? lowpan_reasm_pending(&r->parts, r->used_ms) : 0;
    memset(r, 0, sizeof *r);
    r->used    = true;
    r->used_ms = now_ms;
    memcpy(r->addr, addr, MAC_EUI_LEN);
    return r;
}

static unsigned slots_used(const struct lowpan_reasm *r) {
    unsigned n = 0;
    for (unsigned i = 0; i < LOWPAN_REASM_SLOTS; i++) {
        n += r->slot[i].used;
    }
    return n;
}

static bool has_slot(const struct lowpan_reasm *r, const uint8_t src[8], const uint8_t *body) {
    const uint16_t size = (uint16_t)((body[0] << 8 | body[1]) & 0x07FFu);
    const uint16_t tag  = (uint16_t)(body[2] << 8 | body[3]);
    for (unsigned i = 0; i < LOWPAN_REASM_SLOTS; i++) {
        const struct lowpan_reasm_slot *c = &r->slot[i];
        if (c->used && c->size == size && c->tag == tag && memcmp(c->src, src, 8) == 0) {
            return true;
        }
    }
    return false;
}

static void
on_part(const struct mac_data *d, const struct ccm_key *key, const char *when, uint32_t now_ms) {
    struct lowpan_reasm *r = &receiver_of(d->dst, now_ms)->parts;
    const uint8_t       *whole;
    size_t               len;
    /* Those that waited too long, and one that had to make room. */
    unsigned before = slots_used(r);
    s.n.incomplete += before - lowpan_reasm_pending(r, now_ms);
    before = slots_used(r);
    if (d->dgram_len >= 4u && !has_slot(r, d->src, d->dgram)) {
        before++;
    }
    const enum lowpan_reasm_result rc =
        lowpan_reasm_add(r, d->src, d->dgram, d->dgram_len, now_ms, &whole, &len);
    const unsigned after = slots_used(r) + (rc == LOWPAN_REASM_DONE);
    s.n.incomplete += before > after ? before - after : 0;
    if (rc == LOWPAN_REASM_DONE) {
        on_message(d->dst, d->src, key, whole, len, when, now_ms);
    }
}

/* --- Frames ----------------------------------------------------------------- */
static void on_data(const uint8_t *frame, size_t len, const char *when, uint32_t now_ms) {
    uint8_t               body[MAC_FRAME_MAX];
    struct mac_data       d;
    const struct ccm_key *key = &s.net;
    if (s.net.set && mac_open_data(&s.net, frame, len, body, sizeof body, &d) == MAC_OPEN_OK) {
        s.state = LISTEN_KEY_IN_USE;
    } else if (mac_open_data(&s.pairing, frame, len, body, sizeof body, &d) == MAC_OPEN_OK) {
        key = &s.pairing;
    } else {
        s.n.no_key += !s.net.set;
        s.n.wrong_key += s.net.set;
        return;
    }
    if (heard(s.frames, &s.frame_at, d.dst, d.src, key, d.dgram, d.dgram_len, now_ms, FRAME_MS)) {
        s.n.repeats++;
    } else if (lowpan_is_fragment(d.dgram, d.dgram_len)) {
        on_part(&d, key, when, now_ms);
    } else {
        on_message(d.dst, d.src, key, d.dgram, d.dgram_len, when, now_ms);
    }
    mbedtls_platform_zeroize(body, sizeof body);
}

/* Only a bridge sends these: its advertisements. */
static void on_broadcast(const uint8_t *frame, size_t len) {
    uint8_t body[MAC_FRAME_MAX];
    size_t  n;
    s.n.other++;
    if (s.net.set && mac_open(&s.net, frame, len, body, sizeof body, &n) == MAC_OPEN_OK) {
        s.state = LISTEN_KEY_IN_USE;
        bridge_learn(frame + 5);
    }
}

void listen_frame(
    const uint8_t *frame, size_t len, bool crc_ok, const char *when, uint32_t now_ms) {
    s.n.frames++;
    if (!crc_ok || len > MAC_FRAME_MAX) {
        s.n.damaged++;
        return;
    }
    switch (mac_classify(frame, len)) {
        case MAC_DATA:
        case MAC_DATA_PENDING:
            on_data(frame, len, when, now_ms);
            break;
        case MAC_BROADCAST:
            on_broadcast(frame, len);
            break;
        case MAC_WAKEUP:
            s.n.wake++;
            break;
        default:
            s.n.other++;
            break;
    }
}
