/* The listener. See listen.h. */
#include "listen.h"

#include "coap.h"
#include "lowpan.h"
#include "pair.h"

#include "mbedtls/platform_util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PARTED          8u  /* messages in parts that are followed at once */
#define IP_UDP_LEN      48u /* a part's place counts these headers in full (RFC 4944, 5.3) */
#define BLOCK2          23u /* options for a block of a longer document (RFC 7959) */
#define BLOCK1          27u
#define COAP_PORT       5683u
#define NAMES           64u
#define RECENT          64u
#define FRAME_MS        10000u /* the radio sends a frame again within seconds */
#define MESSAGE_MS      60000u /* the longest for the parts of a message */
#define LISTEN_LINE_MIN 400u   /* and more by the length of the message */
#define SERIAL_KIND     2u
#define ASKED           16u /* sign-ins and pairings that wait for their answer */

/* --- State ------------------------------------------------------------------ */
/* A message that comes in parts: joined in memory of its own, only as much as it needs. */
struct parted {
    bool     used, pairing; /* pairing: under that key */
    uint8_t  dst[MAC_EUI_LEN], src[MAC_EUI_LEN];
    uint16_t tag, size, next;
    uint32_t used_ms;
    uint8_t *b; /* NULL once it is finished, or a part is missing */
    size_t   n;
    char     when[40];
};
/* What was heard lately, to know a repeat. */
struct recent {
    bool     used;
    uint32_t sum, at_ms;
    uint16_t len;
};

static struct {
    struct listen_secret  secret;
    struct ccm_key        net, pairing;
    enum listen_key_state state;
    bool                  save;
    struct listen_counts  n;
    struct recent         frames[RECENT], messages[RECENT];
    unsigned              frame_at, message_at;
    struct parted         parted[PARTED];
    struct {
        bool    used;
        uint8_t addr[MAC_EUI_LEN];
        char    kind[SERIAL_KIND + 1u];
    } names[NAMES];
    unsigned name_at;
    struct asked {
        bool     used;
        uint8_t  by[MAC_EUI_LEN], of[MAC_EUI_LEN];
        uint32_t nr; /* counts up */
        uint16_t mid;
        uint8_t  tkl, token[8];
    } asked[ASKED];
    uint32_t asked_nr;
} s;

static void parted_end(struct parted *c);
void        listen_init(const struct listen_secret *saved) {
    for (unsigned i = 0; i < PARTED; i++) {
        parted_end(&s.parted[i]);
    }
    mbedtls_platform_zeroize(&s, sizeof s);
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
    size_t n, cap;
    bool   full;
};

static void put(struct line *l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct line *l, const char *fmt, ...) {
    va_list ap;
    if (l == NULL || l->full) {
        return;
    }
    va_start(ap, fmt);
    const int k = vsnprintf(l->b + l->n, l->cap - l->n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= l->cap - l->n) {
        l->full = true; /* what did not fit whole is left out */
    } else {
        l->n += (size_t)k;
    }
}

static void put_hex(struct line *l, const uint8_t *p, size_t n) {
    static const char digit[] = "0123456789abcdef";
    if (l->full || 2u * n >= l->cap - l->n) {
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
    if (s.state == LISTEN_KEY_NONE) {
        return false;
    }
    for (size_t i = 0; i + CCM_KEY_LEN <= n; i++) {
        if (memcmp(p + i, s.secret.key, CCM_KEY_LEN) == 0) {
            return true;
        }
    }
    /* Its beginning at the end of a block, or its end at the beginning of one. */
    for (size_t k = 4; k < CCM_KEY_LEN && k <= n; k++) {
        if (memcmp(p + n - k, s.secret.key, k) == 0
            || memcmp(p, s.secret.key + CCM_KEY_LEN - k, k) == 0) {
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

/* In a whole value, deeper in it or not in a list: a secret tag that fits. */
static bool has_secret_inside(const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 3u <= n; i++) {
        if (may_hold_secret(p + i, 3) && i + 3u + p[i + 2u] <= n) {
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

static void put_tag(struct line *l, const uint8_t head[3], const uint8_t *value) {
    const uint16_t tag = (uint16_t)(head[0] << 8 | head[1]);
    if (is_secret_tag(tag) || is_secret_list(value, head[2]) || has_secret_inside(value, head[2])) {
        put(l, " %04x[%u]", tag, head[2]);
    } else if (is_serial(value, head[2])) {
        put(l, " %04x=%.*s", tag, (int)head[2], (const char *)value);
    } else {
        put(l, " %04x=", tag);
        put_hex(l, value, head[2]);
    }
}

/* The first block of a longer document is cut, so it is a list only up to there. */
static bool begins_secret(const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 3u <= n; i += 3u + p[i + 2u]) {
        if (is_secret_tag((uint16_t)(p[i] << 8 | p[i + 1u]))) {
            return true;
        }
    }
    return false;
}

/* later: a block of a longer document but its first, which can begin inside a value. */
static void put_payload(struct line *l, const uint8_t *p, size_t n, bool hide, bool later) {
    if (n == 0) {
        return;
    }
    const bool list = !later && is_tag_list(p, n);
    if (hide || holds_key(p, n)
        || (!list && (may_hold_secret(p, n) || (!later && begins_secret(p, n))))) {
        put(l, " hidden[%u]", (unsigned)n);
        return;
    }
    if (!list) {
        put(l, " raw=");
        put_hex(l, p, n);
        return;
    }
    for (size_t i = 0; i < n; i += 3u + p[i + 2u]) {
        put_tag(l, p + i, p + i + 3u);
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
    if (a == NULL) { /* one that is free, or the oldest */
        a = &s.asked[0];
        for (unsigned i = 1; i < ASKED; i++) {
            struct asked *c = &s.asked[i];
            if (a->used && (!c->used || c->nr < a->nr)) {
                a = c;
            }
        }
    }
    *a = (struct asked){.used = true, .nr = ++s.asked_nr, .mid = m->mid, .tkl = m->tkl};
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

/* The path and the query, or without a line only the check. True if it is a sign-in or a pairing.
 */
static bool put_path(struct line *l, const struct coap_msg *m, const uint8_t sender[MAC_EUI_LEN]) {
    size_t         pos = 0, vlen;
    unsigned       num = 0, segments = 0, queries = 0;
    const uint8_t *val;
    bool           hide = false;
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
        if (is_serial(val, vlen) && !is_bridge(sender)) {
            name_learn(sender, val);
        }
        if (hide) {
            put_hidden_part(l, val, vlen);
        } else {
            put_text(l, val, vlen);
        }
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

static bool is_later_block(const struct coap_msg *m) {
    size_t         pos = 0, vlen;
    unsigned       num = 0;
    const uint8_t *val;
    while (coap_next_option(m, &pos, &num, &val, &vlen)) {
        if ((num == BLOCK1 || num == BLOCK2) && (vlen > 1u || (vlen == 1u && val[0] > 15u))) {
            return true;
        }
    }
    return false;
}

static bool line_begin(struct line *l, size_t cap, const char *when) {
    *l = (struct line){.b = malloc(cap), .cap = cap};
    if (l->b == NULL) {
        s.n.cut++;
        return false;
    }
    put(l, "%s  ", when);
    return true;
}
static void line_end(struct line *l) {
    if (l->full) {
        s.n.cut++;
        l->n = l->n < l->cap - 5u ? l->n : l->cap - 5u;
        memcpy(l->b + l->n, " cut", 4);
        l->n += 4u;
    }
    l->b[l->n] = '\0';
    listen_line(l->b, l->n);
    free(l->b);
}

/* A whole message. */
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
    struct line              l;
    uint8_t                  from[MAC_EUI_LEN], to[MAC_EUI_LEN];
    const bool               pairing = key == &s.pairing;
    if (!lowpan_parse_udp(dgram, len, &u) || !end_of(&u.ip.src, src, from)) {
        s.n.other++;
        return;
    }
    const bool group = u.ip.dst_multicast || !end_of(&u.ip.dst, dst, to);
    const bool coap  = coap_parse(u.payload, u.payload_len, &m);
    /* What should be CoAP but cannot be read may be a sign-in. */
    bool hide = pairing || (!coap && (u.sport == COAP_PORT || u.dport == COAP_PORT));
    /* The path once ahead: it may say what the sender is, and that an answer is to be hidden. */
    if (coap) {
        if (pairing) {
            key_learn(&m, src);
        }
        hide = put_path(NULL, &m, from) || hide;
        if (!group && m.code != 0 && m.code < 32u) {
            asked_note(&m, from, to, hide);
        } else if (!group) {
            hide = answers_asked(&m, from, to) || hide;
        }
    }
    if (heard(s.messages, &s.message_at, dst, src, key, dgram, len, now_ms, MESSAGE_MS)) {
        s.n.repeats++;
        return;
    }
    s.n.messages++;
    if (!line_begin(&l, LISTEN_LINE_MIN + 4u * len, when)) {
        return;
    }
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
    } else { /* a kind of message that is new to us */
        put(&l, " port %u > %u", u.sport, u.dport);
    }
    const size_t n = coap ? m.payload_len : u.payload_len;
    put(&l, n > 0 ? " " : "");
    put_payload(&l, coap ? m.payload : u.payload, n, hide, coap && is_later_block(&m));
    line_end(&l);
}

/* --- Parts ------------------------------------------------------------------ */
static void parted_end(struct parted *c) {
    if (c->b != NULL) {
        mbedtls_platform_zeroize(c->b, c->n);
        free(c->b);
        c->b = NULL;
    }
}

/* What came of it is not shown, only that there was one. */
static void parted_lost(struct parted *c) {
    struct line l;
    s.n.incomplete++;
    if (line_begin(&l, LISTEN_LINE_MIN, c->when)) {
        put_name(&l, c->src);
        put(&l, " > ");
        put_name(&l, c->dst);
        put(&l, "  incomplete, %u of %u bytes", c->next, c->size);
        line_end(&l);
    }
    parted_end(c);
}

static void parted_wait(uint32_t now_ms) {
    for (unsigned i = 0; i < PARTED; i++) {
        struct parted *c = &s.parted[i];
        if (c->used && now_ms - c->used_ms >= MESSAGE_MS) {
            if (c->b != NULL) {
                parted_lost(c);
            }
            c->used = false;
        }
    }
}

/* The message that a part belongs to. A first part begins a new one. */
static struct parted *parted_of(const struct mac_data *d,
                                bool                   pairing,
                                uint16_t               size,
                                uint16_t               tag,
                                bool                   first,
                                const char            *when,
                                uint32_t               now_ms) {
    struct parted *is = NULL, *old = &s.parted[0];
    for (unsigned i = 0; i < PARTED; i++) {
        struct parted *c = &s.parted[i];
        if (c->used && c->tag == tag && c->size == size && c->pairing == pairing
            && memcmp(c->dst, d->dst, MAC_EUI_LEN) == 0
            && memcmp(c->src, d->src, MAC_EUI_LEN) == 0) {
            is = c;
        }
        if (old->used && (!c->used || now_ms - c->used_ms > now_ms - old->used_ms)) {
            old = c;
        }
    }
    if (is == NULL || first) {
        is = is != NULL ? is : old;
        if (is->b != NULL) {
            parted_lost(is);
        }
        *is = (struct parted){.used = true, .pairing = pairing, .tag = tag, .size = size};
        memcpy(is->dst, d->dst, MAC_EUI_LEN);
        memcpy(is->src, d->src, MAC_EUI_LEN);
        snprintf(is->when, sizeof is->when, "%s", when);
        if (!first) {
            parted_lost(is); /* its beginning is missing */
        }
    }
    is->used_ms = now_ms;
    return is;
}

/* Any request in parts can be a sign-in, and the part that says so can be lost. So its answer is
 * hidden until the whole request says otherwise. */
static void request_note(const struct mac_data *d, const struct lowpan_udp *u) {
    const uint8_t *p = u->payload;
    uint8_t        from[MAC_EUI_LEN], to[MAC_EUI_LEN];
    if (u->payload_len < 4u || p[0] >> 6 != 1u || (p[0] & 15u) > 8u
        || u->payload_len < 4u + (p[0] & 15u) || p[1] == 0 || p[1] >= 32u || u->ip.dst_multicast
        || !end_of(&u->ip.src, d->src, from) || !end_of(&u->ip.dst, d->dst, to)) {
        return;
    }
    const struct coap_msg m = {
        .tkl = p[0] & 15u, .mid = (uint16_t)(p[2] << 8 | p[3]), .token = p + 4};
    asked_note(&m, from, to, true);
}

/* A device sends the parts in order, so the one that is expected next is the only one that fits. */
static void
on_part(const struct mac_data *d, const struct ccm_key *key, const char *when, uint32_t now_ms) {
    const uint8_t *p     = d->dgram;
    const bool     first = (p[0] & 0xF8u) == 0xC0u;
    const size_t   head  = first ? 4u : 5u;
    if (d->dgram_len <= head) {
        s.n.other++;
        return;
    }
    const uint16_t size = (uint16_t)((p[0] << 8 | p[1]) & 0x07FFu);
    const size_t   n    = d->dgram_len - head;
    struct parted *c =
        parted_of(d, key == &s.pairing, size, (uint16_t)(p[2] << 8 | p[3]), first, when, now_ms);
    if (first) {
        struct lowpan_udp u;
        if (!lowpan_parse_udp(p + head, n, &u) || IP_UDP_LEN + u.payload_len >= size) {
            s.n.other++;
            return;
        }
        request_note(d, &u);
        c->next = (uint16_t)(IP_UDP_LEN + u.payload_len);
        c->b    = malloc(n + size - c->next);
        if (c->b == NULL) {
            parted_lost(c);
            return;
        }
    } else if (c->b == NULL) {
        return;
    } else if (p[4] * 8u != c->next || c->next + n > size) {
        parted_lost(c);
        return;
    } else {
        c->next = (uint16_t)(c->next + n);
    }
    memcpy(c->b + c->n, p + head, n);
    c->n += n;
    if (c->next == size) {
        on_message(d->dst, d->src, key, c->b, c->n, c->when, now_ms);
        parted_end(c);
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
    parted_wait(now_ms);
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
