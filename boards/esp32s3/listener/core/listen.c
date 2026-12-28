/* The listener. See listen.h. */
#include "listen.h"

#include "coap.h"
#include "lowpan.h"
#include "pair.h"

#include "mbedtls/platform_util.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PARTED          16u /* messages in parts that are followed at once */
#define SHORT           16u /* a serial is shorter */
#define IP_UDP_LEN      48u /* a part's place counts these headers in full (RFC 4944, 5.3) */
#define BLOCK2          23u /* options for a block of a longer document (RFC 7959) */
#define BLOCK1          27u
#define NAMES           64u
#define RECENT          64u
#define FRAME_MS        10000u /* the radio sends a frame again within seconds */
#define MESSAGE_MS      60000u /* the longest for the parts of a message */
#define LISTEN_LINE_MAX 1000u  /* of one frame */
#define SERIAL_KIND     2u
#define ASKED           16u /* sign-ins and pairings that wait for their answer */

/* --- State ------------------------------------------------------------------ */
/* A message that comes in parts. Its text goes out as they come, so what a part does not finish is
 * kept here, and no more of the part than its last bytes. */
struct parted {
    bool     used, over; /* over: finished, or a part is missing */
    uint8_t  dst[MAC_EUI_LEN], src[MAC_EUI_LEN];
    uint16_t tag, size, next, id;
    uint32_t used_ms;
    enum { AS_TAGS, AS_RAW, AS_HIDDEN } as;
    uint8_t head[3], head_n; /* a tag and its length */
    uint8_t left;            /* of its value */
    bool    is_secret;
    uint8_t value[SHORT], value_n; /* a short one, which shows once it is whole */
    bool    hides_head, hides_value;
    uint8_t inner[3], inner_n, inner_left;  /* the same for the tags in a long value */
    uint8_t hide;                           /* how many of the next bytes */
    uint8_t tail[CCM_KEY_LEN - 1u], tail_n; /* the last bytes, for what goes on in the next part */
    bool    pairing;                        /* under that key */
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
    struct recent         frames[RECENT];
    unsigned              frame_at;
    struct parted         parted[PARTED];
    uint16_t              parted_id;
    char                  line[LISTEN_LINE_MAX];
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

void listen_init(const struct listen_secret *saved) {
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

/* Heard within for_ms; if not, it is noted. A message that is sent again whole is left to the
 * reader. */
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
    if (s.state == LISTEN_KEY_NONE) {
        return false;
    }
    for (size_t i = 0; i + CCM_KEY_LEN <= n; i++) {
        if (memcmp(p + i, s.secret.key, CCM_KEY_LEN) == 0) {
            return true;
        }
    }
    /* Its beginning at the end of a part, or its end at the beginning of one. */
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

static void put_part(struct line *l, struct parted *c, const uint8_t *p, size_t n);
static void put_tag(struct line *l, const uint8_t head[3], const uint8_t *value) {
    const uint16_t tag = (uint16_t)(head[0] << 8 | head[1]);
    if (is_secret_tag(tag) || is_secret_list(value, head[2]) || holds_key(value, head[2])) {
        put(l, " %04x[%u]", tag, head[2]);
    } else if (is_serial(value, head[2])) {
        put(l, " %04x=%.*s", tag, (int)head[2], (const char *)value);
    } else if (has_secret_inside(value, head[2])) {
        struct parted c = {.as = AS_RAW};
        put(l, " %04x=", tag);
        put_part(l, &c, value, head[2]);
        mbedtls_platform_zeroize(&c, sizeof c);
    } else {
        put(l, " %04x=", tag);
        put_hex(l, value, head[2]);
    }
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
        put_tag(l, p + i, p + i + 3u);
    }
}

/* --- What is in one part ---------------------------------------------------- */
/* Which bytes of the key are in the part p, as key[i]. What came before it is in c->tail. */
static void find_key(const struct parted *c, const uint8_t *p, size_t n, bool *key) {
    uint8_t      b[sizeof c->tail + MAC_FRAME_MAX];
    const size_t was = c->tail_n, all = was + n;
    memset(key, 0, n * sizeof *key);
    if (s.state == LISTEN_KEY_NONE) {
        return;
    }
    memcpy(b, c->tail, was);
    memcpy(b + was, p, n);
    for (size_t i = 0; i < all; i++) {
        /* All of it, or its beginning at the end of the part. */
        const size_t k = all - i < CCM_KEY_LEN ? all - i : CCM_KEY_LEN;
        if (k >= 2u && memcmp(b + i, s.secret.key, k) == 0) {
            for (size_t x = i < was ? was : i; x < i + k; x++) {
                key[x - was] = true;
            }
        }
    }
    /* Its end at the beginning of the message, as this can be a later block. The tail is then all
     * that came before. */
    for (size_t o = 1; was < sizeof c->tail && o <= CCM_KEY_LEN - 4u; o++) {
        const size_t rest = CCM_KEY_LEN - o, k = rest < all ? rest : all;
        if (k >= 4u && memcmp(b, s.secret.key + o, k) == 0) {
            for (size_t x = was; x < k; x++) {
                key[x - was] = true;
            }
        }
    }
    mbedtls_platform_zeroize(b, sizeof b);
}

static void tail_add(struct parted *c, uint8_t byte) {
    if (c->tail_n == sizeof c->tail) {
        memmove(c->tail, c->tail + 1, sizeof c->tail - 1u);
        c->tail_n--;
    }
    c->tail[c->tail_n++] = byte;
}

static void put_gone(struct line *l, unsigned *gone) {
    if (*gone > 0) {
        put(l, "(hidden[%u])", *gone);
    }
    *gone = 0;
}
static void put_byte(struct line *l, unsigned *gone, uint8_t byte, bool hide) {
    if (hide) {
        ++*gone;
    } else {
        put_gone(l, gone);
        put_hex(l, &byte, 1);
    }
}

/* A long value can be a list of tags itself. Its secret ones, of any length, are hidden. */
static void inner_step(struct parted *c, uint8_t byte) {
    if (c->inner_left > 0) {
        c->inner_left--;
        return;
    }
    c->inner[c->inner_n++] = byte;
    if (c->inner_n == 3u) {
        const uint8_t in = byte < c->left ? byte : c->left; /* no further than the value */
        c->inner_n       = 0;
        c->inner_left    = byte;
        if (is_secret_tag((uint16_t)(c->inner[0] << 8 | c->inner[1])) && in > c->hide) {
            c->hide = in;
        }
    }
}

/* What of a payload is in this part, in the same words as above. Nobody knows yet if it is a whole
 * list of tags. So each byte is judged by the bytes before it, wherever a tag seems to begin: after
 * what looks like the head of a secret one, as many are hidden as it says. */
static void put_part(struct line *l, struct parted *c, const uint8_t *p, size_t n) {
    bool     key[MAC_FRAME_MAX];
    unsigned gone = 0;
    if (c->as == AS_HIDDEN || n > MAC_FRAME_MAX) {
        return; /* its length is said already */
    }
    find_key(c, p, n, key);
    for (size_t i = 0; i < n; i++) {
        const uint8_t byte = p[i];
        const bool    hide = key[i] || c->hide > 0;
        if (c->hide > 0) {
            c->hide--;
        }
        tail_add(c, byte);
        if (c->tail_n >= 3u && may_hold_secret(c->tail + c->tail_n - 3u, 3) && byte > c->hide) {
            c->hide = byte;
        }
        if (c->as == AS_RAW) {
            put_byte(l, &gone, byte, hide);
            continue;
        }
        if (c->head_n < 3u) {
            c->head[c->head_n++] = byte;
            c->hides_head        = c->hides_head || hide;
            if (c->head_n < 3u) {
                continue;
            }
            c->left        = byte;
            c->value_n     = 0;
            c->hides_value = false;
            c->is_secret   = is_secret_tag((uint16_t)(c->head[0] << 8 | c->head[1]));
            c->inner_n = c->inner_left = 0;
            if (c->hides_head) {
                put(l, " (hidden[3])="); /* it is no head, or the one before it was none */
            } else if (c->is_secret || c->left > SHORT) {
                put(l, " %02x%02x", c->head[0], c->head[1]);
                put(l, c->is_secret ? "[%u]" : "=", c->left);
            }
        } else {
            c->left--;
            if (c->is_secret) {
                /* nothing of it */
            } else if (c->head[2] > SHORT) {
                inner_step(c, byte);
                put_byte(l, &gone, byte, hide);
            } else {
                c->hides_value         = c->hides_value || hide;
                c->value[c->value_n++] = byte;
            }
        }
        if (c->left > 0) {
            continue;
        }
        put_gone(l, &gone);
        if (!c->is_secret && c->head[2] <= SHORT) {
            if (c->hides_head) {
                put(l, "(hidden[%u])", c->head[2]);
            } else if (c->hides_value) {
                put(l, " %02x%02x[%u]", c->head[0], c->head[1], c->head[2]);
            } else {
                put_tag(l, c->head, c->value);
            }
        }
        c->head_n     = 0;
        c->hides_head = false;
    }
    put_gone(l, &gone);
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

/* The path and the query. True if it is a sign-in or a pairing. */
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

/* A block of a longer document but its first: it can begin inside a value. */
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

static void line_end(struct line *l) {
    if (l->full) {
        s.n.cut++;
        l->n = l->n < LISTEN_LINE_MAX - 5u ? l->n : LISTEN_LINE_MAX - 5u;
        memcpy(l->b + l->n, " cut", 4);
        l->n += 4u;
    }
    l->b[l->n] = '\0';
    listen_line(l->b, l->n);
}

/* A whole message, or its first part: then c is where the rest goes on. False if it is none. */
static bool on_message(const uint8_t         dst[MAC_EUI_LEN],
                       const uint8_t         src[MAC_EUI_LEN],
                       const struct ccm_key *key,
                       const uint8_t        *dgram,
                       size_t                len,
                       struct parted        *c,
                       const char           *when) {
    static const char *const type[] = {"CON", "NON", "ACK", "RST"};
    struct lowpan_udp        u;
    struct coap_msg          m;
    uint8_t                  from[MAC_EUI_LEN], to[MAC_EUI_LEN];
    const bool               pairing = key == &s.pairing;
    if (!lowpan_parse_udp(dgram, len, &u) || !end_of(&u.ip.src, src, from)
        || (c != NULL && IP_UDP_LEN + u.payload_len >= c->size)) {
        s.n.other++;
        return false;
    }
    const bool  group = u.ip.dst_multicast || !end_of(&u.ip.dst, dst, to);
    const bool  coap  = coap_parse(u.payload, u.payload_len, &m);
    struct line l     = {.b = s.line};
    bool        hide  = pairing;
    /* The path once ahead: it may say what the sender is. */
    /* A request whose options go on in the next part can be a sign-in, so its answer is hidden. */
    if (c != NULL && !group && (!coap || m.payload_len == 0) && u.payload_len >= 4u
        && u.payload[0] >> 6 == 1u && (u.payload[0] & 15u) <= 8u
        && u.payload_len >= 4u + (u.payload[0] & 15u) && u.payload[1] != 0 && u.payload[1] < 32u) {
        struct coap_msg asks = {.tkl   = u.payload[0] & 15u,
                                .mid   = (uint16_t)(u.payload[2] << 8 | u.payload[3]),
                                .token = u.payload + 4};
        asked_note(&asks, from, to, true);
        hide = true;
    }
    if (coap) {
        if (pairing) {
            key_learn(&m, src);
        }
        struct line probe = {.b = s.line};
        hide              = put_path(&probe, &m, from) || hide;
        if (!group && m.code != 0 && m.code < 32u) {
            asked_note(&m, from, to, hide);
        } else if (!group) {
            hide = answers_asked(&m, from, to) || hide;
        }
    }
    put(&l, "%s  ", when);
    if (c != NULL) {
        c->next = (uint16_t)(IP_UDP_LEN + u.payload_len);
        put(&l, "part %u %u/%u|", c->id, c->next, c->size);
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
    const uint8_t *payload = coap ? m.payload : u.payload;
    const size_t   n       = coap ? m.payload_len : u.payload_len;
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
    if (c == NULL) {
        put(&l, n > 0 ? " " : "");
        put_payload(&l, payload, n, hide);
    } else if (hide || !coap || n == 0) { /* also one whose options go on in the next part */
        c->as = AS_HIDDEN;
        put(&l, "  hidden[%u]", (unsigned)(n + c->size - c->next));
    } else {
        c->as = is_later_block(&m) ? AS_RAW : AS_TAGS;
        put(&l, c->as == AS_RAW ? "  raw=" : " ");
        put_part(&l, c, payload, n);
    }
    s.n.messages++;
    line_end(&l);
    return true;
}

/* --- Parts ------------------------------------------------------------------ */
static void parted_end(struct parted *c, bool is_whole) {
    s.n.incomplete += !c->over && !is_whole;
    c->over = true;
    mbedtls_platform_zeroize(c->tail, sizeof c->tail);
    mbedtls_platform_zeroize(c->value, sizeof c->value);
}

/* anew: a first part, so what is there of the same tag was another message. */
static struct parted *parted_of(const struct mac_data *d,
                                bool                   pairing,
                                uint16_t               size,
                                uint16_t               tag,
                                bool                   anew,
                                uint32_t               now_ms) {
    struct parted *is = NULL, *old = &s.parted[0];
    for (unsigned i = 0; i < PARTED; i++) {
        struct parted *c = &s.parted[i];
        if (c->used && now_ms - c->used_ms >= MESSAGE_MS) {
            parted_end(c, false);
            c->used = false;
        }
        if (c->used && c->tag == tag && c->size == size && c->pairing == pairing
            && memcmp(c->dst, d->dst, MAC_EUI_LEN) == 0
            && memcmp(c->src, d->src, MAC_EUI_LEN) == 0) {
            is = c;
        }
        if (old->used && (!c->used || now_ms - c->used_ms > now_ms - old->used_ms)) {
            old = c;
        }
    }
    if (is == NULL || (anew && (is->over || is->next != 0))) {
        is = is != NULL ? is : old;
        if (is->used) {
            parted_end(is, false);
        }
        memset(is, 0, sizeof *is);
        is->used    = true;
        is->tag     = tag;
        is->size    = size;
        is->pairing = pairing;
        memcpy(is->dst, d->dst, MAC_EUI_LEN);
        memcpy(is->src, d->src, MAC_EUI_LEN);
    }
    is->used_ms = now_ms;
    return is;
}

/* A device sends the parts in order. One that is missing ends the message here: without it nobody
 * can tell what the next bytes are, and so not what to hide either. */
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
    struct parted *c =
        parted_of(d, key == &s.pairing, size, (uint16_t)(p[2] << 8 | p[3]), first, now_ms);
    const size_t n = d->dgram_len - head;
    if (c->over) {
        return;
    }
    if (first) {
        c->id = ++s.parted_id;
        if (!on_message(d->dst, d->src, key, p + head, n, c, when)) {
            c->over = true; /* no loss: not a message for us */
        }
        return;
    }
    if (c->next == 0 || p[4] * 8u != c->next || c->next + n > c->size) {
        parted_end(c, false);
        return;
    }
    struct line l = {.b = s.line};
    c->next       = (uint16_t)(c->next + n);
    put(&l, "%s  part %u %u/%u|", when, c->id, c->next, c->size);
    put_part(&l, c, p + head, n);
    if (c->next == c->size) {
        if (c->as == AS_TAGS && (c->head_n > 0 || c->left > 0)) {
            put(&l, " (ends inside a tag)");
        }
        parted_end(c, true);
    }
    line_end(&l);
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
        (void)on_message(d.dst, d.src, key, d.dgram, d.dgram_len, NULL, when);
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
