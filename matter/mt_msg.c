/* Messages: their heads, their encryption, acknowledging and sending again. */
#include "mt.h"

#include <string.h>

uint32_t            mt_now;
struct mt_session   mt_sessions[MT_SESSIONS + 1u];
struct mt_exch      mt_exchanges[MT_EXCHANGES];
struct mt_rx        mt_rx;
static struct mt_tx tx[MT_TX];
static uint32_t     plain_ctr; /* of what is sent without encryption */

/* Room before a message's content: flags, connection, counter, the node it
 * goes to; then flags, kind, conversation, protocol, acknowledged counter. */
#define HEAD_MAX (8u + 8u + 6u + 4u)
#define TRIES    5u
#define FIRST_MS 1100u /* a peer's longest pause between listening, and a tenth */

/* The flags of a message and of what is in it. */
#define F_SOURCE  0x04u
#define F_TO_NODE 0x01u
#define X_FIRST   0x01u /* from the side that began */
#define X_ACK     0x02u
#define X_ANSWER  0x04u /* wants to be acknowledged */
#define X_EXTRA   0x08u
#define X_VENDOR  0x10u

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | p[1] << 8);
}
/* The part before the content: with neither, one or both node numbers, as an app likes. Home
 * Assistant's server sends both. 0: not one that is known here. */
static size_t head_of(uint8_t flags) {
    static const uint8_t to[4] = {0, 8, 2, 0xFF};
    return (flags & 0xF0u) != 0u || (flags & 3u) == 3u
               ? 0u
               : 8u + ((flags & F_SOURCE) != 0u ? 8u : 0u) + to[flags & 3u];
}
static uint8_t *put(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        *p++ = (uint8_t)(v >> (8u * i));
    }
    return p;
}

static struct mt_session *session_of(const struct mt_exch *e) {
    return e->session == MT_NO_SESSION ? NULL : &mt_sessions[e->session];
}

static void nonce(uint8_t out[13], uint8_t flags, uint32_t ctr, uint64_t source) {
    out[0] = flags;
    (void)put(put(out + 1, ctr, 4), source, 8);
}

/* --- Connections ----------------------------------------------------------- */
void mt_session_free(struct mt_session *s) {
    uint8_t i = (uint8_t)(s - mt_sessions);
    for (unsigned k = 0; k < MT_EXCHANGES; k++) {
        if (mt_exchanges[k].used && mt_exchanges[k].session == i) {
            mt_exch_free(&mt_exchanges[k]);
        }
    }
    mt_subs_end(i);
    mt_week_session_end(i);
    mt_wipe(s, sizeof *s);
}

static unsigned count_of(uint8_t app) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        n += mt_sessions[i].state != MT_FREE && mt_sessions[i].app == app;
    }
    return n;
}

struct mt_session *mt_session_new(uint8_t app) {
    struct mt_session *s       = NULL;
    bool               s_tells = false;
    /* With all in use the app that has most gives one back, and this one
     * itself if it has as many. So each app always has its three, and there is
     * one more for pairing. */
    uint8_t  from = app;
    unsigned most = app < MT_APPS ? count_of(app) : 0u;
    for (uint8_t a = 0; a < MT_APPS; a++) {
        if (count_of(a) > most) {
            from = a;
            most = count_of(a);
        }
    }
    for (uint8_t i = 0; i < MT_SESSIONS; i++) {
        struct mt_session *c = &mt_sessions[i];
        if (c->state == MT_FREE) {
            s = c;
            break;
        }
        /* The one that has been quiet for longest, which its app opens again
         * when it wants. First those that no reports go out on, as an app may
         * miss those for a while before it notices. Not the one that is
         * pairing. */
        bool tells = mt_session_has_sub(i);
        if (c->state == MT_CASE && c->app == from
            && (s == NULL || (s_tells && !tells)
                || (s_tells == tells && (int32_t)(c->used - s->used) < 0))) {
            s       = c;
            s_tells = tells;
        }
    }
    if (s == NULL) {
        return NULL;
    }
    mt_session_free(s);
    s->state = MT_OPENING;
    s->app   = MT_NO_APP;
    s->used  = mt_now;
    for (bool taken = true; taken;) {
        matter_port_random(&s->id, sizeof s->id);
        taken = s->id == 0u;
        for (unsigned i = 0; i < MT_SESSIONS; i++) {
            taken |= &mt_sessions[i] != s && mt_sessions[i].state != MT_FREE
                     && mt_sessions[i].id == s->id;
        }
    }
    return s;
}

void mt_session_keys(struct mt_session *s, const uint8_t keys[3 * MT_KEY]) {
    memcpy(s->in, keys, MT_KEY);
    memcpy(s->out, keys + MT_KEY, MT_KEY);
    memcpy(s->challenge, keys + 2u * MT_KEY, MT_KEY);
    matter_port_random(&s->tx_ctr, sizeof s->tx_ctr);
    s->tx_ctr  = (s->tx_ctr & 0x0FFFFFFFu) + 1u;
    s->rx_max  = 0;
    s->rx_seen = UINT32_MAX;
    s->used    = mt_now;
}

void mt_sessions_close(uint8_t app, const struct mt_session *but) {
    for (unsigned i = 0; i <= MT_GROUP_SESSION; i++) {
        if (mt_sessions[i].state != MT_FREE && mt_sessions[i].app == app
            && &mt_sessions[i] != but) {
            mt_session_free(&mt_sessions[i]);
        }
    }
}

bool mt_counter_is_new(uint32_t *max, uint32_t *seen, uint32_t ctr) {
    int32_t ahead = (int32_t)(ctr - *max);
    if (ahead > 0) {
        *seen = ahead >= 32 ? 0u : *seen << ahead;
        if (ahead <= 32) {
            *seen |= 1u << (ahead - 1);
        }
        *max = ctr;
        return true;
    }
    if (ahead == 0 || ahead < -32) {
        return false;
    }
    uint32_t bit = 1u << (-ahead - 1);
    if ((*seen & bit) != 0u) {
        return false;
    }
    *seen |= bit;
    return true;
}

/* Of a connection, where the first may have any number. The numbers of one do not go round, so
 * that this state is the one at first only. */
static bool counter_is_new(struct mt_session *s, uint32_t ctr) {
    if (s->rx_max == 0u && s->rx_seen == UINT32_MAX) {
        s->rx_max  = ctr;
        s->rx_seen = 0;
        return true;
    }
    return mt_counter_is_new(&s->rx_max, &s->rx_seen, ctr);
}

/* --- Conversations --------------------------------------------------------- */
void mt_exch_free(struct mt_exch *e) {
    for (unsigned i = 0; i < MT_TX; i++) {
        if (tx[i].exch == e) {
            tx[i].exch = NULL;
        }
    }
    for (unsigned i = 0; i < MT_READS; i++) {
        if (mt_reads[i].exch == e) {
            mt_read_end(&mt_reads[i]);
        }
    }
    if (mt_shake.exch == e) {
        mt_shake.exch = NULL;
    }
    if (mt_rx.exch == e) {
        mt_rx.exch = NULL;
        mt_rx.n    = 0;
    }
    memset(e, 0, sizeof *e);
}

/* The same place in the first answer of a pairing and in that of a connection. */
void mt_put_retry(struct mt_writer *w) {
    mt_put_start(w, 5, MT_STRUCT);
    mt_put_uint(w, 1, MT_RETRY_MS); /* idle */
    mt_put_uint(w, 2, MT_RETRY_MS); /* active */
    mt_put_end(w);
}

bool mt_msg_is_waiting(const struct mt_exch *e) {
    for (unsigned i = 0; i < MT_TX; i++) {
        if (tx[i].exch == e) {
            return true;
        }
    }
    return false;
}

/* Both sides number the conversations that they begin, so a number can be in
 * use twice. */
static struct mt_exch *exch_find(uint8_t session, uint16_t id, bool ours) {
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        struct mt_exch *e = &mt_exchanges[i];
        if (e->used && e->session == session && e->id == id && e->ours == ours) {
            return e;
        }
    }
    return NULL;
}

static struct mt_exch *exch_new(uint8_t session, uint16_t id, bool ours) {
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        struct mt_exch *e = &mt_exchanges[i];
        if (!e->used) {
            memset(e, 0, sizeof *e);
            e->used    = true;
            e->used_at = mt_now;
            e->session = session;
            e->id      = id;
            e->ours    = ours;
            e->read    = MT_NO_READ;
            return e;
        }
    }
    return NULL;
}

struct mt_exch *mt_exch_begin(uint8_t session) {
    static uint16_t last;
    if (last == 0u) {
        matter_port_random(&last, sizeof last);
    }
    return exch_new(session, ++last, true);
}

bool mt_exch_ours_is_open(void) {
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        if (mt_exchanges[i].used && mt_exchanges[i].ours) {
            return true;
        }
    }
    return false;
}

/* --- Sending --------------------------------------------------------------- */
static struct mt_tx *tx_new(struct mt_exch *e) {
    for (unsigned i = 0; i < MT_TX; i++) {
        if (tx[i].exch == NULL) {
            tx[i].exch     = e;
            tx[i].building = true;
            return &tx[i];
        }
    }
    return NULL;
}

struct mt_tx *mt_msg_begin(struct mt_exch *e, struct mt_writer *w) {
    struct mt_tx *t = tx_new(e);
    if (t != NULL) {
        mt_writer_init(w, t->buf + HEAD_MAX, sizeof t->buf - HEAD_MAX - MT_TAG);
    }
    return t;
}

void mt_msg_cancel(struct mt_tx *t) {
    t->exch = NULL;
}

/* Puts the heads before n bytes at `content` and encrypts. There is room for
 * the heads before it and for the tag after it. Gives the message. */
static uint8_t *finish(struct mt_exch *e,
                       uint8_t        *content,
                       size_t         *n,
                       uint16_t        proto,
                       uint8_t         op,
                       bool            reliable,
                       uint32_t       *ctr) {
    struct mt_session *s     = session_of(e);
    size_t             plain = 6u + (e->ack_due ? 4u : 0u), head = 8u + (s == NULL ? 8u : 0u);
    uint8_t           *body = content - plain, *msg = body - head, *p;
    *ctr = s == NULL ? plain_ctr++ : s->tx_ctr++;
    p    = put(msg, s == NULL ? F_TO_NODE : 0u, 1);
    p    = put(p, s == NULL ? 0u : s->peer_id, 2);
    p    = put(p, 0, 1);
    p    = put(p, *ctr, 4);
    if (s == NULL) {
        p = put(p, mt_shake.peer, 8);
    }
    p = put(
        p, (e->ours ? X_FIRST : 0u) | (e->ack_due ? X_ACK : 0u) | (reliable ? X_ANSWER : 0u), 1);
    p = put(p, op, 1);
    p = put(p, e->id, 2);
    p = put(p, proto, 2);
    if (e->ack_due) {
        (void)put(p, e->ack, 4);
        e->ack_due = false;
    }
    size_t all = plain + *n;
    if (s != NULL) {
        uint8_t  no[13];
        uint64_t source = s->state == MT_CASE ? mt_apps[s->app].node : 0u;
        nonce(no, 0, *ctr, source);
        if (!mt_seal(s->out, no, msg, head, body, all)) {
            return NULL;
        }
        all += MT_TAG;
        s->used = mt_now;
    }
    *n = head + all;
    return msg;
}

static const struct matter_addr *addr_of(const struct mt_exch *e) {
    const struct mt_session *s = session_of(e);
    return s != NULL ? &s->addr : &mt_shake.addr;
}

void mt_msg_send(struct mt_tx *t, uint16_t proto, uint8_t op, size_t n) {
    uint8_t *msg = finish(t->exch, t->buf + HEAD_MAX, &n, proto, op, true, &t->ctr);
    if (msg == NULL) {
        t->exch = NULL;
        return;
    }
    t->building      = false;
    t->start         = (uint16_t)(msg - t->buf);
    t->n             = (uint16_t)n;
    t->tries         = 1;
    t->at            = mt_now + FIRST_MS;
    t->exch->used_at = mt_now;
    matter_port_send(addr_of(t->exch), false, msg, n);
}

void mt_msg_ack(struct mt_exch *e) {
    if (!e->ack_due) {
        return;
    }
    uint8_t  buf[HEAD_MAX + MT_TAG];
    size_t   n = 0;
    uint32_t ctr;
    uint8_t *msg = finish(e, buf + HEAD_MAX, &n, MT_PROTO_SECURE, MT_OP_ACK, false, &ctr);
    if (msg != NULL) {
        matter_port_send(addr_of(e), false, msg, n);
    }
}

bool mt_status_report(struct mt_exch *e, uint16_t code) {
    struct mt_writer w;
    struct mt_tx    *t = mt_msg_begin(e, &w);
    if (t == NULL) {
        return false;
    }
    uint8_t b[10];
    size_t  n = 8;
    (void)put(put(put(b,
                      code == MT_OK || code == MT_CLOSE ? 0u
                      : code == MT_BUSY                 ? 4u
                                                        : 1u,
                      2),
                  MT_PROTO_SECURE,
                  4),
              code,
              2);
    if (code == MT_BUSY) { /* when to try again, in ms */
        (void)put(b + 8, 2000, 2);
        n = 10;
    }
    mt_put_raw(&w, b, n);
    e->closing = true;
    mt_msg_send(t, MT_PROTO_SECURE, MT_OP_STATUS, w.n);
    return true;
}

/* --- Receiving ------------------------------------------------------------- */
static void acknowledged(const struct mt_exch *e, uint32_t ctr) {
    for (unsigned i = 0; i < MT_TX; i++) {
        if (tx[i].exch == e && !tx[i].building && tx[i].ctr == ctr) {
            tx[i].exch = NULL;
        }
    }
}

/* A message on a connection that does nothing but acknowledge one of ours. It
 * is taken in also while another message is being worked on: that one may be
 * waiting for the very place that this frees. */
#define ACK_LEN (6u + 4u + MT_TAG) /* after the head */
static void acknowledges(struct mt_exch *e, uint32_t ctr) {
    acknowledged(e, ctr);
    /* While storage works on a message, that one's memory stays. */
    if (e->closing && !mt_msg_is_waiting(e) && !(mt_store_is_open() && e == mt_rx.exch)) {
        mt_exch_free(e);
    }
}

/* The same without encryption, for the last word of a pairing or a connection:
 * until it is acknowledged no other app can begin one. */
#define PLAIN_LEN (8u + 8u + 6u + 4u)
static bool plain_acknowledges(const uint8_t *p) {
    struct mt_exch *e = mt_shake.exch;
    if (p[0] != F_SOURCE || get16(p + 1) != 0u || p[3] != 0u || e == NULL
        || (get32(p + 8) | (uint64_t)get32(p + 12) << 32) != mt_shake.peer
        || (p[16] & (X_FIRST | X_ACK)) != (X_FIRST | X_ACK) || p[17] != MT_OP_ACK
        || get16(p + 18) != e->id || get16(p + 20) != MT_PROTO_SECURE) {
        return false;
    }
    acknowledges(e, get32(p + 22));
    return true;
}

/* Short messages on a connection that came while another one was worked on. Most
 * are an app's word that it has a part of a report. Each answers a message of
 * ours, so there are as many places as for those. Without them an app gives its
 * connection up while another one pairs: that takes seconds, and an app says it
 * for 2 to 4 seconds. */
static struct {
    struct matter_addr from;
    uint8_t            n, at, buf[64]; /* at: the order in which they came */
} later[MT_TX];
static uint8_t came;

/* And longer ones. Messages to a group come once only, from most senders, and the bridge works for
 * more than a second on one message when an app connects: whoever presses a button a few times then
 * wants each to count. And one of what an app asks for, as Home Assistant's to read something has
 * 65 bytes and is sent five times in 8 seconds. So a message to a group takes that one's place if
 * there is no other. */
#define LONG 4u
static struct {
    struct matter_addr from;
    uint8_t            n, at, buf[MT_GROUP_MAX];
    bool               to_group;
} later_long[LONG];

/* False if there is no place. The same one again needs none: whoever repeats what he hears would
 * keep others out. */
static bool keep_long(const struct matter_addr *from, const uint8_t *data, size_t n, bool group) {
    unsigned place = LONG, asked = LONG;
    if (mt_rx.exch == NULL && mt_rx.n == n && memcmp(mt_rx.buf, data, n) == 0) {
        return true; /* that one is not opened yet, so its counter is still new */
    }
    for (unsigned k = 0; k < LONG; k++) {
        if (later_long[k].n == 0u) {
            place = k;
        } else if (later_long[k].n == n && memcmp(later_long[k].buf, data, n) == 0) {
            return true;
        } else if (!later_long[k].to_group) {
            asked = k;
        }
    }
    if (group && place == LONG) {
        place = asked;
    }
    if (place == LONG || (!group && asked != LONG)) {
        return false;
    }
    memcpy(later_long[place].buf, data, n);
    later_long[place].from     = *from;
    later_long[place].n        = (uint8_t)n;
    later_long[place].at       = came++;
    later_long[place].to_group = group;
    return true;
}

/* What it acknowledges counts at once. The rest of it waits. */
__attribute__((noinline)) static bool
while_busy(const struct matter_addr *from, const uint8_t *data, size_t n) {
    uint8_t p[MT_GROUP_MAX], no[13];
    if (n == PLAIN_LEN) {
        return plain_acknowledges(data);
    }
    size_t head = n < 8u ? 0u : head_of(data[0]);
    if (head == 0u || n < head + ACK_LEN || n > sizeof p || data[3] != 0u) {
        return false;
    }
    memcpy(p, data, n);
    uint8_t i = 0;
    while (i < MT_SESSIONS
           && (mt_sessions[i].state < MT_PASE || mt_sessions[i].id != get16(p + 1))) {
        i++;
    }
    if (i == MT_SESSIONS) {
        return false;
    }
    struct mt_session *s = &mt_sessions[i];
    nonce(no, 0, get32(p + 4), s->peer);
    if (!mt_unseal(s->in, no, p, head, p + head, n - head - MT_TAG)) {
        return false;
    }
    const uint8_t  *x     = p + head;
    bool            alone = x[1] == MT_OP_ACK && get16(x + 4) == MT_PROTO_SECURE;
    struct mt_exch *e     = exch_find(i, get16(x + 2), (x[0] & X_FIRST) == 0u);
    if (e != NULL && (x[0] & X_ACK) != 0u && (!alone || counter_is_new(s, get32(p + 4)))) {
        if (alone) {
            acknowledges(e, get32(x + 6));
        } else {
            acknowledged(e, get32(x + 6));
        }
    }
    /* The word on which a long answer goes on counts at once too. With five apps that read at the
     * same time there are more of them than places, and one app could have bad luck each time. */
    if (e != NULL && e != mt_rx.exch && (x[0] & (X_ACK | X_ANSWER)) == (X_ACK | X_ANSWER)
        && (x[0] & (X_EXTRA | X_VENDOR)) == 0u && get16(x + 4) == MT_PROTO_IM
        && mt_im_wants_more(e, x[1], x + 10, n - head - 10u - MT_TAG)
        && counter_is_new(s, get32(p + 4))) {
        s->used    = mt_now;
        s->addr    = *from;
        e->used_at = mt_now;
        e->ack     = get32(p + 4);
        e->ack_due = true;
        mt_im_more(e);
        mt_msg_ack(e);
        return true;
    }
    if (!alone && n > sizeof later[0].buf) { /* a short one would keep these out */
        return keep_long(from, data, n, false);
    }
    for (unsigned k = 0; !alone && n <= sizeof later[0].buf && k < MT_TX; k++) {
        if (later[k].n == 0u) {
            memcpy(later[k].buf, data, n);
            later[k].from = *from;
            later[k].n    = (uint8_t)n;
            later[k].at   = came++;
            return true;
        }
    }
    return alone;
}

static bool begin_with(const struct matter_addr *from, const void *data, size_t n) {
    if (n == 0u || n > sizeof mt_rx.buf || !mt_ready) {
        return false;
    }
    memcpy(mt_rx.buf, data, n);
    mt_rx.from = *from;
    mt_rx.n    = n;
    mt_rx.step = 0;
    mt_rx.exch = NULL;
    return true;
}

/* The oldest first: of two targets that an app sends the last one has to stay. */
static void take_kept(void) {
    if (mt_rx.n != 0u) {
        return;
    }
    uint8_t                   none = 0, *n = &none, age = 0;
    const uint8_t            *data = NULL;
    const struct matter_addr *from = NULL;
    for (unsigned k = 0; k < MT_TX; k++) {
        if (later[k].n != 0u && (uint8_t)(came - later[k].at) > age) {
            age  = (uint8_t)(came - later[k].at);
            n    = &later[k].n;
            data = later[k].buf;
            from = &later[k].from;
        }
    }
    for (unsigned k = 0; k < LONG; k++) {
        if (later_long[k].n != 0u && (uint8_t)(came - later_long[k].at) > age) {
            age  = (uint8_t)(came - later_long[k].at);
            n    = &later_long[k].n;
            data = later_long[k].buf;
            from = &later_long[k].from;
        }
    }
    if (from != NULL) {
        (void)begin_with(from, data, *n);
        *n = 0;
    }
}

bool matter_receive(const struct matter_addr *from, const void *data, size_t n) {
    take_kept();
    if (mt_rx.n != 0u) {
        /* Only a real one: a forged one would take the place of others. */
        return mt_group_would_open(data, n) ? keep_long(from, data, n, true)
                                            : while_busy(from, data, n);
    }
    return begin_with(from, data, n);
}

/* Whoever pairs or connects answers within a second or two. One that does not may have
 * nothing in mind but the place: then someone else has it. */
#define QUIET_MS 4000u
static bool gives_way(void) {
    return mt_due(mt_shake.exch->used_at + QUIET_MS)
           && memcmp(mt_shake.addr.ip, mt_rx.from.ip, sizeof mt_rx.from.ip) != 0;
}

/* A message to a group. It has no conversation: whatever is asked, nothing is sent back. */
static bool take_group(void) {
    uint8_t *x = mt_rx.buf + MT_GROUP_HEAD;
    if (!mt_group_open(mt_rx.buf, mt_rx.n) || x[0] != X_FIRST) {
        return false;
    }
    mt_rx.op    = x[1];
    mt_rx.proto = get16(x + 4);
    mt_rx.exch =
        mt_rx.proto == MT_PROTO_IM ? exch_new(MT_GROUP_SESSION, get16(x + 2), false) : NULL;
    mt_rx.data   = x + 6;
    mt_rx.data_n = mt_rx.n - MT_GROUP_HEAD - 6u - MT_TAG;
    return mt_rx.exch != NULL;
}

/* The heads, the encryption and the counters. True if there is a message to
 * work on, which is then in mt_rx. */
static bool take(void) {
    uint8_t *p = mt_rx.buf, *end = p + mt_rx.n;
    if (mt_rx.n < 8u) {
        return false;
    }
    uint8_t  flags = p[0], security = p[3];
    uint16_t id = get16(p + 1);
    mt_rx.ctr   = get32(p + 4);
    p += 8;
    if (security != 0u) {
        return take_group();
    }
    /* Version 0; on a connection no private heads, and no extensions. */
    size_t head = head_of(flags);
    if (head == 0u || mt_rx.n < head || security != 0u) {
        return false;
    }
    uint64_t source = 0;
    if ((flags & F_SOURCE) != 0u) {
        source = get32(p) | (uint64_t)get32(p + 4) << 32;
    }
    p                     = mt_rx.buf + head;
    struct mt_session *s  = NULL;
    uint8_t            si = MT_NO_SESSION;
    if (id != 0u) {
        for (uint8_t i = 0; i < MT_SESSIONS; i++) {
            if (mt_sessions[i].state >= MT_PASE && mt_sessions[i].id == id) {
                s  = &mt_sessions[i];
                si = i;
            }
        }
        if (s == NULL || end - p < (int)MT_TAG) {
            return false;
        }
        uint8_t no[13];
        nonce(no, security, mt_rx.ctr, s->peer);
        end -= MT_TAG;
        if (!mt_unseal(s->in, no, mt_rx.buf, (size_t)(p - mt_rx.buf), p, (size_t)(end - p))) {
            return false;
        }
    }
    if (end - p < 6) {
        return false;
    }
    uint8_t x   = p[0];
    mt_rx.op    = p[1];
    uint16_t ex = get16(p + 2);
    mt_rx.proto = get16(p + 4);
    p += 6;
    if ((x & (X_EXTRA | X_VENDOR)) != 0u) {
        return false;
    }
    uint32_t ack = 0;
    if ((x & X_ACK) != 0u) {
        if (end - p < 4) {
            return false;
        }
        ack = get32(p);
        p += 4;
    }
    bool            first = (x & X_FIRST) != 0u;
    struct mt_exch *e     = exch_find(si, ex, !first);
    bool            fresh;
    if (s != NULL) {
        fresh = counter_is_new(s, mt_rx.ctr);
        if (fresh) { /* anyone who hears a message can send it again from elsewhere */
            s->used = mt_now;
            s->addr = mt_rx.from;
        }
    } else {
        /* Without encryption only the messages that pair or connect mean
         * anything, and one side at a time can. */
        bool begins = mt_rx.proto == MT_PROTO_SECURE
                      && (mt_rx.op == MT_OP_PBKDF_REQ || mt_rx.op == MT_OP_SIGMA1);
        if (!first || (flags & F_SOURCE) == 0u) {
            return false;
        }
        if (e != NULL && source != mt_shake.peer) {
            e = NULL;
        }
        if (e == NULL) {
            if (!begins || (mt_shake.exch != NULL && !gives_way())) {
                /* Another is at it. The app tries again by itself. */
                return false;
            }
            if (mt_shake.exch != NULL) {
                mt_shake_end(false);
            }
            mt_shake.last = mt_rx.ctr - 1u;
        }
        mt_shake.peer = source;
        mt_shake.addr = mt_rx.from;
        fresh         = (int32_t)(mt_rx.ctr - mt_shake.last) > 0;
        /* An acknowledgement may come before a message that is older and is sent
         * again. That one is still new. */
        if (fresh && !(mt_rx.proto == MT_PROTO_SECURE && mt_rx.op == MT_OP_ACK)) {
            mt_shake.last = mt_rx.ctr;
        }
    }
    if (e != NULL && (x & X_ACK) != 0u) {
        acknowledged(e, ack);
        if (e->closing && !mt_msg_is_waiting(e)) {
            if ((x & X_ANSWER) != 0u) {
                e->ack     = mt_rx.ctr;
                e->ack_due = true;
                mt_msg_ack(e);
            }
            mt_exch_free(e);
            return false;
        }
    }
    if (mt_rx.proto == MT_PROTO_SECURE && mt_rx.op == MT_OP_ACK) {
        return false;
    }
    bool new_one = e == NULL && fresh && first;
    if (new_one) {
        e = exch_new(si, ex, false);
    }
    if (e == NULL) {
        /* A message whose conversation is over: acknowledged again, as the
         * first acknowledgement may be lost. */
        if (s != NULL && !(first && fresh) && (x & X_ANSWER) != 0u
            && (e = exch_new(si, ex, !first)) != NULL) {
            e->ack     = mt_rx.ctr;
            e->ack_due = true;
            mt_msg_ack(e);
            mt_exch_free(e);
        }
        return false;
    }
    if (s == NULL && new_one) {
        mt_shake.exch = e;
    }
    if ((x & X_ANSWER) != 0u) {
        e->ack     = mt_rx.ctr;
        e->ack_due = true;
    }
    if (!fresh) {
        mt_msg_ack(e);
        return false;
    }
    e->used_at   = mt_now;
    mt_rx.exch   = e;
    mt_rx.data   = p;
    mt_rx.data_n = (size_t)(end - p);
    return true;
}

static bool secure_message(void) {
    if (mt_rx.exch->session == MT_NO_SESSION) {
        return mt_rx.op >= MT_OP_SIGMA1 && mt_rx.op < MT_OP_STATUS ? mt_case_message()
                                                                   : mt_pase_message();
    }
    /* On a connection: only that it ends. */
    if (mt_rx.op == MT_OP_STATUS && mt_rx.data_n >= 8u && get16(mt_rx.data + 6) == MT_CLOSE) {
        mt_session_free(&mt_sessions[mt_rx.exch->session]);
        return true;
    }
    mt_msg_ack(mt_rx.exch);
    mt_exch_free(mt_rx.exch);
    return true;
}

static void send_again(void) {
    for (unsigned i = 0; i < MT_TX; i++) {
        struct mt_tx *t = &tx[i];
        if (t->exch == NULL || t->building || !mt_due(t->at)) {
            continue;
        }
        if (t->tries == TRIES) {
            matter_port_log("no answer to a message, conversation", t->exch->id);
            if (t->exch == mt_shake.exch) {
                mt_shake_end(false);
            } else {
                /* An app that did not take a report is gone, or has another
                 * connection by now: each more report to it would only keep
                 * those of the other apps waiting. */
                bool    ours    = t->exch->ours;
                uint8_t session = t->exch->session;
                mt_exch_free(t->exch);
                if (ours) {
                    mt_subs_end(session);
                }
            }
            continue;
        }
        /* 1.6 times longer each time, and up to a quarter more by chance. */
        uint32_t wait = FIRST_MS, r;
        for (unsigned k = 1; k < t->tries; k++) {
            wait = wait * 8u / 5u;
        }
        matter_port_random(&r, sizeof r);
        t->at = mt_now + wait + r % (wait / 4u);
        t->tries++;
        matter_port_send(addr_of(t->exch), false, t->buf + t->start, t->n);
    }
}

/* An app that goes away in the middle of a conversation leaves its place to
 * others after this time. */
#define SILENT_MS 30000u
static void forget_silent(void) {
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        struct mt_exch *e = &mt_exchanges[i];
        if (e->used && e != mt_shake.exch && mt_due(e->used_at + SILENT_MS)) {
            mt_exch_free(e);
        }
    }
}

void matter_init(uint32_t now_ms) {
    mt_now = now_ms;
    mt_page_start();
    matter_port_random(&plain_ctr, sizeof plain_ctr);
    plain_ctr = (plain_ctr & 0x0FFFFFFFu) + 1u;
    mbedtls_sha256_init(&mt_shake.hash);
    mt_failsafe.app = mt_failsafe.owner = mt_failsafe.from = MT_NO_APP;
    for (unsigned i = 0; i < MT_READS; i++) {
        mt_reads[i].sub = MT_NO_SUB;
    }
}

bool matter_is_ready(void) {
    return mt_ready;
}

/* What ends by itself. True if a pairing was undone, which can take a while. */
static bool in_time(void) {
    if (mt_shake.next != 0u && mt_due(mt_shake.until)) {
        mt_shake_end(false);
    }
    bool undo = mt_failsafe.armed && mt_due(mt_failsafe.until);
    if (undo) {
        matter_port_log("a pairing was not finished in time", 0);
        mt_failsafe_undo();
    }
    forget_silent();
    mt_window_poll();
    return undo;
}

/* One step of the message that is there. While it takes several, no other is taken in. */
static void message(void) {
    if (mt_rx.exch == NULL && !take()) {
        mt_rx.n = 0;
        return;
    }
    bool done = true;
    if (mt_rx.proto == MT_PROTO_SECURE) {
        done = secure_message();
    } else if (mt_rx.proto == MT_PROTO_IM && mt_rx.exch->session != MT_NO_SESSION) {
        done = mt_im_message();
    } else {
        mt_exch_free(mt_rx.exch);
    }
    if (mt_rx.exch != NULL) {
        mt_msg_ack(mt_rx.exch); /* before the long steps, not after */
    }
    if (done) {
        mt_rx.exch = NULL;
        mt_rx.n    = 0;
    }
}

bool matter_poll(uint32_t now_ms) {
    mt_now        = now_ms;
    bool answered = mt_store_step();
    if (mt_store_is_open()) {
        return false;
    }
    if (!mt_ready) {
        return mt_keep_load();
    }
    if (mt_im_is_building()) {
        return mt_im_poll();
    }
    if (!mt_home_is_ready()) {
        return false;
    }
    mt_page_poll();
    if (!answered) { /* it could end the conversation that the answer is for */
        send_again();
    }
    mt_home_poll(); /* before a message, so that its answer has it */
    bool kept = mt_keep_poll(answered);
    if (mt_store_is_open()) {
        return false;
    }
    take_kept();
    /* Between two messages, never instead of them: a flood of messages must not keep an
     * app in that has to go, or a window open. A message that takes several passes is
     * done first. */
    if (mt_rx.exch == NULL && (in_time() || mt_app_poll())) {
        return true;
    }
    if (mt_rx.n != 0u) {
        /* Its sender waits, but every other time so do the apps for their reports. */
        static bool others;
        if (others && mt_rx.exch == NULL) {
            others = false;
            if (mt_window_step() || mt_im_poll() || mt_sub_poll()) {
                return true;
            }
        }
        others   = true;
        bool ask = mt_mdns_next() == 0u;
        message();
        /* It is put together where the message was. */
        if (ask && mt_rx.n == 0u) {
            (void)mt_mdns_poll();
        }
        return true;
    }
    return kept || mt_window_step() || mt_im_poll() || mt_sub_poll() || mt_mdns_poll();
}

static uint32_t sooner(uint32_t least, uint32_t at) {
    uint32_t left = mt_due(at) ? 0u : at - mt_now;
    return left < least ? left : least;
}

uint32_t matter_next_ms(uint32_t now_ms) {
    mt_now        = now_ms;
    uint32_t next = mt_keep_next();
    if (mt_store_is_open()) {
        return next;
    }
    if (!mt_ready || !mt_home_is_ready()) {
        return 10u;
    }
    if (mt_page_is_waiting()) {
        return 0;
    }
    uint32_t w = mt_mdns_next();
    next       = w < next ? w : next;
    w          = mt_app_next();
    next       = w < next ? w : next;
    w          = mt_window_next();
    next       = w < next ? w : next;
    w          = mt_sub_next();
    next       = w < next ? w : next;
    for (unsigned i = 0; i < MT_TX; i++) {
        if (tx[i].exch != NULL && !tx[i].building) {
            next = sooner(next, tx[i].at);
        }
    }
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        if (mt_exchanges[i].used && &mt_exchanges[i] != mt_shake.exch) {
            next = sooner(next, mt_exchanges[i].used_at + SILENT_MS);
        }
    }
    if (mt_shake.next != 0u) {
        next = sooner(next, mt_shake.until);
    }
    if (mt_failsafe.armed) {
        next = sooner(next, mt_failsafe.until);
    }
    return next;
}
