#define _GNU_SOURCE /* memmem() */
/* The Matter stack (matter/): its cryptography and certificates against the
 * public test data of the Matter SDK, and all of it against a small app that
 * pairs, connects, reads, sets zones, is told of changes and sends nonsense.
 * The zones are in the framework's own tables (matter/home.h). That real controllers pair with
 * it is checked by hand, with matter/tap.c. */
#include "bridge.h"
#include "bridge_apps.h"
#include "coordinator/schedule.h"
#include "matter/home.h"
#include "matter/vectors.h"
#include "mt.h"
#include "test.h"

#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

/* --- The board --------------------------------------------------------------- */
static uint32_t now = 1000;
static unsigned pace; /* the ms that a pass takes; 0: the clock stands still in settle() */
static uint64_t random_state = 1;
void            matter_port_random(void *out, size_t n) {
    uint8_t *p = out;
    while (n-- > 0u) {
        random_state = random_state * 6364136223846793005u + 1442695040888963407u;
        *p++         = (uint8_t)(random_state >> 56);
    }
}
static uint32_t dice(uint32_t n) {
    uint32_t v;
    matter_port_random(&v, sizeof v);
    return v % n;
}
void *tls_calloc(size_t n, size_t size) {
    return calloc(n, size);
}
void tls_free(void *p) {
    free(p);
}
void matter_port_mac(uint8_t mac[6]) {
    memcpy(mac, "\x02\0\0\0\0\x01", 6);
}
static unsigned groups_told; /* that other addresses are to be joined */
void            matter_port_groups_changed(void) {
    groups_told++;
}
bool matter_port_address(unsigned i, uint8_t ip[16]) {
    memset(ip, 0, 16);
    ip[0]  = 0xfe;
    ip[1]  = 0x80;
    ip[15] = 1;
    return i == 0u;
}
void matter_port_log(const char *what, uint32_t value) {
    (void)what;
    (void)value;
}

enum matter_boot matter_port_boot(void) {
    return MATTER_BOOT_POWER;
}

static struct {
    uint8_t p[MATTER_RECORD_MAX];
    size_t  n;
} records[MT_APPS + 1u][MATTER_RECORDS];
static unsigned busy; /* so many calls before one is done */
static unsigned calls;
static bool     broken;
static unsigned budget = UINT32_MAX; /* so many records, then the power goes */
enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n) {
    if (calls++ < busy) {
        return MATTER_IO_BUSY;
    }
    calls = 0;
    CHECK(app < MT_APPS || (app == MT_APPS && what == MATTER_RECORD_APP));
    CHECK(records[app][what].n <= max);
    *n = records[app][what].n;
    memcpy(out, records[app][what].p, *n);
    return broken ? MATTER_IO_FAILED : MATTER_IO_DONE;
}
enum matter_io matter_port_write(unsigned                  app,
                                 enum matter_record        what,
                                 const struct matter_part *parts,
                                 unsigned                  n) {
    if (calls++ < busy) {
        return MATTER_IO_BUSY;
    }
    if (budget == 0u) {
        return MATTER_IO_BUSY;
    }
    budget -= budget != UINT32_MAX;
    calls    = 0;
    size_t k = 0;
    if (broken) {
        return MATTER_IO_FAILED;
    }
    CHECK(n <= MATTER_PARTS_MAX);
    for (unsigned i = 0; i < n; i++) {
        CHECK(k + parts[i].n <= MATTER_RECORD_MAX);
        memcpy(records[app][what].p + k, parts[i].p, parts[i].n);
        k += parts[i].n;
    }
    records[app][what].n = k;
    return MATTER_IO_DONE;
}

/* What the bridge sent last, that is not only an acknowledgement. */
static struct {
    uint8_t p[MATTER_MTU];
    size_t  n;
} sent, told;              /* told: over mDNS */
static int      told_mode; /* who lets an app pair: 1 the owner, 2 an app */
static unsigned lose;      /* one of so many datagrams is lost */
static unsigned sent_count;
static bool     is_news(const uint8_t *p, size_t n); /* a report that the bridge began */
/* For test_matter_attacks.c: sees every datagram that goes out. */
static void (*sees)(bool from_mdns, const uint8_t *d, size_t n);
void matter_port_send(const struct matter_addr *to, bool mdns, const void *data, size_t n) {
    if (sees != NULL) {
        sees(mdns, data, n);
    }
    CHECK(n <= MATTER_MTU);
    if (mdns) {
        CHECK(to->port != 0u);
        memcpy(told.p, data, n);
        told.n           = n;
        const uint8_t *m = memmem(data,
                                  n,
                                  "\x04"
                                  "CM=",
                                  4);
        told_mode        = m != NULL ? m[4] - '0' : told_mode;
    } else if (n != (*(const uint8_t *)data == 0u ? 34u : 26u) && (lose == 0u || dice(lose) != 0u)
               && !is_news(data, n)) {
        /* An acknowledgement alone has 34 bytes, or 26 without encryption. */
        memcpy(sent.p, data, n);
        sent.n = n;
        sent_count++;
    }
}

/* --- The app ----------------------------------------------------------------- */
static const struct matter_addr us = {{0xfe, 0x80, [15] = 2}, 50000};
static struct app {
    uint8_t  to[MT_KEY], from[MT_KEY];
    uint16_t peer_session; /* the bridge's number of the connection */
    uint32_t ctr, plain_ctr, theirs;
    uint16_t exch;
    uint64_t node, peer; /* ours, the bridge's */
    uint8_t  challenge[MT_KEY];
    uint8_t  root[MT_PRIV], root_pub[MT_POINT], key[MT_PRIV], pub[MT_POINT], ipk[MT_KEY];
    uint8_t  noc[MT_CERT_MAX], rcac[MT_CERT_MAX];
    size_t   noc_n, rcac_n;
} app;

static void put_le(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        p[i] = (uint8_t)(v >> (8u * i));
    }
}
static uint64_t get_le(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    while (n-- > 0u) {
        v = v << 8 | p[n];
    }
    return v;
}

/* The last message of a conversation that the bridge began. */
static struct {
    uint8_t  p[MATTER_MTU];
    size_t   n; /* 0: none since it was looked at */
    uint8_t  op;
    uint16_t exch;
    uint32_t ctr;
    unsigned count;
} news;
static uint8_t last_out[MATTER_MTU]; /* the last one of all, for whom it may be */
static size_t  last_out_n;
static bool    is_news(const uint8_t *data, size_t n) {
    uint8_t m[MATTER_MTU], no[13] = {0};
    if (data != last_out) {
        memcpy(last_out, data, n);
        last_out_n = n;
    }
    if (data[0] != 0u || get_le(data + 1, 2) == 0u || app.node == 0u) {
        return false;
    }
    memcpy(m, data, n);
    memcpy(no + 1, m + 4, 4);
    put_le(no + 5, app.peer, 8);
    if (!mt_unseal(app.from, no, m, 8, m + 8, n - 8u - MT_TAG) || (m[8] & 1u) == 0u) {
        return false;
    }
    CHECK((m[8] & 4u) != 0u); /* it wants to be acknowledged */
    size_t head = 8u + 6u + ((m[8] & 2u) != 0u ? 4u : 0u);
    news.n      = n - MT_TAG - head;
    news.op     = m[9];
    news.exch   = (uint16_t)get_le(m + 10, 2);
    news.ctr    = (uint32_t)get_le(m + 4, 4);
    news.count++;
    memcpy(news.p, m + head, news.n);
    return true;
}

/* What the owner does on the config page after so many more passes of the bridge. */
static void (*owner_does)(void);
static unsigned owner_after;
static bool     acted; /* so an app may get no answer, or another one */

/* Lets the bridge work until it waits. */
static void settle(void) {
    for (unsigned i = 0; i < 4000u; i++) {
        now += pace;
        home_run(now);
        bool more = matter_poll(now) || mt_store_is_open();
        if (owner_does != NULL && owner_after-- == 0u) {
            owner_does();
            owner_does = NULL;
            more       = true;
        }
        if (!more) {
            break;
        }
    }
}

static void thanks(bool secure);
static bool overtaken; /* without encryption, by an acknowledgement sent after it */
static bool deaf;      /* sends once, and does not look for an answer */
static bool hasty;     /* and the bridge does not work on it yet */
/* Some apps put node numbers in the head: the first byte of the message says which. */
static uint8_t names;
static uint8_t message[MATTER_MTU];
static size_t  message_n;
/* For test_matter_random.c: hears every message before it is encrypted. */
static void (*overhears)(bool secure, uint16_t proto, uint8_t op, const uint8_t *p, size_t n);
/* Sends one message, and gives the content of the answer; NULL if none. */
static const uint8_t *
say(bool secure, bool first, uint16_t proto, uint8_t op, const uint8_t *p, size_t n, size_t *got) {
    uint8_t *m = message, no[13] = {0};
    size_t   head;
    if (overhears != NULL) {
        overhears(secure, proto, op, p, n);
    }
    app.exch = first ? (uint16_t)(app.exch + 1u) : app.exch;
    head     = 8u + ((names & 4u) != 0u ? 8u : 0u) + ((names & 1u) != 0u ? 8u : 0u);
    memset(m, 0x5A, head);
    m[0] = secure ? names : 4;
    put_le(m + 1, secure ? app.peer_session : 0u, 2);
    m[3] = 0;
    put_le(m + 4, secure ? app.ctr : app.plain_ctr, 4);
    if (!secure) {
        put_le(m + 8, 0x1122334455667788u, 8);
        head = 16;
    }
    uint8_t *b = m + head;
    b[0]       = (uint8_t)(1u | 4u | (first ? 0u : 2u));
    b[1]       = op;
    put_le(b + 2, app.exch, 2);
    put_le(b + 4, proto, 2);
    b += 6;
    if (!first) {
        put_le(b, app.theirs, 4);
        b += 4;
    }
    memcpy(b, p, n);
    size_t all = (size_t)(b - m) + n;
    if (secure) {
        put_le(no + 1, app.ctr, 4);
        put_le(no + 5, app.node, 8);
        CHECK(mt_seal(app.to, no, m, head, m + head, all - head));
        all += MT_TAG;
        app.ctr++;
    } else {
        app.plain_ctr++;
    }
    message_n = all;
    if (overtaken && !secure && !first) {
        thanks(false);
    }
    sent.n = 0;
    if (deaf) {
        (void)matter_receive(&us, m, all);
        if (!hasty) {
            settle();
        }
        return NULL;
    }
    for (unsigned tries = 0; tries < 60u && sent.n == 0u; tries++) {
        if (lose == 0u || dice(lose) != 0u) {
            (void)matter_receive(&us, m, all);
        }
        settle();
        now += sent.n == 0u ? 700u : 5u;
    }
    if (sent.n == 0u) {
        return NULL;
    }
    m = sent.p;
    if (secure) {
        CHECK_EQ(m[0], 0);
        memset(no, 0, sizeof no);
        put_le(no + 1, get_le(m + 4, 4), 4);
        put_le(no + 5, app.peer, 8);
        if (!mt_unseal(app.from, no, m, 8, m + 8, sent.n - 8u - MT_TAG)) {
            CHECK(!"the answer's proof");
            return NULL;
        }
        sent.n -= MT_TAG;
        head = 8;
    } else {
        CHECK_EQ(m[0], 1);
        head = 16;
    }
    app.theirs = (uint32_t)get_le(m + 4, 4);
    b          = m + head;
    CHECK((b[0] & 1u) == 0u);
    CHECK_EQ(get_le(b + 2, 2), app.exch);
    *got = b[1];
    head += (b[0] & 2u) != 0u ? 10u : 6u;
    message_n = sent.n - head;
    return m + head;
}

/* The next message comes while the bridge has another one to work on. */
static bool ack_late, answer_late;
static void keep_busy(void) {
    uint8_t other[100] = {1};
    CHECK(matter_receive(&us, other, sizeof other));
    /* Too short for anything. The address checker sees if more is read. */
    for (size_t n = 0; n < 8u; n++) {
        uint8_t *end = malloc(8);
        CHECK(end != NULL && !matter_receive(&us, (uint8_t *)memset(end, 5, 8) + 8u - n, n));
        free(end);
    }
}
/* The last word on an answer: the bridge need not send it again. */
static void thanks(bool secure) {
    uint8_t p[34], no[13] = {0};
    size_t  head = secure ? 8 : 16, n = secure ? 34 : 26;
    memset(p, 0, sizeof p);
    p[0] = secure ? 0 : 4;
    put_le(p + 1, secure ? app.peer_session : 0u, 2);
    put_le(p + 4, secure ? app.ctr : app.plain_ctr, 4);
    if (!secure) {
        put_le(p + 8, 0x1122334455667788u, 8);
    }
    p[head]     = 3;
    p[head + 1] = MT_OP_ACK;
    put_le(p + head + 2, app.exch, 2);
    put_le(p + head + 6, app.theirs, 4);
    if (secure) {
        put_le(no + 1, app.ctr++, 4);
        put_le(no + 5, app.node, 8);
        CHECK(mt_seal(app.to, no, p, 8, p + 8, 10));
    } else {
        app.plain_ctr++;
    }
    if (ack_late && !secure && app.peer != 0u) {
        ack_late = false;
        keep_busy();
        CHECK(matter_receive(&us, p, n));
    } else {
        (void)matter_receive(&us, p, n);
    }
    settle();
}

static uint32_t code_of(const char *text) {
    /* 1 digit: the discriminator's top; 5: the code's low 14 bits; 4: the rest */
    unsigned long a = 0, b = 0;
    for (unsigned i = 1; i < 6u; i++) {
        a = a * 10u + (unsigned long)(text[i] - '0');
    }
    for (unsigned i = 6; i < 10u; i++) {
        b = b * 10u + (unsigned long)(text[i] - '0');
    }
    return (uint32_t)((a & 0x3FFFu) | b << 14);
}

static char code_text[MATTER_CODE_MAX], qr_text[MATTER_QR_MAX];

static void hash_part(mbedtls_sha256_context *h, const void *p, size_t n) {
    uint8_t len[8];
    put_le(len, n, 8);
    (void)mbedtls_sha256_update(h, len, 8);
    (void)mbedtls_sha256_update(h, p, n);
}

/* The first answer of a pairing or a connection says when to send again, as mDNS does. */
static void is_retry(struct mt_reader *r, unsigned *n) {
    struct mt_reader in;
    if (r->tag == 5 && mt_enter(r, &in)) {
        while (mt_next(&in)) {
            CHECK_EQ(in.value, 1000);
            *n |= 1u << in.tag;
        }
    }
}

static unsigned rounds_are = 1000;
/* The app's side of SPAKE2+. True once there is a connection. */
static bool pase(uint32_t code) {
    uint8_t                m[200], random[32], w0[MT_PRIV], w1[MT_PRIV], hash[MT_HASH];
    struct mt_writer       w;
    struct mt_reader       r, in;
    size_t                 op;
    mbedtls_sha256_context h;
    matter_port_random(random, sizeof random);
    app.peer = app.node = 0;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, random, 32);
    mt_put_uint(&w, 2, 77);
    mt_put_uint(&w, 3, 0);
    mt_put_bool(&w, 4, false);
    mt_put_end(&w);
    mbedtls_sha256_init(&h);
    (void)mbedtls_sha256_starts(&h, 0);
    (void)mbedtls_sha256_update(&h, (const uint8_t *)"CHIP PAKE V1 Commissioning", 26);
    (void)mbedtls_sha256_update(&h, m, w.n);
    const uint8_t *p = say(false, true, 0, MT_OP_PBKDF_REQ, m, w.n, &op);
    if (p == NULL || op != MT_OP_PBKDF_RESP) {
        return false;
    }
    (void)mbedtls_sha256_update(&h, p, message_n);
    (void)mbedtls_sha256_finish(&h, hash);
    uint8_t  salt[32];
    size_t   salt_n = 0;
    unsigned rounds = 0, retries = 0;
    CHECK(mt_open(&r, p, message_n, MT_STRUCT));
    while (mt_next(&r)) {
        if (r.tag == 1) {
            CHECK_MEM(r.data, random, 32);
        } else if (r.tag == 3) {
            app.peer_session = (uint16_t)r.value;
        } else if (r.tag == 4 && mt_enter(&r, &in)) {
            while (mt_next(&in)) {
                if (in.tag == 1) {
                    rounds = (unsigned)in.value;
                } else if (in.len <= sizeof salt) {
                    salt_n = in.len;
                    memcpy(salt, in.data, in.len);
                }
            }
        }
        is_retry(&r, &retries);
    }
    CHECK_EQ(retries, 6); /* idle and active */
    CHECK_EQ(rounds, rounds_are);
    CHECK(mt_spake_secrets(code, salt, salt_n, rounds, w0, w1));
    uint8_t x[MT_PRIV], X[MT_POINT], Y[MT_POINT], t[MT_POINT], Z[MT_POINT], V[MT_POINT];
    CHECK(mt_p256_key(x, X) && mt_p256_mul(w0, mt_spake_m, t) && mt_p256_add(X, t, false, X));
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, X, MT_POINT);
    mt_put_end(&w);
    p = say(false, false, 0, MT_OP_PAKE1, m, w.n, &op);
    if (p == NULL || op != MT_OP_PAKE2) {
        return false;
    }
    uint8_t proof[MT_HASH] = {0}, want[MT_HASH], k[MT_HASH], kc[32];
    CHECK(mt_open(&r, p, message_n, MT_STRUCT) && mt_next(&r) && r.len == MT_POINT);
    memcpy(Y, r.data, MT_POINT);
    CHECK(mt_next(&r) && r.len == MT_HASH);
    memcpy(proof, r.data, MT_HASH);
    CHECK(mt_p256_mul(w0, mt_spake_n, t) && mt_p256_add(Y, t, true, t) && mt_p256_mul(x, t, Z)
          && mt_p256_mul(w1, t, V));
    (void)mbedtls_sha256_starts(&h, 0);
    hash_part(&h, hash, 32);
    hash_part(&h, "", 0);
    hash_part(&h, "", 0);
    hash_part(&h, mt_spake_m, MT_POINT);
    hash_part(&h, mt_spake_n, MT_POINT);
    hash_part(&h, X, MT_POINT);
    hash_part(&h, Y, MT_POINT);
    hash_part(&h, Z, MT_POINT);
    hash_part(&h, V, MT_POINT);
    hash_part(&h, w0, MT_PRIV);
    (void)mbedtls_sha256_finish(&h, k);
    mt_hkdf(k, 16, NULL, 0, "ConfirmationKeys", kc, 32);
    mt_hmac(kc + 16, 16, X, MT_POINT, want);
    bool right = memcmp(want, proof, MT_HASH) == 0;
    mt_hmac(kc, 16, Y, MT_POINT, proof);
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, proof, MT_HASH);
    mt_put_end(&w);
    p = say(false, false, 0, MT_OP_PAKE3, m, w.n, &op);
    CHECK(acted || (p != NULL && op == MT_OP_STATUS));
    thanks(false);
    if (p == NULL || get_le(p, 2) != 0u) {
        CHECK(acted || !right);
        return false;
    }
    CHECK(right);
    uint8_t keys[48];
    mt_hkdf(k + 16, 16, NULL, 0, "SessionKeys", keys, 48);
    memcpy(app.to, keys, 16);
    memcpy(app.from, keys + 16, 16);
    memcpy(app.challenge, keys + 32, 16);
    app.ctr = 5000;
    return true;
}

/* A command, with its fields already written. The answer's command and fields,
 * or the status with command MT_ANY. */
struct answer {
    uint32_t         command;
    unsigned         status;
    struct mt_reader fields;
};
static bool          follows; /* it comes after a word that it will */
static unsigned      cluster_status;
static struct answer command_at(
    uint16_t endpoint, uint32_t cluster, uint32_t id, const uint8_t *fields, size_t fields_n) {
    uint8_t          m[1100];
    struct mt_writer w;
    struct answer    a = {.command = 0xFFFF, .status = 0xFFFF};
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_bool(&w, 1, follows);
    mt_put_start(&w, 2, MT_ARRAY);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 0, MT_LIST);
    mt_put_uint(&w, 0, endpoint);
    mt_put_uint(&w, 1, cluster);
    mt_put_uint(&w, 2, id);
    mt_put_end(&w);
    mt_put_start(&w, 1, MT_STRUCT);
    mt_put_raw(&w, fields, fields_n);
    mt_put_end(&w);
    mt_put_end(&w);
    mt_put_end(&w);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    size_t         op;
    const uint8_t *p = say(true, !follows, 1, 8, m, w.n, &op);
    if (p == NULL) {
        return a;
    }
    struct mt_reader r, list, one, in, x;
    if (op == 1u && mt_open(&r, p, message_n, MT_STRUCT) && mt_next(&r)) {
        a.status = 0x1000u + (unsigned)r.value;
    }
    if (op == 9u && mt_open(&r, p, message_n, MT_STRUCT)) {
        while (mt_next(&r)) {
            if (r.tag == 1 && mt_enter(&r, &list) && mt_next(&list) && mt_enter(&list, &one)
                && mt_next(&one)) {
                bool is_command = one.tag == 0;
                CHECK(mt_enter(&one, &in));
                while (mt_next(&in)) {
                    if (in.tag == 0 && is_command && mt_enter(&in, &x)) {
                        while (mt_next(&x)) {
                            a.command = x.tag == 2 ? (uint32_t)x.value : a.command;
                        }
                    } else if (in.tag == 1 && is_command) {
                        a.status = 0;
                        CHECK(mt_enter(&in, &a.fields));
                    } else if (in.tag == 1 && mt_enter(&in, &x) && mt_next(&x)) {
                        a.status       = (unsigned)x.value;
                        cluster_status = mt_next(&x) ? (unsigned)x.value : 0u;
                    }
                }
            }
        }
        CHECK(!r.bad);
    }
    thanks(true);
    return a;
}

static struct answer
command(uint32_t cluster, uint32_t id, const uint8_t *fields, size_t fields_n) {
    return command_at(0, cluster, id, fields, fields_n);
}

/* The first field of the answer, the way most commands say how it went. */
static int result(struct answer a) {
    return a.status == 0u && mt_next(&a.fields) ? (int)a.fields.value : -1;
}

static int arm(unsigned seconds) {
    uint8_t          m[20];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, seconds);
    mt_put_uint(&w, 1, 3);
    return result(command(0x30, 0, m, w.n));
}

/* A certificate for `pub`, signed by the app's root. */
static size_t certificate(uint8_t      *out,
                          const uint8_t pub[MT_POINT],
                          bool          root,
                          uint64_t      node,
                          uint64_t      fabric,
                          uint64_t      root_id) {
    struct mt_writer w;
    uint8_t          own[MT_HASH], by[MT_HASH], sig[MT_SIG] = {0};
    mt_sha256(pub, MT_POINT, own);
    mt_sha256(app.root_pub, MT_POINT, by);
    mt_writer_init(&w, out, MT_CERT_MAX);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, "\x05", 1);
    mt_put_uint(&w, 2, 1);
    mt_put_start(&w, 3, MT_LIST);
    mt_put_uint(&w, 20, root_id);
    mt_put_end(&w);
    mt_put_uint(&w, 4, 0x30DF32A1);
    mt_put_uint(&w, 5, 0);
    mt_put_start(&w, 6, MT_LIST);
    if (root) {
        mt_put_uint(&w, 20, root_id);
    } else {
        mt_put_uint(&w, 17, node);
        mt_put_uint(&w, 21, fabric);
    }
    mt_put_end(&w);
    mt_put_uint(&w, 7, 1);
    mt_put_uint(&w, 8, 1);
    mt_put_bytes(&w, 9, pub, MT_POINT);
    mt_put_start(&w, 10, MT_LIST);
    mt_put_start(&w, 1, MT_STRUCT);
    mt_put_bool(&w, 1, root);
    mt_put_end(&w);
    mt_put_uint(&w, 2, root ? 0x60 : 1);
    if (!root) {
        mt_put_start(&w, 3, MT_ARRAY);
        mt_put_uint(&w, MT_ANON, 2);
        mt_put_uint(&w, MT_ANON, 1);
        mt_put_end(&w);
    }
    mt_put_bytes(&w, 4, own, 20);
    mt_put_bytes(&w, 5, by, 20);
    mt_put_end(&w);
    size_t at = w.n + 3u;
    mt_put_bytes(&w, 11, sig, MT_SIG);
    mt_put_end(&w);
    CHECK(!w.full);
    struct mt_cert c;
    CHECK(mt_cert_read(&c, out, w.n, root ? MT_CERT_ROOT : MT_CERT_NODE));
    CHECK(mt_p256_sign(app.root, c.hash, out + at));
    return w.n;
}

#define FABRIC 0x1234u
#define OURS   0x00000000000A0001u
#define THEIRS 0x0000000000BB0002u

static uint8_t csr_pub[MT_POINT];
static bool    attest_and_request(void) {
    uint8_t          m[40], nonce[32], hash[MT_HASH], dac[MT_POINT];
    struct mt_writer w;
    struct mt_reader e;
    struct answer    a;
    mt_writer_init(&w, m, sizeof m);
    matter_port_random(nonce, 32);
    mt_put_bytes(&w, 0, nonce, 32);
    CHECK(mt_p256_mul_base(mt_dac_key, dac));
    for (unsigned id = 0; id <= 4u; id += 4u) {
        a = command(0x3E, id, m, w.n);
        CHECK(acted || a.command == id + 1u);
        if (a.status != 0u || !mt_next(&a.fields)) {
            return false;
        }
        const uint8_t         *p = a.fields.data;
        size_t                 n = a.fields.len;
        mbedtls_sha256_context h;
        mbedtls_sha256_init(&h);
        (void)mbedtls_sha256_starts(&h, 0);
        (void)mbedtls_sha256_update(&h, p, n);
        (void)mbedtls_sha256_update(&h, app.challenge, 16);
        (void)mbedtls_sha256_finish(&h, hash);
        CHECK(mt_next(&a.fields) && a.fields.len == MT_SIG);
        CHECK(mt_p256_verify(dac, hash, a.fields.data));
        CHECK(mt_open(&e, p, n, MT_STRUCT) && mt_next(&e));
        if (id == 4u) {
            /* The key is the one string of 65 bytes in it. */
            CHECK(e.len > 120u);
            memcpy(csr_pub, e.data + 3 + 47, MT_POINT);
            CHECK_EQ(csr_pub[0], 4);
            CHECK_EQ(e.data[1], 0x81);
            CHECK_EQ(e.data[2], e.len - 3u);
        }
        CHECK(mt_next(&e) && mt_equal(e.data, nonce, 32));
    }
    return true;
}

static uint8_t       big[1000];
static struct answer certificates_give(bool right) {
    struct mt_writer w;
    mt_writer_init(&w, big, sizeof big);
    mt_put_bytes(&w, 0, app.rcac, app.rcac_n);
    struct answer a = command(0x3E, 11, big, w.n);
    if (a.status != 0u) {
        return a;
    }
    uint8_t noc[MT_CERT_MAX];
    size_t  n = certificate(noc, right ? csr_pub : app.pub, false, THEIRS, FABRIC, 0);
    mt_writer_init(&w, big, sizeof big);
    mt_put_bytes(&w, 0, noc, n);
    mt_put_bytes(&w, 2, app.ipk, MT_KEY);
    mt_put_uint(&w, 3, OURS);
    mt_put_uint(&w, 4, 0xFFF1);
    return command(0x3E, 6, big, w.n);
}

static void new_app(void) {
    memset(&app, 0, sizeof app);
    app.plain_ctr = 100;
    app.exch      = (uint16_t)dice(60000);
    CHECK(mt_p256_key(app.root, app.root_pub) && mt_p256_key(app.key, app.pub));
    matter_port_random(app.ipk, MT_KEY);
    app.rcac_n = certificate(app.rcac, app.root_pub, true, 0, 0, 0);
    app.noc_n  = certificate(app.noc, app.pub, false, OURS, FABRIC, 0);
}

/* The app's side of Sigma. */
static bool connect(bool right) {
    uint8_t                m[1000], random[32], hash[MT_HASH], x[MT_PRIV], X[MT_POINT], Y[MT_POINT];
    uint8_t                S[MT_POINT], ipk[MT_KEY], compressed[8], be[8], salt[200], key[MT_KEY];
    struct mt_writer       w;
    struct mt_reader       r;
    size_t                 op, enc = 0, enc_n = 0;
    mbedtls_sha256_context h, h2;
    for (unsigned i = 0; i < 8u; i++) {
        be[i] = (uint8_t)((uint64_t)FABRIC >> (56u - 8u * i));
    }
    mt_hkdf(app.root_pub + 1, 64, be, 8, "CompressedFabric", compressed, 8);
    mt_hkdf(app.ipk, 16, compressed, 8, "GroupKey v1.0", ipk, 16);
    matter_port_random(random, 32);
    memcpy(m, random, 32);
    memcpy(m + 32, app.root_pub, MT_POINT);
    put_le(m + 97, FABRIC, 8);
    put_le(m + 105, right ? THEIRS : THEIRS + 1u, 8);
    mt_hmac(ipk, 16, m, 113, hash);
    CHECK(mt_p256_key(x, X));
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, random, 32);
    mt_put_uint(&w, 2, 78);
    mt_put_bytes(&w, 3, hash, 32);
    mt_put_bytes(&w, 4, X, MT_POINT);
    mt_put_end(&w);
    mbedtls_sha256_init(&h);
    (void)mbedtls_sha256_starts(&h, 0);
    (void)mbedtls_sha256_update(&h, m, w.n);
    const uint8_t *p = say(false, true, 0, MT_OP_SIGMA1, m, w.n, &op);
    if (p == NULL || op != MT_OP_SIGMA2) {
        thanks(false);
        return false;
    }
    CHECK(mt_open(&r, p, message_n, MT_STRUCT));
    memcpy(salt, ipk, 16);
    unsigned retries = 0;
    while (mt_next(&r)) {
        if (r.tag == 1) {
            memcpy(salt + 16, r.data, 32);
        } else if (r.tag == 2) {
            app.peer_session = (uint16_t)r.value;
        } else if (r.tag == 3) {
            memcpy(Y, r.data, MT_POINT);
        } else if (r.tag == 4) {
            enc   = (size_t)(r.data - p);
            enc_n = r.len;
        }
        is_retry(&r, &retries);
    }
    CHECK_EQ(retries, 6); /* idle and active */
    CHECK(mt_p256_mul(x, Y, S));
    memcpy(salt + 48, Y, MT_POINT);
    mbedtls_sha256_init(&h2);
    mbedtls_sha256_clone(&h2, &h);
    (void)mbedtls_sha256_finish(&h2, salt + 113);
    mt_hkdf(S + 1, 32, salt, 145, "Sigma2", key, 16);
    (void)mbedtls_sha256_update(&h, p, message_n);
    CHECK(mt_unseal(key,
                    (const uint8_t *)"NCASE_Sigma2N",
                    NULL,
                    0,
                    sent.p + (p - sent.p) + enc,
                    enc_n - MT_TAG));
    CHECK(mt_open(&r, p + enc, enc_n - MT_TAG, MT_STRUCT) && mt_next(&r));
    struct mt_cert c;
    CHECK(mt_cert_read(&c, r.data, r.len, MT_CERT_NODE) && c.node == THEIRS);
    CHECK(mt_p256_verify(app.root_pub, c.hash, c.sig));
    CHECK_MEM(c.pub, csr_pub, MT_POINT);
    /* What the bridge signed: its certificate and both keys. */
    struct mt_writer s;
    mt_writer_init(&s, big, sizeof big);
    mt_put_start(&s, MT_ANON, MT_STRUCT);
    mt_put_bytes(&s, 1, r.data, r.len);
    mt_put_bytes(&s, 3, Y, MT_POINT);
    mt_put_bytes(&s, 4, X, MT_POINT);
    mt_put_end(&s);
    mt_sha256(big, s.n, hash);
    CHECK(mt_next(&r) && r.tag == 3 && mt_p256_verify(csr_pub, hash, r.data));
    /* The same from the app. */
    mt_writer_init(&s, big, sizeof big);
    mt_put_start(&s, MT_ANON, MT_STRUCT);
    mt_put_bytes(&s, 1, app.noc, app.noc_n);
    mt_put_bytes(&s, 3, X, MT_POINT);
    mt_put_bytes(&s, 4, Y, MT_POINT);
    mt_put_end(&s);
    mt_sha256(big, s.n, hash);
    uint8_t sig[MT_SIG];
    CHECK(mt_p256_sign(app.key, hash, sig));
    mt_writer_init(&s, big, sizeof big);
    mt_put_start(&s, MT_ANON, MT_STRUCT);
    mt_put_bytes(&s, 1, app.noc, app.noc_n);
    mt_put_bytes(&s, 3, sig, MT_SIG);
    mt_put_end(&s);
    mbedtls_sha256_clone(&h2, &h);
    (void)mbedtls_sha256_finish(&h2, salt + 16);
    mt_hkdf(S + 1, 32, salt, 48, "Sigma3", key, 16);
    CHECK(mt_seal(key, (const uint8_t *)"NCASE_Sigma3N", NULL, 0, big, s.n));
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, big, s.n + MT_TAG);
    mt_put_end(&w);
    (void)mbedtls_sha256_update(&h, m, w.n);
    (void)mbedtls_sha256_finish(&h, salt + 16);
    p       = say(false, false, 0, MT_OP_SIGMA3, m, w.n, &op);
    bool ok = p != NULL && op == MT_OP_STATUS && get_le(p, 2) == 0u;
    CHECK(ok || acted);
    thanks(false);
    if (!ok) {
        return false;
    }
    uint8_t keys[48];
    mt_hkdf(S + 1, 32, salt, 48, "SessionKeys", keys, 48);
    memcpy(app.to, keys, 16);
    memcpy(app.from, keys + 16, 16);
    memcpy(app.challenge, keys + 32, 16);
    app.node = OURS;
    app.peer = THEIRS;
    app.ctr  = 9000;
    return p != NULL;
}

/* What the bridge said, the newest of each attribute. */
static struct fact {
    uint16_t         endpoint;
    uint32_t         cluster, attribute;
    enum mt_tlv_type type;
    uint64_t         value; /* or a list's last item */
    unsigned         items; /* of a list */
    uint64_t         set;   /* of a list of numbers, a bit for each up to 63 */
    char             text[70];
} facts[5000];
static unsigned facts_n;
static unsigned refused, chunks;
static uint64_t last_value;

static struct fact *fact(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    for (unsigned i = 0; i < facts_n; i++) {
        if (facts[i].endpoint == endpoint && facts[i].cluster == cluster
            && facts[i].attribute == attribute) {
            return &facts[i];
        }
    }
    return NULL;
}

/* A path: one item of a list, if it ends with a null. */
static bool path_of(const struct mt_reader *at, struct fact *f) {
    struct mt_reader r;
    bool             item = false;
    CHECK(mt_enter(at, &r));
    while (mt_next(&r)) {
        f->endpoint  = r.tag == 2 ? (uint16_t)r.value : f->endpoint;
        f->cluster   = r.tag == 3 ? (uint32_t)r.value : f->cluster;
        f->attribute = r.tag == 4 ? (uint32_t)r.value : f->attribute;
        item |= r.tag == 5 && r.type == MT_NULL;
    }
    return item;
}

static void item_add(struct fact *f, const struct mt_reader *v) {
    f->items++;
    f->value = v->value;
    f->set |= v->type == MT_UINT && v->value < 64u ? (uint64_t)1 << v->value : 0u;
}

static void (*events_in)(const struct mt_reader *list); /* for test_matter_event.c */

/* Takes one message in: how many attributes, and what else it says. */
static unsigned collect(const uint8_t *p, size_t n, bool *more, uint32_t *id, bool *quiet) {
    struct mt_reader r, list, one, in, x;
    unsigned         count = 0;
    *more = *quiet = false;
    CHECK(mt_open(&r, p, n, MT_STRUCT));
    while (mt_next(&r)) {
        if (r.tag == 0) {
            *id = (uint32_t)r.value;
        } else if (r.tag == 1 && mt_enter(&r, &list)) {
            while (mt_next(&list)) {
                CHECK(mt_enter(&list, &one) && mt_next(&one) && mt_enter(&one, &in));
                count += one.tag == 1;
                refused += one.tag == 0;
                struct fact now_is = {0}, *f = NULL;
                bool        item = false;
                while (one.tag == 1 && mt_next(&in)) {
                    if (in.tag == 1) {
                        item = path_of(&in, &now_is);
                        f    = fact(now_is.endpoint, now_is.cluster, now_is.attribute);
                        if (f == NULL) {
                            CHECK(facts_n < sizeof facts / sizeof facts[0]);
                            f  = &facts[facts_n++];
                            *f = now_is;
                        }
                    } else if (in.tag == 2 && f != NULL) {
                        last_value = in.value;
                        if (item) {
                            item_add(f, &in);
                            continue;
                        }
                        *f       = now_is;
                        f->type  = in.type;
                        f->value = in.value;
                        if ((in.type == MT_STRING || in.type == MT_BYTES)
                            && in.len < sizeof f->text) {
                            memcpy(f->text, in.data, in.len);
                        } else if (in.type == MT_ARRAY && mt_enter(&in, &x)) {
                            while (mt_next(&x)) {
                                item_add(f, &x);
                            }
                        }
                    }
                }
            }
            CHECK(!list.bad);
        } else if (r.tag == 2 && events_in != NULL) {
            events_in(&r);
        } else if (r.tag == 3) {
            *more = r.value != 0u;
        } else if (r.tag == 4) {
            *quiet = r.value != 0u;
        }
    }
    CHECK(!r.bad);
    return count;
}

static void
put_path(struct mt_writer *w, int tag, uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    mt_put_start(w, tag, MT_LIST);
    if (endpoint != MT_ANY_EP) {
        mt_put_uint(w, 2, endpoint);
    }
    if (cluster != MT_ANY) {
        mt_put_uint(w, 3, cluster);
    }
    if (attribute != MT_ANY) {
        mt_put_uint(w, 4, attribute);
    }
    mt_put_end(w);
}

static const uint8_t all_right[] = {0x15, 0x24, 0x00, 0x00, 0x24, 0xff, 0x0c, 0x18};

/* Reads, and counts the attributes and what was refused. */
static const uint8_t *
read_begin(uint16_t endpoint, uint32_t cluster, uint32_t attribute, size_t *op) {
    uint8_t          m[80];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 0, MT_ARRAY);
    put_path(&w, MT_ANON, endpoint, cluster, attribute);
    mt_put_end(&w);
    mt_put_bool(&w, 3, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    return say(true, true, 1, 2, m, w.n, op);
}
static unsigned read_all(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    unsigned       n = 0;
    uint32_t       id;
    size_t         op;
    const uint8_t *p = read_begin(endpoint, cluster, attribute, &op);
    refused = chunks = 0;
    for (;;) {
        bool more, quiet;
        if (p == NULL || op != 5u) {
            return 0;
        }
        chunks++;
        n += collect(p, message_n, &more, &id, &quiet);
        CHECK(quiet == !more);
        if (!more) {
            break;
        }
        p = say(true, false, 1, 1, all_right, sizeof all_right, &op);
    }
    thanks(true);
    return n;
}

/* Asks to be told, at least every `most` seconds. The subscription's number, or
 * 0 with the status in last_value. */
static unsigned first_count; /* attributes in its first report */
static uint32_t subscribe_to(bool     keep,
                             uint16_t least,
                             uint16_t most,
                             unsigned paths,
                             uint16_t endpoint,
                             uint32_t cluster,
                             uint32_t attribute) {
    uint8_t          m[200];
    struct mt_writer w;
    struct mt_reader r;
    uint32_t         id   = 0;
    bool             more = true, quiet;
    size_t           op;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, keep);
    mt_put_uint(&w, 1, least);
    mt_put_uint(&w, 2, most);
    mt_put_start(&w, 3, MT_ARRAY);
    for (unsigned i = 0; i < paths; i++) {
        put_path(&w, MT_ANON, endpoint, cluster, attribute);
    }
    mt_put_end(&w);
    mt_put_bool(&w, 7, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    const uint8_t *p = say(true, true, 1, 3, m, w.n, &op);
    refused = chunks = first_count = 0;
    while (p != NULL && op == 5u) {
        chunks++;
        first_count += collect(p, message_n, &more, &id, &quiet);
        CHECK(!quiet);
        p = say(true, false, 1, 1, all_right, sizeof all_right, &op);
    }
    if (p == NULL || !mt_open(&r, p, message_n, MT_STRUCT) || !mt_next(&r)) {
        return 0;
    }
    last_value = r.value;
    if (op == 4u) {
        CHECK(!more && r.value == id && mt_next(&r) && r.tag == 2 && r.value == most);
    } else {
        id = 0;
    }
    thanks(true);
    return id;
}
static uint32_t subscribe(uint16_t most) {
    return subscribe_to(false, 0, most, 1, MT_ANY_EP, MT_ANY, MT_ANY);
}

/* The app's message in a conversation that the bridge began. */
static void answer_news(uint8_t op, const uint8_t *p, size_t n) {
    uint8_t m[100], no[13] = {0};
    size_t  head = 8u + ((names & 4u) != 0u ? 8u : 0u) + ((names & 1u) != 0u ? 8u : 0u);
    memset(m, 0x5A, head);
    m[0] = names;
    put_le(m + 1, app.peer_session, 2);
    m[3] = 0;
    put_le(m + 4, app.ctr, 4);
    uint8_t *b = m + head;
    b[0]       = op == MT_OP_ACK ? 2 : 6;
    b[1]       = op;
    put_le(b + 2, news.exch, 2);
    put_le(b + 4, op == MT_OP_ACK ? 0 : 1, 2);
    put_le(b + 6, news.ctr, 4);
    memcpy(b + 10, p, n);
    put_le(no + 1, app.ctr++, 4);
    put_le(no + 5, app.node, 8);
    CHECK(mt_seal(app.to, no, m, head, b, 10u + n));
    news.n = 0;
    if (answer_late) {
        answer_late     = false;
        uint8_t mine[2] = {m[1], m[2]};
        keep_busy();
        m[1] ^= 0x55;
        CHECK(!matter_receive(&us, m, head + 10u + n + MT_TAG)); /* of no connection */
        memcpy(m + 1, mine, 2);
        CHECK(matter_receive(&us, m, head + 10u + n + MT_TAG));
        /* There are two places. An acknowledgement alone counts at once and needs none. */
        CHECK(matter_receive(&us, m, head + 10u + n + MT_TAG));
        CHECK_EQ(matter_receive(&us, m, head + 10u + n + MT_TAG), op == MT_OP_ACK);
        CHECK(op != MT_OP_ACK || !mt_exch_ours_is_open());
    } else {
        (void)matter_receive(&us, m, head + 10u + n + MT_TAG);
    }
    settle();
}

/* Waits so long for the bridge to report, and forgets what it said before. The
 * attributes in the report, or -1 if there was none. */
static bool     was_quiet;
static uint32_t news_id;
static int      hear(uint32_t ms) {
    int  n = 0;
    bool more;
    settle();
    for (uint32_t t = 0; news.n == 0u && t < ms; t += 100u) {
        now += 100u;
        settle();
    }
    facts_n = 0;
    refused = chunks = 0;
    if (news.n == 0u) {
        return -1;
    }
    do {
        CHECK_EQ(news.op, 5);
        n += (int)collect(news.p, news.n, &more, &news_id, &was_quiet);
        chunks++;
        CHECK_EQ(refused, 0);
        if (was_quiet) {
            answer_news(MT_OP_ACK, all_right, 0);
        } else {
            answer_news(1, all_right, sizeof all_right);
        }
        CHECK(!more || news.n != 0u);
    } while (more && news.n != 0u);
    return n;
}

/* Writes one value; the status. */
static unsigned
write_raw(uint16_t endpoint, uint32_t cluster, uint32_t attribute, const struct mt_writer *v) {
    uint8_t          m[200];
    struct mt_writer w;
    struct mt_reader r, list, one, st;
    size_t           op;
    unsigned         s = 0xFFFF;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_bool(&w, 1, false);
    mt_put_start(&w, 2, MT_ARRAY);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    put_path(&w, 1, endpoint, cluster, attribute);
    mt_put_raw(&w, v->p, v->n);
    mt_put_end(&w);
    mt_put_end(&w);
    mt_put_bool(&w, 3, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    const uint8_t *p = say(true, true, 1, 6, m, w.n, &op);
    if (p == NULL || !mt_open(&r, p, message_n, MT_STRUCT) || !mt_next(&r)) {
        return s;
    }
    if (op == 1u) {
        s = 0x1000u + (unsigned)r.value;
    } else if (op == 7u && mt_enter(&r, &list)) {
        while (mt_next(&list)) {
            CHECK(mt_enter(&list, &one) && mt_next(&one) && one.tag == 0 && mt_next(&one)
                  && mt_enter(&one, &st) && mt_next(&st));
            s = (unsigned)st.value;
        }
        CHECK(!list.bad && mt_next(&r) && r.tag == 255);
    }
    thanks(true);
    return s;
}
static uint8_t  value[80];
static unsigned write_int(uint16_t endpoint, uint32_t cluster, uint32_t attribute, int32_t v) {
    struct mt_writer w;
    mt_writer_init(&w, value, sizeof value);
    mt_put_int(&w, 2, v);
    return write_raw(endpoint, cluster, attribute, &w);
}
static unsigned write_uint(uint16_t endpoint, uint32_t cluster, uint32_t attribute, uint32_t v) {
    struct mt_writer w;
    mt_writer_init(&w, value, sizeof value);
    mt_put_uint(&w, 2, v);
    return write_raw(endpoint, cluster, attribute, &w);
}
static unsigned write_name(uint16_t endpoint, const char *v) {
    struct mt_writer w;
    mt_writer_init(&w, value, sizeof value);
    mt_put_string(&w, 2, v);
    return write_raw(endpoint, 0x39, 5, &w);
}

static void window_open(void) {
    CHECK(matter_window_open(now, 900, code_text, qr_text));
    settle();
    CHECK(matter_window_is_open());
}

static void pair_and_connect(void) {
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK_EQ(matter_apps_count(), 1);
    CHECK(connect(true));
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    CHECK(!matter_window_is_open());
}

static void remove_app(void) {
    uint8_t          m[8];
    struct mt_writer w;
    CHECK_EQ(read_all(0, 0x3E, 5), 1);
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, last_value);
    CHECK_EQ(result(command(0x3E, 10, m, w.n)), 0);
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 0);
    for (unsigned i = 0; i < MT_APPS; i++) {
        CHECK_EQ(records[i][0].n + records[i][1].n + records[i][2].n, 0);
    }
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        CHECK_EQ(mt_sessions[i].state, MT_FREE);
    }
}

/* --- The tests --------------------------------------------------------------- */
static void test_known(void) {
    uint8_t w0[MT_PRIV], w1[MT_PRIV], l[MT_POINT];
    CHECK(mt_spake_secrets(20202021, (const uint8_t *)"SPAKE2P Key Salt", 16, 1000, w0, w1));
    CHECK(mt_p256_mul_base(w1, l));
    CHECK_EQ(sizeof v_verifier, MT_PRIV + MT_POINT);
    CHECK_MEM(w0, v_verifier, MT_PRIV);
    CHECK_MEM(l, v_verifier + MT_PRIV, MT_POINT);

    struct mt_cert root, icac, node, other;
    CHECK(mt_cert_read(&root, v_root, sizeof v_root, MT_CERT_ROOT));
    CHECK(mt_cert_read(&icac, v_icac, sizeof v_icac, MT_CERT_ICAC));
    CHECK(mt_cert_read(&node, v_node, sizeof v_node, MT_CERT_NODE));
    CHECK(mt_cert_read(&other, v_root2, sizeof v_root2, MT_CERT_ROOT));
    CHECK(mt_cert_is_by(&root, &root) && mt_cert_is_by(&icac, &root)
          && mt_cert_is_by(&node, &icac));
    CHECK(!mt_cert_is_by(&node, &root) && !mt_cert_is_by(&icac, &other));
    CHECK(mt_p256_verify(root.pub, root.hash, root.sig));
    CHECK(mt_p256_verify(root.pub, icac.hash, icac.sig));
    CHECK(mt_p256_verify(icac.pub, node.hash, node.sig));
    CHECK(!mt_p256_verify(other.pub, icac.hash, icac.sig));
    CHECK(!mt_cert_read(&node, v_node, sizeof v_node, MT_CERT_ICAC));
    CHECK(!mt_cert_read(&root, v_root, sizeof v_root, MT_CERT_NODE));
    CHECK(!mt_cert_read(&icac, v_icac, sizeof v_icac, MT_CERT_ROOT));
}

/* No change of a certificate may be read past its end or take the signature
 * along. */
static void test_certificates_broken(void) {
    uint8_t        c[sizeof v_node];
    struct mt_cert t, whole;
    CHECK(mt_cert_read(&whole, v_node, sizeof v_node, MT_CERT_NODE));
    for (size_t n = 0; n < sizeof v_node; n++) {
        uint8_t *cut = malloc(n + 1u);
        memcpy(cut, v_node, n);
        CHECK(!mt_cert_read(&t, cut, n, MT_CERT_NODE));
        free(cut);
    }
    for (unsigned i = 0; i < 20000u; i++) {
        memcpy(c, v_node, sizeof c);
        size_t at = dice(sizeof c - 67u); /* not in the signature itself */
        c[at] ^= (uint8_t)(1u + dice(255));
        if (mt_cert_read(&t, c, sizeof c, MT_CERT_NODE)) {
            CHECK(memcmp(t.hash, whole.hash, MT_HASH) != 0 || at < 3u);
        }
    }
}

static void test_pairing(void) {
    settle(); /* it reads its records first */
    window_open();
    CHECK_EQ(strlen(code_text), 11);
    CHECK(memcmp(qr_text, "MT:", 3) == 0);
    pair_and_connect();
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 80u);
    CHECK(chunks > 1u);
    CHECK_EQ(read_all(0, 0x28, 2), 1);
    CHECK_EQ(last_value, 0xFFF1);
    CHECK_EQ(read_all(0, 0x28, 0x99), 0);
    CHECK_EQ(refused, 1);
    CHECK_EQ(read_all(7, 0x28, 2), 0);
    CHECK_EQ(refused, 1);
    CHECK_EQ(command(0x28, 0, NULL, 0).status, MT_S_NO_COMMAND);
    CHECK_EQ(command(0x999, 0, NULL, 0).status, MT_S_NO_CLUSTER);
    /* The same message again is acknowledged and does nothing. */
    unsigned before = sent_count;
    (void)matter_receive(&us, message, 60);
    settle();
    CHECK_EQ(sent_count, before);
    /* Another connection, and one to a node that the bridge is not. */
    CHECK(connect(true));
    CHECK_EQ(read_all(0, 0x28, 2), 1);
    CHECK(!connect(false));
}

/* An app that has only the setup code's connection cannot finish, one that
 * may do nothing sees nothing. */
static void test_rules(void) {
    CHECK(connect(true));
    struct mt_rule was       = mt_rules[0][0];
    unsigned       all       = read_all(0, 0x3E, MT_ANY);
    mt_rules[0][0].privilege = MT_VIEW;
    unsigned some            = read_all(0, 0x3E, MT_ANY);
    CHECK(some != 0u && some < all);
    CHECK_EQ(arm(60), -1);
    mt_rules[0][0].subjects[0] = OURS + 1u;
    CHECK_EQ(read_all(MT_ANY_EP, MT_ANY, MT_ANY), 0);
    CHECK_EQ(read_all(0, 0x28, 2), 0);
    CHECK_EQ(refused, 1);
    mt_rules[0][0] = was;
    CHECK_EQ(arm(0), 0);
}

static void test_wrong_codes(void) {
    window_open();
    new_app();
    for (unsigned i = 0; i < 20u; i++) {
        CHECK(matter_window_is_open());
        CHECK(!pase(code_of(code_text) ^ 1u));
    }
    CHECK(!matter_window_is_open());
}

/* The app goes away in the middle: nothing of it stays. */
static void test_unfinished(void) {
    window_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK_EQ(matter_apps_count(), 1);
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 2); /* not on this connection */
    now += 61000;
    settle();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK_EQ(records[0][0].n + records[0][1].n + records[0][2].n, 0);
    /* A certificate for another key is refused, and the next app can pair. */
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(false)), 1);
    now += 61000;
    settle();
    /* So is a root whose signature is wrong. */
    new_app();
    app.rcac[app.rcac_n - 3u] ^= 1u;
    CHECK(pase(code_of(code_text)));
    CHECK(attest_and_request());
    CHECK_EQ(certificates_give(true).status, MT_S_INVALID_COMMAND);
    now += 61000;
    settle();
    /* And storage that fails. */
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK(attest_and_request());
    broken = true;
    CHECK_EQ(certificates_give(true).status, MT_S_FAILURE);
    broken = false;
    now += 61000;
    settle();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK(matter_window_is_open());
}

/* Nonsense, from anyone and from an app that is connected. */
static void test_nonsense(void) {
    uint8_t m[MATTER_MTU];
    for (unsigned i = 0; i < 20000u; i++) {
        size_t n = 1u + dice(200);
        matter_port_random(m, n);
        m[0] = (uint8_t)(m[0] & 7u);
        m[3] = 0;
        if (dice(4) != 0u) {
            m[1] = m[2] = 0;
        }
        (void)matter_receive(&us, m, n);
        settle();
        matter_mdns_receive(&us, m, n);
        now += 50;
        settle();
    }
    now += 100000;
    settle();
    CHECK(connect(true));
    static const uint8_t read[] = {0x15, 0x36, 0x00, 0x17, 0x24, 0x02, 0x00, 0x24, 0x03, 0x28, 0x24,
                                   0x04, 0x02, 0x18, 0x18, 0x28, 0x03, 0x24, 0xff, 0x0c, 0x18};
    static const uint8_t arm_it[] = {0x15, 0x28, 0x00, 0x28, 0x01, 0x36, 0x02, 0x15, 0x37,
                                     0x00, 0x24, 0x00, 0x00, 0x24, 0x01, 0x30, 0x24, 0x02,
                                     0x00, 0x18, 0x35, 0x01, 0x24, 0x00, 0x00, 0x24, 0x01,
                                     0x01, 0x18, 0x18, 0x18, 0x24, 0xff, 0x0c, 0x18};
    for (unsigned i = 0; i < 6000u; i++) {
        bool   is_read = dice(2) != 0u;
        size_t n       = is_read ? sizeof read : sizeof arm_it, op;
        memcpy(m, is_read ? read : arm_it, n);
        for (unsigned k = 1u + dice(3); k > 0u; k--) {
            m[dice((uint32_t)n)] = (uint8_t)dice(256);
        }
        n -= dice(4) == 0u ? dice((uint32_t)n) : 0u;
        if (say(true, true, 1, is_read ? 2 : 8, m, n, &op) != NULL) {
            thanks(true);
        }
        if (matter_apps_count() == 0u) {
            break; /* it removed itself, which it may */
        }
    }
    CHECK_EQ(matter_apps_count(), 1);
    /* What was begun and left alone is forgotten, so that there is room. */
    now += 31000;
    settle();
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        CHECK(!mt_exchanges[i].used);
    }
    CHECK_EQ(read_all(0, 0x28, 2), 1);
    (void)arm(0);
    settle();
}

static void test_lossy(void) {
    window_open();
    busy = 300; /* and storage that takes its time */
    lose = 5;
    pair_and_connect();
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 80u);
    lose = 0;
    remove_app();
    busy = 0;
}

/* --- The zones ------------------------------------------------------------- */
#define THERMOSTAT 0x201u
#define ABOUT      0x39u
#define TARGET     0x12u
#define MODE       0x1Cu
#define PRESET     0x4Eu
#define ACTIVE     0x4Fu
#define WEEK       0x51u

static const struct bridge_zone *zone(uint8_t n) {
    static const struct bridge_zone none;
    const struct bridge_zone       *z = bridge_zone_get(n);
    CHECK(z != NULL);
    return z != NULL ? z : &none;
}

/* An endpoint's value in the last report. */
static long is_now(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    const struct fact *f = fact(endpoint, cluster, attribute);
    return f == NULL ? -9999 : f->type == MT_NULL ? -1 : (long)(int64_t)f->value;
}
static uint64_t parts(uint16_t endpoint) {
    const struct fact *f = fact(endpoint, 0x1D, 3);
    return f != NULL ? f->set : 0u;
}

static void test_zones(void) {
    CHECK(home_do("zone 1 Lounge") && home_do("temp 1 1950") && home_do("humidity 1 4510")
          && home_do("plan 1 1800"));
    CHECK(home_do("zone 2 Kitchen"));
    settle();
    CHECK(connect(true));
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 150u);
    CHECK_EQ(parts(0), 1u << 1 | 1u << 2 | 1u << 3);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3);
    CHECK_EQ(fact(2, 0x1D, 0)->items, 3);
    CHECK_EQ(fact(2, 0x1D, 1)->items, 6);
    CHECK_EQ(is_now(2, 0x1D, 3), 0);
    CHECK(strcmp(fact(2, ABOUT, 5)->text, "Lounge") == 0);
    CHECK(strcmp(fact(2, ABOUT, 0x12)->text, fact(3, ABOUT, 0x12)->text) != 0);
    CHECK_EQ(is_now(2, THERMOSTAT, 0), 1950);
    CHECK_EQ(is_now(2, 0x405, 0), 4510);
    CHECK_EQ(is_now(2, THERMOSTAT, TARGET), 1800);
    CHECK_EQ(is_now(2, THERMOSTAT, 3), 500);
    CHECK_EQ(is_now(2, THERMOSTAT, 4), 2500);
    CHECK_EQ(is_now(2, THERMOSTAT, MODE), 4);
    CHECK_EQ(is_now(2, THERMOSTAT, 0x29), 0);
    CHECK_EQ(is_now(2, THERMOSTAT, 0xFFFC), 0x181);
    CHECK(strcmp(fact(2, THERMOSTAT, PRESET)->text, "schedule") == 0);
    CHECK_EQ(fact(2, THERMOSTAT, 0x50)->items, 1);
    /* No device has measured anything in the other, and it has no schedule. */
    CHECK_EQ(is_now(3, THERMOSTAT, 0), -1);
    CHECK_EQ(is_now(3, 0x405, 0), -1);
    CHECK_EQ(is_now(3, THERMOSTAT, PRESET), -1);
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 0);
    /* 40 bytes are the framework's most, 32 an app's: cut between two letters. */
    CHECK(home_do("zone 2 Bedroom of the two children a\xc3\xa9\xc3\xa9"));
    CHECK_EQ(read_all(3, ABOUT, 5), 1);
    CHECK(strcmp(fact(3, ABOUT, 5)->text, "Bedroom of the two children a\xc3\xa9") == 0);
    CHECK_EQ(write_name(3, "Bedroom of the two children a\xc3\xa9"), 0);
    CHECK_EQ(strlen(zone(2)->name), 33);
    /* Out of the range that the bridge takes is never shown. */
    CHECK(home_do("target 2 0"));
    CHECK_EQ(read_all(3, THERMOSTAT, TARGET), 1);
    CHECK_EQ(last_value, 500);
    CHECK(home_do("target 2 2000"));
}

static unsigned preset(uint16_t endpoint, const char *which) {
    uint8_t          m[40];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    if (which == NULL) {
        mt_put_null(&w, 0);
    } else {
        mt_put_bytes(&w, 0, which, strlen(which));
    }
    return command_at(endpoint, THERMOSTAT, 6, m, w.n).status;
}
static unsigned warmer(uint16_t endpoint, unsigned mode, int tenths) {
    uint8_t          m[40];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, mode);
    mt_put_int(&w, 1, tenths);
    return command_at(endpoint, THERMOSTAT, 0, m, w.n).status;
}

/* What an app sets reaches the framework, and what the framework refuses the
 * app hears of. Zone 1 is endpoint 2 and follows its schedule at 18. */
static void test_setting(void) {
    unsigned n = home_sent;
    /* What it already is does not end the schedule. */
    CHECK_EQ(write_uint(2, THERMOSTAT, MODE, 4), 0);
    CHECK(home_sent == n && zone(1)->follows);
    CHECK_EQ(preset(2, "schedule"), 0);
    CHECK_EQ(home_sent, n);
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2150), 0);
    CHECK(home_sent == n + 1u && zone(1)->target_c100 == 2150 && !zone(1)->follows);
    CHECK_EQ(read_all(2, THERMOSTAT, PRESET), 1);
    CHECK_EQ(is_now(2, THERMOSTAT, PRESET), -1);
    CHECK_EQ(preset(2, NULL), 0);
    CHECK_EQ(home_sent, n + 1u);
    CHECK_EQ(preset(2, "schedule"), 0);
    CHECK(zone(1)->target_c100 == 1800 && zone(1)->follows);
    /* The same target by hand is a change: it stays when the schedule's goes on. */
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 1800), 0);
    CHECK(!zone(1)->follows);
    CHECK_EQ(preset(2, "schedule"), 0);
    CHECK_EQ(preset(2, NULL), 0);
    CHECK(!zone(1)->follows && zone(1)->target_c100 == 1800);
    CHECK_EQ(write_uint(2, THERMOSTAT, MODE, 0), 0);
    CHECK(!zone(1)->heat);
    CHECK_EQ(write_uint(2, THERMOSTAT, MODE, 4), 0);
    CHECK(zone(1)->heat);
    CHECK_EQ(warmer(2, 0, 5), 0);
    CHECK_EQ(zone(1)->target_c100, 1850);
    CHECK_EQ(warmer(2, 2, 127), 0);
    CHECK_EQ(zone(1)->target_c100, 2500);
    CHECK_EQ(warmer(2, 0, -128), 0);
    CHECK_EQ(warmer(2, 0, -128), 0);
    CHECK_EQ(zone(1)->target_c100, 500);
    CHECK_EQ(write_name(2, "Living room"), 0);
    CHECK(strcmp(zone(1)->name, "Living room") == 0);
    /* What cannot be. */
    n = home_sent;
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 499), MT_S_CONSTRAINT);
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2501), MT_S_CONSTRAINT);
    CHECK_EQ(write_uint(2, THERMOSTAT, TARGET, 2000), MT_S_WRONG_TYPE);
    CHECK_EQ(write_uint(2, THERMOSTAT, MODE, 3), MT_S_CONSTRAINT); /* to cool */
    CHECK_EQ(write_int(2, THERMOSTAT, 0, 2000), MT_S_NO_WRITE);
    CHECK_EQ(write_int(2, THERMOSTAT, 0xFFFC, 1), MT_S_NO_WRITE);
    CHECK_EQ(write_int(2, THERMOSTAT, 0x99, 1), MT_S_NO_ATTRIBUTE);
    CHECK_EQ(write_int(2, 0x999, 1, 1), MT_S_NO_CLUSTER);
    CHECK_EQ(write_int(60, THERMOSTAT, TARGET, 2000), MT_S_NO_ENDPOINT);
    CHECK_EQ(write_name(2, ""), MT_S_CONSTRAINT);
    CHECK_EQ(write_name(2, "123456789012345678901234567890123"), MT_S_CONSTRAINT);
    CHECK_EQ(warmer(2, 1, 5), MT_S_INVALID_COMMAND);
    CHECK_EQ(preset(2, "sleep"), MT_S_INVALID_COMMAND);
    CHECK_EQ(preset(3, "schedule"), MT_S_INVALID_COMMAND); /* it has none */
    CHECK_EQ(command_at(1, THERMOSTAT, 0, NULL, 0).status, MT_S_NO_CLUSTER);
    CHECK_EQ(home_sent, n);
    home_refuse = true;
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2000), MT_S_FAILURE);
    CHECK_EQ(write_uint(2, THERMOSTAT, MODE, 0), MT_S_FAILURE);
    CHECK_EQ(preset(2, "schedule"), MT_S_FAILURE);
    CHECK(zone(1)->target_c100 == 500 && zone(1)->heat);
    home_refuse = false;
    /* Everywhere at once: each zone that has it. */
    CHECK_EQ(write_int(MT_ANY_EP, THERMOSTAT, TARGET, 1900), 0);
    CHECK(zone(1)->target_c100 == 1900 && zone(2)->target_c100 == 1900);
    /* An app that may only set does not rename, and one that only looks does neither. */
    struct mt_rule was       = mt_rules[0][0];
    mt_rules[0][0].privilege = MT_OPERATE;
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2000), 0);
    CHECK_EQ(write_name(2, "Mine"), MT_S_DENIED);
    CHECK_EQ(preset(2, "schedule"), 0);
    mt_rules[0][0].privilege = MT_VIEW;
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2100), MT_S_DENIED);
    CHECK_EQ(preset(2, NULL), MT_S_DENIED);
    mt_rules[0][0] = was;
    CHECK(zone(1)->follows);
}

/* Reports until one has this: what changes together may come in two. */
static void hear_of(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    for (unsigned i = 0; i < 4u; i++) {
        CHECK(hear(3000) > 0);
        if (fact(endpoint, cluster, attribute) != NULL) {
            return;
        }
    }
    CHECK(!"it is told");
}

/* The app is told of what changes, and of nothing else. */
static void test_told(void) {
    uint32_t id = subscribe(60);
    CHECK(id != 0u && first_count > 150u && chunks > 2u);
    CHECK_EQ(hear(1000), -1);
    CHECK(home_do("temp 1 1960"));
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(news_id, id);
    CHECK_EQ(is_now(2, THERMOSTAT, 0), 1960);
    CHECK(home_do("temp 1 1960")); /* the same */
    CHECK_EQ(hear(1000), -1);
    CHECK(home_do("humidity 1 5000"));
    CHECK(home_do("demand 2 40"));
    CHECK_EQ(hear(1000), 2);
    CHECK(is_now(2, 0x405, 0) == 5000 && is_now(3, THERMOSTAT, 0x29) == 1);
    CHECK(home_do("target 1 2200")); /* at the device: the schedule is left */
    CHECK_EQ(hear(1000), 4);
    CHECK(is_now(2, THERMOSTAT, TARGET) == 2200 && is_now(2, THERMOSTAT, PRESET) == -1
          && is_now(2, THERMOSTAT, ACTIVE) == -1 && is_now(2, THERMOSTAT, MODE) == 4);
    /* A schedule that comes and goes; it is looked at each second. */
    CHECK(home_do("plan 2 1700"));
    hear_of(3, THERMOSTAT, 0x50);
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 1);
    CHECK_EQ(fact(3, THERMOSTAT, WEEK)->items, 1);
    CHECK(home_do("plan 2 0"));
    hear_of(3, THERMOSTAT, 0x50);
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 0);
    CHECK_EQ(fact(3, THERMOSTAT, WEEK)->items, 0);
    (void)hear(3000);
    /* What this app sets it hears of too. */
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 1700), 0);
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(is_now(2, THERMOSTAT, TARGET), 1700);
    /* Nothing for a while: only that the bridge is there. */
    uint32_t t = now;
    CHECK_EQ(hear(70000), 0);
    CHECK(was_quiet && now - t > 50000u && now - t < 60000u);
    CHECK_EQ(hear(70000), 0);
}

/* A zone that is made, renamed and removed while the app watches. */
static void test_zones_change(void) {
    CHECK(home_do("zone 3 Study") && home_do("temp 3 1800"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(0), 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 4);
    CHECK(strcmp(fact(4, ABOUT, 5)->text, "Study") == 0);
    CHECK_EQ(is_now(4, THERMOSTAT, 0), 1800);
    CHECK_EQ(fact(4, THERMOSTAT, 0xFFFB)->items, 22);
    CHECK(fact(2, THERMOSTAT, 0) == NULL);
    CHECK(home_do("zone 3 Office"));
    CHECK_EQ(hear(1000), 2);
    CHECK(strcmp(fact(4, ABOUT, 5)->text, "Office") == 0);
    CHECK_EQ(write_name(4, "Den"), 0);
    CHECK_EQ(hear(1000), 2);
    CHECK(strcmp(fact(4, ABOUT, 5)->text, "Den") == 0);
    CHECK(home_do("gone 3"));
    CHECK(hear(1000) > 0);
    CHECK_EQ(parts(0), 1u << 1 | 1u << 2 | 1u << 3);
    CHECK(fact(4, THERMOSTAT, 0) == NULL);
    CHECK_EQ(read_all(4, THERMOSTAT, 0), 0);
    CHECK_EQ(refused, 1);
    CHECK_EQ(write_int(4, THERMOSTAT, TARGET, 2000), MT_S_NO_ENDPOINT);
    CHECK_EQ(preset(4, NULL), MT_S_NO_ENDPOINT);
    /* The next zone, in the same slot and even with the same number, is a new
     * one: the app must not take it for the old one. */
    CHECK(home_do("zone 3 Study"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 5);
    /* Made and removed between two looks. */
    CHECK(home_do("gone 3") && home_do("zone 4 Attic"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 6);
    CHECK(strcmp(fact(6, ABOUT, 5)->text, "Attic") == 0);
    /* Its devices are away for a time: it comes back as what it was. */
    CHECK(home_do("leave 4"));
    CHECK(hear(1000) > 0);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3);
    CHECK(home_do("zone 4 Attic"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 6);
    CHECK(home_do("gone 4"));
    CHECK(hear(1000) > 0);
    /* A full home. */
    char line[40];
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "zone %u Zone number %u", i, i);
        CHECK(home_do(line));
    }
    CHECK(!home_do("zone 17 Too many"));
    CHECK(hear(1000) > 14 * 40);
    CHECK_EQ(fact(1, 0x1D, 3)->items, 16);
    CHECK_EQ(subscribe(60) != 0u, 1);
    CHECK_EQ(fact(0, 0x1D, 3)->items, 17);
    /* One takes the slot of another between two looks. */
    long last = is_now(1, 0x1D, 3);
    CHECK(home_do("gone 16") && home_do("zone 17 Cellar"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(is_now(1, 0x1D, 3), last + 1);
    CHECK(strcmp(fact((uint16_t)(last + 1), ABOUT, 5)->text, "Cellar") == 0);
    CHECK(home_do("gone 17"));
    /* What changes while a long report goes out comes with the next. */
    CHECK(home_do("zone 16 Shed"));
    settle();
    CHECK(news.n != 0u);
    CHECK(home_do("temp 1 1234"));
    CHECK(hear(1000) > 40 && chunks > 1u);
    if (fact(2, THERMOSTAT, 0) == NULL) {
        CHECK(hear(1000) > 0);
    }
    CHECK_EQ(is_now(2, THERMOSTAT, 0), 1234);
    CHECK(home_do("temp 1 2020"));
    CHECK_EQ(hear(1000), 1);
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "gone %u", i);
        CHECK(home_do(line));
    }
    CHECK(hear(1000) > 0);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3);
}

static unsigned subs_count(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_SUBS; i++) {
        n += mt_subs[i].used;
    }
    return n;
}

static void test_subscriptions(void) {
    CHECK_EQ(subs_count(), 1); /* each new one ended the one before */
    /* Only what it asked for, and not sooner than it wants. */
    uint32_t id = subscribe_to(false, 10, 100, 1, 2, THERMOSTAT, 0);
    CHECK(id != 0u && first_count == 1u && subs_count() == 1u);
    CHECK(home_do("humidity 1 5100") && home_do("temp 2 2000"));
    CHECK_EQ(hear(20000), -1);
    CHECK(home_do("temp 1 2010"));
    CHECK_EQ(hear(1000), 1);
    CHECK(home_do("temp 1 2020"));
    CHECK_EQ(hear(8000), -1);
    CHECK_EQ(hear(3000), 1);
    CHECK_EQ(is_now(2, THERMOSTAT, 0), 2020);
    /* Wrong ones. */
    CHECK_EQ(subscribe_to(true, 10, 5, 1, 2, THERMOSTAT, 0), 0);
    CHECK_EQ(last_value, MT_S_INVALID_ACTION);
    CHECK_EQ(subscribe_to(true, 0, 5, 0, 2, THERMOSTAT, 0), 0);
    CHECK_EQ(last_value, MT_S_INVALID_ACTION);
    CHECK_EQ(subscribe_to(true, 0, 5, 4, 2, THERMOSTAT, 0), 0);
    CHECK_EQ(last_value, MT_S_PATHS);
    CHECK_EQ(subs_count(), 1);
    /* All that there is room for, and each is told. */
    for (unsigned i = 1; i < MT_SUBS; i++) {
        CHECK(subscribe_to(true, 0, 1000, 1, 2, THERMOSTAT, 0) != 0u);
    }
    CHECK_EQ(subs_count(), MT_SUBS);
    CHECK_EQ(subscribe_to(true, 0, 100, 1, 2, THERMOSTAT, 0), 0);
    CHECK_EQ(last_value, MT_S_EXHAUSTED);
    now += 11000;
    CHECK(home_do("temp 1 2030"));
    for (unsigned i = 0; i < MT_SUBS; i++) {
        CHECK_EQ(hear(1000), 1);
    }
    CHECK_EQ(hear(1000), -1);
    /* An app that no longer wants it says so when it is told. */
    static const uint8_t unknown[] = {0x15, 0x24, 0x00, 0x7D, 0x24, 0xff, 0x0c, 0x18};
    CHECK(home_do("temp 1 2040"));
    settle();
    CHECK(news.n != 0u);
    answer_news(1, unknown, sizeof unknown);
    CHECK_EQ(subs_count(), MT_SUBS - 1u);
    while (hear(1000) > 0) {
    }
    /* One that is gone does not answer: the bridge stops telling it, and what it
     * held is free again. */
    CHECK(home_do("temp 1 2050"));
    settle();
    CHECK(news.n != 0u);
    unsigned n = news.count;
    for (unsigned i = 0; i < 300u; i++) {
        now += 100;
        settle();
    }
    CHECK_EQ(news.count, n + 4u);
    CHECK_EQ(subs_count(), 0);
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        CHECK(!mt_exchanges[i].used);
    }
    news.n = 0;
    CHECK_EQ(read_all(2, THERMOSTAT, 0), 1);
    CHECK_EQ(last_value, 2050);
    /* It goes in the middle of a long report. */
    CHECK(subscribe(60) != 0u);
    CHECK(home_do("zone 5 Hall") && home_do("zone 6 Bath"));
    settle();
    CHECK(news.n != 0u);
    answer_news(MT_OP_ACK, all_right, 0);
    now += 31000;
    settle();
    CHECK_EQ(subs_count(), 0);
    CHECK(home_do("gone 5") && home_do("gone 6"));
    settle();
    news.n = 0;
    /* A connection with a subscription is kept when room is needed for another,
     * also when it is the first that is looked at. */
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        mt_session_free(&mt_sessions[i]);
    }
    CHECK(connect(true));
    CHECK(subscribe(3000) != 0u);
    struct app tells = app;
    for (unsigned i = 0; i < 2u * MT_SESSIONS; i++) {
        CHECK(connect(true));
        now += 10;
    }
    CHECK_EQ(subs_count(), 1);
    tells.plain_ctr = app.plain_ctr;
    tells.exch      = app.exch;
    app             = tells;
    CHECK(home_do("temp 1 2060"));
    CHECK_EQ(hear(1000), 1);
}

/* --- Devices and hot water --------------------------------------------------- */
#define TEMPERATURE 0x402u
#define HUMIDITY    0x405u
#define POWER       0x2Fu

/* The endpoint with that name, from what was last read, or 0. */
static uint16_t named(const char *name) {
    for (unsigned i = 0; i < facts_n; i++) {
        if (facts[i].cluster == ABOUT && facts[i].attribute == 5u
            && strcmp(facts[i].text, name) == 0) {
            return facts[i].endpoint;
        }
    }
    return 0;
}

/* What the app is told until nothing more comes: names are looked at each second. */
static int hear_all(void) {
    int n = 0, k;
    settle();
    while ((k = hear(2500)) > 0) {
        n += k;
    }
    return n;
}
/* After that, what the home has now. */
static void look(void) {
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, ABOUT, MT_ANY) > 0u);
}
static long parts_n(void) {
    (void)read_all(1, 0x1D, 3);
    return fact(1, 0x1D, 3) != NULL ? (long)fact(1, 0x1D, 3)->items : -1;
}

static void test_devices(void) {
    CHECK(connect(true) && subscribe(60) != 0u);
    CHECK_EQ(parts_n(), 2); /* the two zones */
    CHECK(home_do("zone 1 Lounge") && home_do("valve 20 1") && home_do("serial 20 VA0123456789"));
    CHECK(hear_all() > 40);
    look();
    uint16_t trv = named("Lounge TRV");
    CHECK(trv != 0u && parts_n() == 3);
    facts_n = 0;
    CHECK(read_all(trv, MT_ANY, MT_ANY) > 40u);
    CHECK_EQ(fact(trv, 0x1D, 0)->items, 4);
    CHECK_EQ(fact(trv, 0x1D, 1)->items, 6);
    CHECK(strcmp(fact(trv, ABOUT, 3)->text, "Smart Radiator Thermostat") == 0);
    CHECK(strcmp(fact(trv, ABOUT, 0xF)->text, "VA0123456789") == 0);
    /* Nothing is known of it yet, and that makes nothing unavailable. */
    CHECK(is_now(trv, TEMPERATURE, 0) == -1 && is_now(trv, HUMIDITY, 0) == -1);
    CHECK(is_now(trv, POWER, 0x0C) == -1 && is_now(trv, POWER, 0x0E) == 0);
    CHECK(is_now(trv, ABOUT, 0x11) == 1);
    CHECK(fact(trv, POWER, 0x1F)->items == 1u && is_now(trv, POWER, 0x1F) == trv);
    CHECK_EQ(is_now(trv, POWER, 0xFFFC), 2);
    /* Its own readings, which are not the zone's. */
    CHECK(home_do("temp 20 2215") && home_do("humidity 20 3900"));
    CHECK_EQ(hear(1000), 2);
    CHECK(is_now(trv, TEMPERATURE, 0) == 2215 && is_now(trv, HUMIDITY, 0) == 3900);
    CHECK(home_do("temp 20 -150"));
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(is_now(trv, TEMPERATURE, 0), -150);
    /* The battery: 75 % of two cells, then low, by its level and by its motor. */
    CHECK(home_do("battery 20 2800"));
    CHECK(hear_all() >= 3);
    CHECK_EQ(read_all(trv, POWER, 0x0C), 1);
    CHECK_EQ(last_value, 150);
    CHECK(home_do("fault 20 13"));
    CHECK_EQ(hear(1000), 3);
    CHECK(is_now(trv, POWER, 0x0E) == 2 && is_now(trv, POWER, 0x0F) == 1);
    CHECK(home_do("fault 20 0"));
    CHECK_EQ(hear(1000), 3);
    CHECK(is_now(trv, POWER, 0x0E) == 0 && is_now(trv, POWER, 0x0F) == 0);
    /* A new battery that reads as full is told, though nothing was known before
     * reads as full to the framework too. */
    CHECK(home_do("wall 21 1") && hear_all() > 40);
    look();
    uint16_t wall = named("Lounge wall thermostat");
    CHECK(home_do("battery 21 4600") && hear(2500) == 3);
    CHECK_EQ(is_now(wall, POWER, 0x0C), 200); /* told, not only read */
    CHECK_EQ(read_all(wall, POWER, 0x0C), 1);
    CHECK_EQ(last_value, 200);
    /* Its serial comes later: it is the same device. */
    CHECK(home_do("serial 21 RU0123456789") && hear_all() > 0);
    look();
    CHECK(named("Lounge wall thermostat") == wall
          && strcmp(fact(wall, ABOUT, 0xF)->text, "RU0123456789") == 0);
    /* A second of a kind has a number, and a name follows the zone's. */
    CHECK(home_do("valve 22 1") && home_do("serial 22 VA1123456789") && hear_all() > 40);
    look();
    uint16_t second = named("Lounge TRV 2");
    CHECK(second != 0u && named("Lounge TRV") == trv);
    CHECK(home_do("zone 1 Bedroom of the two children a\xc3\xa9\xc3\xa9") && hear_all() > 0);
    look();
    CHECK(named("Bedroom of the two childre TRV 2") == second);
    CHECK(named("Bedroom of the t wall thermostat") == wall);
    CHECK(home_do("zone 1 Bedroom of the two children \xc3\xa9\xc3\xa9"));
    CHECK(home_do("zone 1 123456789012345678901234 \xc3\xa9\xc3\xa9") && hear_all() > 0);
    look();
    CHECK(named("123456789012345678901234 TRV 2") == second);
    CHECK(home_do("zone 1 Lounge") && hear_all() > 0);
    /* It moves to another zone: the same device under another name. */
    CHECK(home_do("valve 22 2") && hear_all() > 0);
    look();
    CHECK(strcmp(fact(second, ABOUT, 5)->text, zone(2)->name) != 0 && parts_n() == 5);
    CHECK(strstr(fact(second, ABOUT, 5)->text, " TRV") != NULL);
    /* In no zone for a time, and back. */
    CHECK(home_do("loose 22") && hear_all() > 0 && parts_n() == 4);
    CHECK(home_do("temp 22 2000") && home_do("valve 22 1") && hear_all() > 40);
    look();
    CHECK(named("Lounge TRV 2") == second && parts_n() == 5);
    CHECK_EQ(read_all(second, TEMPERATURE, 0), 1);
    CHECK_EQ(last_value, 2000);
    /* An app cannot name it, and there is nothing to set. */
    CHECK_EQ(write_name(second, "Mine"), MT_S_NO_WRITE);
    CHECK_EQ(write_int(second, TEMPERATURE, 0, 2000), MT_S_NO_WRITE);
    CHECK_EQ(write_int(second, THERMOSTAT, TARGET, 2000), MT_S_NO_CLUSTER);
    /* Another device in its slot is another one, also between two looks, and
     * also when the first never said its serial. */
    CHECK(home_do("leave 22") && home_do("valve 22 1") && home_do("serial 22 VA2123456789"));
    CHECK(hear_all() > 40);
    look();
    uint16_t third = named("Lounge TRV 2");
    CHECK(third != 0u && third != second && fact(second, ABOUT, 5) == NULL);
    CHECK_EQ(read_all(second, ABOUT, 5), 0);
    CHECK(home_do("leave 22") && hear_all() > 0 && home_do("valve 22 1") && hear_all() > 40);
    look();
    uint16_t fourth = named("Lounge TRV 2");
    CHECK(fourth != 0u && fourth != third);
    CHECK(home_do("loose 22") && hear_all() > 0 && home_do("valve 22 1") && hear_all() > 40);
    look();
    CHECK(named("Lounge TRV 2") != 0u && named("Lounge TRV 2") != fourth);
    CHECK(home_do("leave 22") && hear_all() > 0);
}

/* Quiet by the framework's rule: the device goes, and its zone only once it has
 * no device that speaks. */
static void test_quiet(void) {
    look();
    uint16_t trv = named("Lounge TRV"), wall = named("Lounge wall thermostat"), lounge = 2;
    CHECK(home_do("heard 1") && home_do("heard 20") && home_do("heard 21"));
    (void)hear_all();
    CHECK(home_do("quiet 20"));
    CHECK(hear(1000) > 0 && fact(trv, ABOUT, 0x11) != NULL);
    CHECK_EQ(is_now(trv, ABOUT, 0x11), 0);
    (void)hear_all();
    look();
    CHECK(is_now(lounge, ABOUT, 0x11) == 1 && is_now(wall, ABOUT, 0x11) == 1);
    /* What is known of it stays to be read. */
    CHECK_EQ(read_all(trv, TEMPERATURE, 0), 1);
    CHECK_EQ((long)(int64_t)last_value, -150);
    CHECK(home_do("quiet 21") && home_do("quiet 1") && hear_all() > 0);
    look();
    CHECK(is_now(lounge, ABOUT, 0x11) == 0 && is_now(wall, ABOUT, 0x11) == 0);
    /* A change is still the framework's to take or refuse. */
    CHECK_EQ(write_int(lounge, THERMOSTAT, TARGET, 2000), 0);
    (void)hear_all();
    CHECK(home_do("heard 21") && hear(1000) > 0);
    CHECK(is_now(lounge, ABOUT, 0x11) == 1 && is_now(wall, ABOUT, 0x11) == 1);
    (void)hear_all();
    CHECK(home_do("heard 20") && home_do("heard 1") && hear_all() > 0);
}

/* --- Hot water: a water heater --------------------------------------------------- */
#define BOOST 0x94u
#define MODES 0x9Eu
enum { WATER_OFF, WATER_MANUAL, WATER_PLAN };
static unsigned turn(uint16_t endpoint, bool on) {
    return write_uint(endpoint, THERMOSTAT, MODE, on ? 4u : 0u);
}
static uint8_t          fields_of[64];
static struct mt_writer start_fields(void) {
    struct mt_writer w;
    mt_writer_init(&w, fields_of, sizeof fields_of);
    return w;
}
/* As Home Assistant's "high demand", for so long. */
static unsigned boost(uint16_t endpoint, uint32_t seconds) {
    struct mt_writer w = start_fields();
    mt_put_start(&w, 0, MT_STRUCT);
    mt_put_uint(&w, 0, seconds);
    mt_put_end(&w);
    return command_at(endpoint, BOOST, 0, fields_of, w.n).status;
}
static unsigned boost_stop(uint16_t endpoint) {
    return command_at(endpoint, BOOST, 1, NULL, 0).status;
}
/* Its answer: 0 done, 1 no such mode, 2 not sent, 3 not now. */
static unsigned mode(uint16_t endpoint, unsigned to) {
    struct mt_writer w = start_fields();
    mt_put_uint(&w, 0, to);
    struct answer    a = command_at(endpoint, MODES, 0, fields_of, w.n);
    struct mt_reader r = a.fields;
    CHECK(a.command == 1u);
    CHECK(mt_next(&r) && r.tag == 0 && r.type == MT_UINT);
    unsigned how = (unsigned)r.value;
    CHECK(mt_next(&r) == (how != 0u)); /* and why not, in words */
    return how;
}
/* On, boosted, and its mode, as the app was told or has just read. */
static bool water_is(uint16_t water, bool on, bool boosted, unsigned in) {
    return is_now(water, THERMOSTAT, MODE) == (on ? 4 : 0)
           && is_now(water, BOOST, 1) == (on ? 8 : 0) && is_now(water, BOOST, 5) == boosted
           && is_now(water, MODES, 1) == (long)in && bridge_hot_water_get()->on == on;
}
static bool water_shows(uint16_t water, bool on, bool boosted, unsigned in) {
    facts_n = 0;
    (void)read_all(water, MT_ANY, MT_ANY);
    return water_is(water, on, boosted, in);
}
/* The app goes on talking meanwhile, so that its connection stays. */
static void water_waits(unsigned seconds) {
    uint32_t until = now + 1000u * seconds;
    while ((int32_t)(until - now) > 0) {
        (void)hear(1000);
    }
}

/* A home without a schedule for it. */
static void water_by_hand(uint16_t water) {
    CHECK(water_shows(water, false, false, WATER_OFF));
    unsigned n = home_sent;
    CHECK_EQ(turn(water, false), 0); /* off already */
    CHECK_EQ(home_sent, n);
    CHECK_EQ(turn(water, true), 0);
    CHECK(home_sent == n + 1u && hear(1000) > 0);
    CHECK(water_is(water, true, false, WATER_MANUAL));
    CHECK_EQ(mode(water, WATER_OFF), 0);
    CHECK(hear(1000) > 0 && water_is(water, false, false, WATER_OFF));
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    n = home_sent;
    CHECK_EQ(mode(water, WATER_PLAN), 3);
    CHECK_EQ(mode(water, 3), 1);
    CHECK_EQ(home_sent, n);
    (void)hear_all();
    CHECK(home_do("water off") && hear(1000) > 0); /* at its device */
    CHECK(water_is(water, false, false, WATER_OFF));
    /* It has one target, and how warm it is nobody knows. */
    CHECK_EQ(is_now(water, THERMOSTAT, 0), -9999); /* no news */
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(is_now(water, THERMOSTAT, 0), -1);
    CHECK_EQ(is_now(water, THERMOSTAT, 3), 5500);
    CHECK_EQ(is_now(water, THERMOSTAT, 4), 5500);
    CHECK_EQ(is_now(water, THERMOSTAT, TARGET), 5500);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5500), 0);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 2100), MT_S_CONSTRAINT);
    CHECK_EQ(write_uint(water, THERMOSTAT, TARGET, 5500), MT_S_WRONG_TYPE);
    CHECK_EQ(write_uint(water, THERMOSTAT, MODE, 1), MT_S_CONSTRAINT);
    CHECK_EQ(write_int(water, THERMOSTAT, MODE, -1), MT_S_WRONG_TYPE);
    CHECK_EQ(write_int(water, THERMOSTAT, 0, 5500), MT_S_NO_WRITE);
    CHECK_EQ(warmer(water, 0, 5), 0); /* it stays as it is */
    CHECK_EQ(warmer(water, 1, 5), MT_S_INVALID_COMMAND);
    CHECK_EQ(preset(water, "schedule"), MT_S_NO_COMMAND);
    CHECK_EQ(home_sent, n);
    home_refuse = true;
    CHECK_EQ(turn(water, true), MT_S_FAILURE);
    CHECK_EQ(mode(water, WATER_MANUAL), 2);
    CHECK_EQ(boost(water, 60), MT_S_FAILURE);
    home_refuse = false;
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* A boost goes back to what it was, also if it was asked for twice. */
    CHECK_EQ(boost(water, 10), 0);
    CHECK_EQ(boost(water, 60), 0);
    CHECK(water_shows(water, true, true, WATER_OFF));
    water_waits(57);
    CHECK(water_shows(water, true, true, WATER_OFF));
    water_waits(5);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(turn(water, true), 0);
    CHECK_EQ(boost(water, 60), 0);
    n = home_sent;
    CHECK_EQ(boost_stop(water), 0);
    water_waits(2);
    CHECK(home_sent == n + 1u && water_shows(water, true, false, WATER_MANUAL));
}

static void restart(void);
/* A boost, or the end of one that its device does not have yet. */
static bool boost_there(void) {
    struct bridge_manual m;
    return bridge_manual_get(0, &m) && m.own && m.ends != BRIDGE_ENDS_NEXT
           && m.ends != BRIDGE_ENDS_NEVER;
}
/* What an app sees as the target, and what the water is on at or was last. */
static bool water_at(uint16_t water, long shown, int16_t is) {
    facts_n = 0;
    (void)read_all(water, THERMOSTAT, MT_ANY);
    return is_now(water, THERMOSTAT, TARGET) == shown && bridge_hot_water_get()->target_c100 == is;
}
static unsigned boost_at(uint16_t endpoint, uint32_t seconds, int32_t c100) {
    struct mt_writer w = start_fields();
    mt_put_start(&w, 0, MT_STRUCT);
    mt_put_uint(&w, 0, seconds);
    mt_put_int(&w, 3, c100);
    mt_put_end(&w);
    return command_at(endpoint, BOOST, 0, fields_of, w.n).status;
}

/* Over OpenTherm it has a temperature. */
static void water_by_target(uint16_t water) {
    CHECK(home_do("water plan 0") && home_do("water off"));
    (void)hear_all();
    CHECK(home_do("water wired 71"));
    CHECK(hear(1000) > 0 && is_now(water, THERMOSTAT, 3) == 3000);
    CHECK_EQ(is_now(water, THERMOSTAT, 4), 6500);
    CHECK(water_shows(water, false, false, WATER_OFF) && water_at(water, 5500, 5500));
    unsigned n = home_sent;
    /* What it is already changes nothing, nor does one that it cannot have. */
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5500), 0);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6501), MT_S_CONSTRAINT);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 2999), MT_S_CONSTRAINT);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 65535 + 5500), MT_S_CONSTRAINT);
    CHECK_EQ(warmer(water, 0, 5), 0); /* it is off */
    CHECK_EQ(home_sent, n);
    /* Another one turns it on. */
    (void)hear_all();
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6000), 0);
    CHECK(home_sent == n + 1u && hear(1000) > 0 && is_now(water, THERMOSTAT, TARGET) == 6000);
    CHECK(water_shows(water, true, false, WATER_MANUAL) && water_at(water, 6000, 6000));
    CHECK_EQ(turn(water, false), 0);
    CHECK_EQ(turn(water, true), 0);
    CHECK(water_at(water, 6000, 6000));
    /* Whole degrees, and a step is one at least. */
    static const struct {
        int32_t set;
        int     by;
        int16_t is;
    } steps[] = {{4949, 0, 4900},
                 {5150, 0, 5200},
                 {5300, 1, 5400},
                 {5300, -1, 5200},
                 {5300, 20, 5500},
                 {5300, 127, 6500},
                 {5300, -128, 4000},
                 {3000, -5, 3000},
                 {3100, -100, 3000},
                 {6499, 0, 6500},
                 {6500, 5, 6500}};
    for (unsigned i = 0; i < sizeof steps / sizeof *steps; i++) {
        CHECK_EQ(write_int(water, THERMOSTAT, TARGET, steps[i].set), 0);
        CHECK_EQ(warmer(water, 0, steps[i].by), 0);
        CHECK(water_at(water, steps[i].is, steps[i].is));
    }
    home_refuse = true;
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5000), MT_S_FAILURE);
    home_refuse = false;
    CHECK(water_at(water, 6500, 6500));
    /* A target that is no whole degree can come from elsewhere: written back it is no change. */
    CHECK(home_do("water at 5550") && home_do("water off"));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5550), 0);
    CHECK(!bridge_hot_water_get()->on && water_at(water, 5550, 5550));
    /* And so can the boiler's limit. */
    CHECK(home_do("water max 5750"));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5750), 0);
    CHECK(bridge_hot_water_get()->on && water_at(water, 5750, 5750));
    CHECK(home_do("water max 6500"));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6500), 0);
    /* The boiler names a limit of its own. */
    (void)hear_all();
    CHECK(home_do("water max 6000") && hear(1000) > 0);
    CHECK(is_now(water, THERMOSTAT, 4) == 6000 && is_now(water, THERMOSTAT, TARGET) == 6000);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6001), MT_S_CONSTRAINT);
    CHECK_EQ(boost_at(water, 60, 6001), MT_S_CONSTRAINT);
    CHECK(home_do("water max 6500"));
    /* At its device. */
    (void)hear_all();
    CHECK(home_do("water at 4500") && hear(1000) > 0);
    CHECK_EQ(is_now(water, THERMOSTAT, TARGET), 4500);
    /* How warm it is, if the boiler says so. */
    CHECK(home_do("water measures 4812") && hear(1000) > 0);
    CHECK_EQ(is_now(water, THERMOSTAT, 0), 4812);
    CHECK(home_do("water measures 0") && hear(1000) > 0);
    CHECK_EQ(is_now(water, THERMOSTAT, 0), -1);
    /* A schedule: a target by hand holds until its next change, the same one leaves it. */
    CHECK(home_do("water plan 5000"));
    CHECK(water_shows(water, true, false, WATER_PLAN) && water_at(water, 5000, 5000));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5000), 0);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5800), 0);
    CHECK(water_shows(water, true, false, WATER_MANUAL) && water_at(water, 5800, 5800));
    CHECK_EQ(mode(water, WATER_PLAN), 0);
    CHECK(water_at(water, 5000, 5000));
    CHECK(home_do("water plan 0") && home_do("water off"));
    now += 20u * 600000u;
    CHECK(connect(true) && subscribe(60) != 0u);
}

/* A boost at 65 over water at 50: off by hand, on by hand, or by its schedule at 50 or off. The
 * target that an app sees stays 50, and that is what it is on at afterwards, whatever ends it. */
static void water_boost_at(uint16_t water) {
    enum { OUT, STOP, SAME_MODE, TURN_ON, NEW, CUT, WAYS };
    for (unsigned was = 0; was < 4u; was++) {
        for (unsigned way = 0; way < WAYS; way++) {
            now += 20u * 600000u;
            CHECK(connect(true) && subscribe(60) != 0u);
            CHECK(home_do("water plan 0") && home_do("water at 5000"));
            CHECK(was != 0u || home_do("water off"));
            CHECK(was != 2u || home_do("water plan 5000"));
            CHECK(was != 3u || home_do("water plan off"));
            unsigned in = was == 0u ? WATER_OFF : was == 1u ? WATER_MANUAL : WATER_PLAN;
            bool     on = was == 1u || was == 2u;
            CHECK(water_shows(water, on, false, in) && water_at(water, 5000, 5000));
            CHECK_EQ(boost(water, 600), 0); /* at the target, and then hotter */
            CHECK(water_at(water, 5000, 5000));
            CHECK_EQ(boost_at(water, 60, 6500), 0);
            CHECK(water_shows(water, true, true, in) && water_at(water, 5000, 6500));
            CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5000), 0); /* no change */
            CHECK(water_shows(water, true, true, in));
            switch (way) {
                case OUT:
                    water_waits(62);
                    break;
                case STOP:
                    CHECK_EQ(boost_stop(water), 0);
                    break;
                case SAME_MODE:
                    CHECK_EQ(mode(water, in), 0);
                    break;
                case TURN_ON:
                    CHECK_EQ(mode(water, WATER_MANUAL), 0);
                    on = true;
                    in = WATER_MANUAL;
                    break;
                case NEW:
                    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5700), 0);
                    CHECK(water_shows(water, true, false, WATER_MANUAL));
                    CHECK(water_at(water, 5700, 5700));
                    CHECK_EQ(turn(water, false), 0);
                    water_waits(3);
                    CHECK(water_at(water, 5700, 5700));
                    continue;
                default: /* it goes on after a restart, and then runs out */
                    water_waits(4);
                    restart();
                    CHECK(connect(true));
                    CHECK(water_shows(water, true, true, in) && water_at(water, 5000, 6500));
                    water_waits(58);
                    break;
            }
            water_waits(3);
            CHECK(water_shows(water, on, false, in) && !boost_there());
            CHECK(water_at(water, 5000, 5000));
            CHECK_EQ(turn(water, true), 0);
            water_waits(3);
            CHECK(water_at(water, 5000, 5000));
        }
    }
    /* Off at the device in it: "on" is not the boost's either, nor is a boost without its own. */
    for (unsigned i = 0; i < 2u; i++) {
        now += 20u * 600000u;
        CHECK(connect(true) && home_do("water plan 0") && home_do("water at 5000"));
        CHECK_EQ(boost_at(water, 60, 6500), 0);
        CHECK(home_do("water off"));
        water_waits(3);
        CHECK(water_shows(water, false, false, WATER_OFF) && water_at(water, 5000, 5000));
        CHECK_EQ(i == 0u ? turn(water, true) : boost(water, 60), 0);
        CHECK(water_at(water, 5000, 5000));
    }
    CHECK_EQ(boost_stop(water), 0);
    /* On without a schedule: that it is back at 50 got lost, and is sent again. */
    CHECK(home_do("water at 5000"));
    CHECK_EQ(boost_at(water, 20, 6500), 0);
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    water_waits(22 + 232);
    CHECK(home_do("water says"));
    CHECK(water_at(water, 5000, 6500) && boost_there());
    CHECK(home_do("water gets all"));
    water_waits(380);
    CHECK(water_shows(water, true, false, WATER_MANUAL) && water_at(water, 5000, 5000));
    CHECK(!boost_there());
    /* The same, and its device is not heard: that goes out again once it is. */
    CHECK_EQ(boost_at(water, 20, 6500), 0);
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    water_waits(22 + 232);
    unsigned n = home_sent;
    water_waits(310);
    CHECK(home_sent == n && boost_there());
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(900);
    CHECK(!boost_there() && water_at(water, 5000, 5000));
    /* Off after a boost, the target from before stays also if the boiler takes less, but not over
     * a schedule that has it on, though at the boost's. */
    CHECK_EQ(boost_at(water, 60, 6500), 0);
    CHECK_EQ(turn(water, false), 0);
    CHECK(home_do("water max 6000"));
    water_waits(3);
    CHECK(water_at(water, 5000, 5000));
    CHECK(home_do("water max 6500") && home_do("water plan 6500"));
    water_waits(3);
    CHECK(water_at(water, 6500, 6500));
    CHECK_EQ(turn(water, false), 0);
    CHECK(water_at(water, 6500, 6500) && home_do("water plan 0"));
    /* That of a boost long over does not come back with a restart. */
    settle();
    restart();
    CHECK(connect(true) && water_at(water, 6500, 6500));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5000), 0);
    /* Not heard for hours. */
    CHECK_EQ(boost_at(water, 20, 6500), 0);
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    water_waits(3600);
    CHECK(boost_there());
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(5000);
    CHECK(connect(true));
    CHECK(!boost_there() && water_at(water, 5000, 5000) && home_do("water says"));
    CHECK(water_at(water, 5000, 5000));
    /* A second boost, back at the target, gets lost: the end arrives for all that. */
    CHECK_EQ(boost_at(water, 600, 6500), 0);
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    CHECK_EQ(boost(water, 600), 0);
    CHECK(home_do("water gets all"));
    CHECK_EQ(boost_stop(water), 0);
    water_waits(240);
    CHECK(home_do("water says"));
    water_waits(620);
    CHECK(!boost_there() && water_at(water, 5000, 5000));
    CHECK(home_do("water says") && water_at(water, 5000, 5000));
    /* A boost that got lost, and the same one once more. */
    CHECK(home_do("water gets nothing"));
    CHECK_EQ(boost_at(water, 600, 6500), 0);
    CHECK(home_do("water gets all"));
    n = home_sent;
    CHECK_EQ(boost_at(water, 600, 6500), 0);
    CHECK(home_sent == n + 1u && water_at(water, 5000, 6500));
    CHECK_EQ(boost_stop(water), 0);
    /* An app that sets the boost's own temperature means it. */
    CHECK_EQ(boost_at(water, 60, 6500), 0);
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6500), 0);
    CHECK_EQ(turn(water, false), 0);
    CHECK(water_at(water, 6500, 6500));
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 5000), 0);
    /* On before, and "Off" is picked in it. That gets lost, and then the power goes. */
    CHECK_EQ(turn(water, true), 0);
    CHECK_EQ(boost_at(water, 600, 6500), 0);
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    CHECK_EQ(mode(water, WATER_OFF), 0);
    water_waits(235);
    CHECK(home_do("water says") && home_do("water gets all"));
    restart();
    CHECK(connect(true));
    water_waits(3);
    CHECK(water_shows(water, false, false, WATER_OFF) && water_at(water, 5000, 5000));
    CHECK_EQ(turn(water, true), 0);
    /* A boost at the target that it is on at already: its device is told that it is over. */
    CHECK_EQ(boost(water, 60), 0);
    n = home_sent;
    CHECK_EQ(boost_stop(water), 0);
    water_waits(2);
    CHECK(home_sent == n + 1u && !boost_there() && water_at(water, 5000, 5000));
    /* In it the boiler takes less, and then its device is a relay. */
    CHECK_EQ(write_int(water, THERMOSTAT, TARGET, 6000), 0);
    CHECK_EQ(boost_at(water, 60, 6500), 0);
    CHECK(home_do("water max 5800") && water_at(water, 5800, 5800));
    CHECK(home_do("water wired 1") && water_at(water, 5500, 0));
    CHECK_EQ(boost_stop(water), 0);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    CHECK_EQ(boost_at(water, 60, 6500), MT_S_CONSTRAINT);
    CHECK(home_do("water off"));
    now += 20u * 600000u;
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
}

static void water_by_schedule(uint16_t water) {
    CHECK(home_do("water plan off") && hear_all() > 0);
    CHECK(water_shows(water, false, false, WATER_PLAN));
    /* As Home Assistant does it: on, then the boost. */
    CHECK_EQ(turn(water, true), 0);
    CHECK_EQ(boost(water, 3600), 0);
    CHECK(hear_all() > 0);
    CHECK(water_shows(water, true, true, WATER_MANUAL));
    CHECK_EQ(turn(water, true), 0); /* no change, and the boost goes on */
    CHECK(water_shows(water, true, true, WATER_MANUAL));
    water_waits(3602);
    CHECK(water_shows(water, false, false, WATER_PLAN));
    /* Another one in the meantime counts from then. */
    CHECK_EQ(boost(water, 60), 0);
    water_waits(40);
    CHECK_EQ(boost(water, 60), 0);
    water_waits(40);
    CHECK(water_shows(water, true, true, WATER_PLAN));
    /* If its end cannot be sent, it is tried again. */
    home_refuse = true;
    water_waits(40);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    home_refuse = false;
    water_waits(62);
    CHECK(water_shows(water, false, false, WATER_PLAN));
    /* Stopped, "eco" in Home Assistant. */
    CHECK_EQ(boost(water, 60), 0);
    CHECK_EQ(turn(water, true), 0);
    CHECK_EQ(boost_stop(water), 0);
    water_waits(2);
    CHECK(water_shows(water, false, false, WATER_PLAN));
    /* Off stays off, though Home Assistant then stops the boost too. */
    CHECK(home_do("water plan 6000") && hear_all() > 0);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    CHECK_EQ(is_now(water, THERMOSTAT, TARGET), 5500); /* a relay's, always */
    CHECK_EQ(is_now(water, THERMOSTAT, 4), 5500);
    CHECK_EQ(boost(water, 60), 0);
    CHECK_EQ(turn(water, false), 0);
    CHECK_EQ(boost_stop(water), 0);
    CHECK(water_shows(water, false, false, WATER_OFF));
    water_waits(70);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(mode(water, WATER_PLAN), 0);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    /* One that the page or a program began is a boost too, but not one that the default ends. */
    CHECK(bridge_command_ends_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 600));
    CHECK(water_shows(water, true, true, WATER_PLAN));
    CHECK_EQ(boost_stop(water), 0);
    water_waits(2);
    CHECK_EQ(schedule_ends_set(0, 600), SCHEDULE_OK);
    water_waits(2);
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK(water_shows(water, true, false, WATER_MANUAL) && boost_stop(water) == 0u);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    water_waits(603);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    CHECK_EQ(schedule_ends_set(0, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    water_waits(2);
    /* Any mode ends it, and so does someone at its device. */
    for (unsigned m = 0; m < 3u; m++) {
        CHECK_EQ(boost(water, 60), 0);
        CHECK_EQ(mode(water, m), 0);
        CHECK(water_shows(water, m != WATER_OFF, false, m));
    }
    CHECK_EQ(boost(water, 60), 0);
    CHECK(home_do("water off"));
    water_waits(2);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(boost(water, 60), 0);
    CHECK(home_do("water plan 5500")); /* the schedule takes over */
    water_waits(2);
    CHECK(water_shows(water, true, false, WATER_PLAN));
}

/* The end of a boost of 20 s gets lost, and its device then says that it is still on. */
static void water_loses_end(uint16_t water) {
    water_waits(2); /* it is written first */
    CHECK(home_do("water gets nothing"));
    water_waits(20 + 232);
    CHECK(home_do("water says"));
    (void)hear(1000);
    CHECK(bridge_hot_water_get()->on && is_now(water, BOOST, 5) != 1);
    CHECK(home_do("water gets all"));
    unsigned n = home_sent;
    water_waits(290);
    CHECK(home_sent == n && bridge_hot_water_get()->on);
    water_waits(90);
    CHECK(!bridge_hot_water_get()->on);
}

/* "Off", or its schedule, picked in a boost or just after it, gets lost: it is sent again, by a
 * relay as well as over OpenTherm. What is picked after that counts. */
static void water_loses_mode(uint16_t water) {
    /* Picked long after the end that got lost. */
    CHECK(home_do("water plan 0") && home_do("water off") && home_do("water wired 1"));
    CHECK_EQ(boost(water, 20), 0);
    CHECK(home_do("water gets nothing"));
    water_waits(2500);
    CHECK_EQ(mode(water, WATER_OFF), 0);
    water_waits(235);
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(620);
    CHECK(water_shows(water, false, false, WATER_OFF) && !boost_there());
    for (unsigned i = 0; i < 16u; i++) {
        bool     plan = i % 2u != 0u, hot = i / 4u % 2u != 0u,
                 over = i / 2u % 2u != 0u && (plan || hot); /* a relay that stays on has no end */
        unsigned to   = plan ? WATER_PLAN : WATER_OFF;
        now += 20u * 600000u;
        CHECK(connect(true) && subscribe(60) != 0u && home_do("water plan 0"));
        CHECK(home_do(hot ? "water wired 71" : "water wired 1"));
        CHECK(!hot || home_do("water at 4500"));
        CHECK(!plan || home_do("water plan off"));
        CHECK_EQ(mode(water, WATER_MANUAL), 0);
        CHECK_EQ(hot ? boost_at(water, 60, 6500) : boost(water, 60), 0);
        water_waits(2); /* it is written first */
        CHECK(home_do("water gets nothing"));
        CHECK(!over || boost_stop(water) == 0u);
        CHECK_EQ(mode(water, to), 0);
        CHECK(water_shows(water, false, false, to));
        water_waits(235);
        CHECK(home_do("water says"));
        CHECK(bridge_hot_water_get()->on);
        CHECK(home_do("water gets all"));
        if (i >= 8u) {
            CHECK_EQ(mode(water, WATER_MANUAL), 0);
        }
        water_waits(620);
        CHECK(water_shows(water, i >= 8u, false, i >= 8u ? WATER_MANUAL : to) && !boost_there());
        CHECK(!hot || water_at(water, 4500, 4500));
    }
    CHECK(home_do("water plan 0") && home_do("water off") && home_do("water wired 1"));
    now += 20u * 600000u;
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
}

/* A boost goes over the mode that there was, and back to it. */
static void water_boost_goes_back(uint16_t water) {
    /* Off by hand, against a schedule that has it on: off again, and not on by the schedule. */
    CHECK(home_do("water plan 5500"));
    CHECK_EQ(mode(water, WATER_OFF), 0);
    CHECK_EQ(boost(water, 20), 0);
    CHECK(water_shows(water, true, true, WATER_OFF));
    water_waits(22);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(boost(water, 60), 0);
    CHECK_EQ(boost_stop(water), 0);
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* That got lost too: its device is told again that it is off, and not to follow. */
    CHECK_EQ(boost(water, 20), 0);
    water_loses_end(water);
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* The mode that it shows can be picked, which ends the boost. */
    CHECK_EQ(boost(water, 60), 0);
    CHECK_EQ(mode(water, WATER_OFF), 0);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK_EQ(mode(water, WATER_PLAN), 0);
    CHECK_EQ(boost(water, 60), 0);
    CHECK(water_shows(water, true, true, WATER_PLAN));
    CHECK_EQ(mode(water, WATER_PLAN), 0);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    /* On by hand, as Home Assistant has it first: to the schedule. */
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK_EQ(boost(water, 20), 0);
    CHECK(water_shows(water, true, true, WATER_MANUAL));
    water_waits(22);
    CHECK(water_shows(water, true, false, WATER_PLAN));
    /* The same, and the schedule is deleted meanwhile: it does not stay on. */
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK_EQ(boost(water, 20), 0);
    CHECK(home_do("water plan 0"));
    CHECK(water_shows(water, true, true, WATER_OFF));
    water_waits(22);
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* On by hand without a schedule, and one is made meanwhile. */
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK_EQ(boost(water, 60), 0);
    CHECK(water_shows(water, true, true, WATER_MANUAL));
    CHECK_EQ(boost_stop(water), 0);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    now += 20u * 600000u; /* so many boosts have their turn again */
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
}

/* Hot water that a boost could leave on, or turn off when it should not. */
static void water_boost_ends(uint16_t water) {
    /* The device never got the end. The framework tries for nearly four minutes, asks it, and
     * hears that it is on by hand. */
    CHECK(home_do("water plan 0") && home_do("water off"));
    CHECK_EQ(boost(water, 20), 0);
    water_waits(22);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK(!boost_there());
    CHECK_EQ(boost(water, 20), 0);
    water_loses_end(water);
    water_waits(2);
    CHECK(water_shows(water, false, false, WATER_OFF) && !boost_there());
    /* Its device is not heard for hours. Once it is, it gets the end. */
    CHECK_EQ(boost(water, 20), 0);
    CHECK(home_do("water gets nothing"));
    water_waits(22);
    unsigned last = home_sent;
    water_waits(9000);
    CHECK(home_sent == last && boost_there());
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(5);
    CHECK(water_shows(water, false, false, WATER_OFF) && !boost_there());
    /* While its end is sent or waits to be sent again, "on" at the device is what it was before,
     * and the end goes on. Off there is newer, and so is what an app picks. */
    for (unsigned i = 0; i < 4u; i++) {
        CHECK(home_do("water gets all") && home_do("water off"));
        CHECK_EQ(boost(water, 20), 0);
        CHECK(home_do("water gets nothing"));
        water_waits(i % 2u == 0u ? 100 : 400);
        CHECK(boost_there());
        unsigned n = home_sent;
        if (i < 2u) {
            CHECK(home_do("water on") && home_do("water off"));
            water_waits(1000);
            CHECK(home_sent == n && water_shows(water, false, false, WATER_OFF));
        } else {
            CHECK(home_do("water gets all"));
            CHECK_EQ(mode(water, WATER_MANUAL), 0);
            water_waits(1000);
            CHECK(home_sent == n + 1u && water_shows(water, true, false, WATER_MANUAL));
        }
        CHECK(!boost_there());
    }
    CHECK(home_do("water plan 0") && home_do("water gets all"));
    /* That is no boost any more: someone at home has it on, soon or much later. */
    CHECK(home_do("water on"));
    water_waits(700);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    CHECK(home_do("water off"));
    CHECK_EQ(boost(water, 20), 0);
    water_waits(700);
    CHECK(home_do("water on"));
    water_waits(20);
    CHECK(water_shows(water, true, false, WATER_MANUAL) && !boost_there());
    /* An app has it on or boosts it again after a boost. */
    CHECK(home_do("water off"));
    CHECK_EQ(boost(water, 20), 0);
    water_waits(222);
    CHECK_EQ(turn(water, true), 0);
    water_waits(20);
    CHECK(water_shows(water, true, false, WATER_MANUAL));
    CHECK(home_do("water off"));
    CHECK_EQ(boost(water, 20), 0);
    water_waits(222);
    CHECK_EQ(boost(water, 60), 0);
    water_waits(20);
    CHECK(water_shows(water, true, true, WATER_OFF));
    /* Its schedule is deleted meanwhile: off, whatever it had on before. */
    CHECK_EQ(boost_stop(water), 0);
    CHECK(home_do("water plan 5500"));
    CHECK_EQ(boost(water, 20), 0);
    CHECK(home_do("water plan 0"));
    water_waits(22);
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* The app says nothing more after it, not even that it has the answer. */
    deaf = true;
    (void)boost(water, 60);
    deaf = false;
    for (unsigned i = 0; i < 650u; i++) {
        now += 100u;
        settle();
        CHECK(bridge_hot_water_get()->on || i > 550u);
    }
    CHECK(!bridge_hot_water_get()->on);
    CHECK(connect(true) && subscribe(60) != 0u);
    /* Off at the device, and boosted before the bridge has looked. */
    CHECK_EQ(boost(water, 60), 0);
    CHECK(home_do("water off"));
    CHECK_EQ(boost(water, 60), 0);
    water_waits(3);
    CHECK(water_shows(water, true, true, WATER_OFF));
    /* The home has no hot water for a while, and it is on when it is back. */
    CHECK(home_do("water none"));
    settle();
    CHECK(!boost_there());
    CHECK(home_do("water on"));
    water_waits(100);
    CHECK(bridge_hot_water_get()->on);
    (void)hear_all();
    /* An hour is an hour, however long a pass takes. */
    CHECK(home_do("water off"));
    CHECK_EQ(boost(water, 3600), 0);
    uint32_t began = now;
    while (bridge_hot_water_get()->on && now - began < 4000000u) {
        now += 51u;
        home_run(now);
        (void)matter_poll(now);
    }
    CHECK(now - began >= 3598000u && now - began <= 3602000u);
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
    /* As many in a row as an app likes: the framework counts what goes to the flash. */
    for (unsigned i = 0; i < 40u; i++) {
        CHECK_EQ(boost(water, 60), 0);
        CHECK_EQ(boost_stop(water), 0);
    }
    water_waits(3);
    CHECK(water_shows(water, false, false, WATER_OFF));
    /* Far in the future, for what follows. */
    now += 20u * 600000u;
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
    CHECK(home_do("water plan 5500"));
    (void)hear_all();
}

/* What a boost can say, right and wrong. */
static void water_boost_words(uint16_t water) {
    enum { NONE, ZERO, REST, WARM, NULLS, TANK, LONG, TEXT, SHOT, CASES };
    static const unsigned want[CASES] = {MT_S_INVALID_COMMAND,
                                         MT_S_CONSTRAINT,
                                         0,
                                         MT_S_CONSTRAINT,
                                         0,
                                         MT_S_INVALID_COMMAND,
                                         0,
                                         MT_S_INVALID_COMMAND,
                                         MT_S_INVALID_COMMAND};
    for (unsigned k = 0; k < CASES; k++) {
        struct mt_writer w = start_fields();
        mt_put_start(&w, 0, MT_STRUCT);
        if (k == TEXT) {
            mt_put_string(&w, 0, "60");
        } else if (k != NONE) {
            mt_put_uint(&w, 0, k == ZERO ? 0u : k == LONG ? UINT32_MAX : 60u);
        }
        if (k == REST) {
            mt_put_bool(&w, 1, true);
            mt_put_bool(&w, 2, true);
            mt_put_int(&w, 3, 5500);
        } else if (k == SHOT) {
            mt_put_uint(&w, 1, 1);
        } else if (k == WARM) {
            mt_put_int(&w, 3, 6000);
        } else if (k == NULLS) {
            mt_put_null(&w, 3);
        } else if (k == TANK) {
            mt_put_uint(&w, 4, 50);
        }
        mt_put_end(&w);
        CHECK_EQ(command_at(water, BOOST, 0, fields_of, w.n).status, want[k]);
        CHECK(water_shows(water, true, want[k] == 0u, WATER_PLAN));
        CHECK_EQ(boost_stop(water), 0);
    }
    CHECK_EQ(command_at(water, BOOST, 0, NULL, 0).status, MT_S_INVALID_COMMAND);
    CHECK_EQ(command_at(water, BOOST, 2, NULL, 0).status, MT_S_NO_COMMAND);
    CHECK_EQ(command_at(water, MODES, 0, NULL, 0).status, MT_S_INVALID_COMMAND);
    /* A report that came amid these was not acknowledged. */
    now += 600000u;
    CHECK(connect(true) && subscribe(60) != 0u);
    (void)hear_all();
}

static void test_hot_water(void) {
    CHECK(home_do("water off") && hear_all() > 20);
    look();
    uint16_t water = named("Hot water");
    CHECK(water != 0u && parts_n() == 5);
    /* What each is, beside its name. */
    CHECK(read_all(water, ABOUT, 3) == 1 && strcmp(fact(water, ABOUT, 3)->text, "Hot water") == 0);
    CHECK(read_all(2, ABOUT, 3) == 1 && strcmp(fact(2, ABOUT, 3)->text, "Zone") == 0);
    facts_n = 0;
    CHECK(read_all(water, MT_ANY, MT_ANY) > 20u);
    CHECK_EQ(fact(water, 0x1D, 0)->items, 2);
    CHECK(is_now(water, ABOUT, 0x11) == 1 && fact(water, MODES, 0)->items == 3u);
    CHECK_EQ(boost(2, 60), MT_S_NO_CLUSTER);
    water_by_hand(water);
    water_by_target(water);
    water_boost_at(water);
    water_loses_mode(water);
    water_by_schedule(water);
    water_boost_goes_back(water);
    water_boost_ends(water);
    water_boost_words(water);
    CHECK(home_do("water plan 0") && home_do("water on") && hear_all() > 0);
    struct mt_rule was       = mt_rules[0][0];
    mt_rules[0][0].privilege = MT_OPERATE;
    CHECK_EQ(mode(water, WATER_MANUAL), 0);
    CHECK_EQ(boost(water, 60), MT_S_DENIED); /* the standard asks more for these */
    CHECK_EQ(turn(water, false), MT_S_DENIED);
    mt_rules[0][0].privilege = MT_VIEW;
    CHECK_EQ(command_at(water, MODES, 0, NULL, 0).status, MT_S_DENIED);
    mt_rules[0][0] = was;
    (void)hear_all();
    CHECK_EQ(write_name(water, "Cylinder"), 0);
    CHECK(strcmp(bridge_hot_water_name_get(), "Cylinder") == 0);
    CHECK_EQ(hear(1000), 2); /* with it goes whether it can be reached */
    CHECK_EQ(write_name(water, ""), MT_S_CONSTRAINT);
    CHECK_EQ(write_name(water, "Cylinder"), 0);
    CHECK_EQ(hear(1000), -1);
    CHECK_EQ(read_all(water, ABOUT, 5), 1);
    CHECK(strcmp(fact(water, ABOUT, 5)->text, "Cylinder") == 0);
    /* It goes by the receiver that switches it, which is not shown itself. */
    CHECK(home_do("tank 40") && home_do("heard 40"));
    (void)hear_all();
    CHECK(home_do("quiet 40") && hear(1000) > 0);
    CHECK_EQ(is_now(water, ABOUT, 0x11), 0);
    (void)hear_all();
    look();
    CHECK(is_now(water, ABOUT, 0x11) == 0 && is_now(2, ABOUT, 0x11) == 1);
    CHECK(home_do("heard 40") && hear(1000) > 0);
    CHECK_EQ(is_now(water, ABOUT, 0x11), 1);
    (void)hear_all();
    /* A zone that is gone has the number 0, which is the hot water's: an app
     * that still knows the zone does not reach it. */
    CHECK(home_do("zone 3 Study") && home_do("plan 3 1900") && home_do("wall 3 3")
          && hear_all() > 40);
    look();
    uint16_t study = named("Study");
    CHECK(study != 0u && home_do("water on") && hear_all() == 0);
    unsigned n = home_sent;
    CHECK(home_do("gone 3"));
    CHECK_EQ(preset(study, "schedule"), MT_S_NO_ENDPOINT);
    CHECK_EQ(preset(study, NULL), MT_S_NO_ENDPOINT);
    CHECK_EQ(write_int(study, THERMOSTAT, TARGET, 2000), MT_S_NO_ENDPOINT);
    CHECK_EQ(write_uint(study, THERMOSTAT, MODE, 0), MT_S_NO_ENDPOINT);
    CHECK(home_sent == n && bridge_hot_water_get()->on);
    (void)hear_all();
    /* The home has none, then the same one again. */
    CHECK(home_do("water none") && hear_all() > 0);
    CHECK_EQ(turn(water, true), MT_S_NO_ENDPOINT);
    CHECK(home_do("water off") && hear_all() > 20);
    look();
    CHECK_EQ(named("Cylinder"), water);
}

/* All that a home can have: 16 zones, 64 devices less the one that no line can
 * name, and hot water. An app reads it and is told of a change. */
static void test_full_home(void) {
    char line[40];
    for (unsigned i = 1; i <= 16u; i++) {
        snprintf(line, sizeof line, "zone %u Zone number %u", i, i);
        CHECK(home_do(line));
    }
    for (unsigned i = 1; i < BRIDGE_DEVICES_MAX; i++) {
        snprintf(
            line, sizeof line, "%s %u %u", i <= 16u ? "wall" : "valve", i, (i - 1u) % 16u + 1u);
        CHECK(home_do(line));
        snprintf(line, sizeof line, "serial %u VA%010u", i, i * 7919u);
        CHECK(home_do(line));
        snprintf(line, sizeof line, "temp %u %u", i, 1500u + i);
        CHECK(home_do(line));
    }
    CHECK(connect(true));
    news.n  = 0; /* what the connection before was still told */
    facts_n = 0;
    CHECK(subscribe(60) != 0u);
    CHECK(facts_n > 80u * 40u && first_count > facts_n); /* a list is told by its items */
    CHECK_EQ(fact(1, 0x1D, 3)->items, 80);
    CHECK_EQ(fact(0, 0x1D, 3)->items, 81);
    uint16_t last = named("Zone number 15 TRV 3");
    CHECK(last != 0u && is_now(last, TEMPERATURE, 0) == 1563);
    unsigned same = 0;
    for (unsigned i = 0; i < facts_n; i++) { /* each has a name and a text of its own */
        for (unsigned k = 0; k < i && facts[i].cluster == ABOUT; k++) {
            same += facts[k].cluster == ABOUT && facts[k].attribute == facts[i].attribute
                    && (facts[i].attribute == 5u || facts[i].attribute == 0x12u)
                    && strcmp(facts[i].text, facts[k].text) == 0;
        }
    }
    CHECK_EQ(same, 0);
    (void)hear_all();
    CHECK(home_do("temp 63 2222"));
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(is_now(last, TEMPERATURE, 0), 2222);
    for (unsigned i = 1; i <= 16u; i++) {
        snprintf(line, sizeof line, "gone %u", i);
        CHECK(home_do(line));
    }
    CHECK(home_do("water none") && hear_all() > 0);
    CHECK_EQ(parts_n(), 0);
}

/* Messages of a zone that are changed at random. */
static void test_zones_nonsense(void) {
    static const uint8_t set[] = {0x15, 0x28, 0x00, 0x28, 0x01, 0x36, 0x02, 0x15, 0x37, 0x01, 0x24,
                                  0x02, 0x02, 0x25, 0x03, 0x01, 0x02, 0x24, 0x04, 0x12, 0x18, 0x21,
                                  0x02, 0xD0, 0x07, 0x18, 0x18, 0x28, 0x03, 0x24, 0xff, 0x0c, 0x18};
    static const uint8_t ask[] = {0x15, 0x28, 0x00, 0x24, 0x01, 0x00, 0x24, 0x02,
                                  0x3c, 0x36, 0x03, 0x17, 0x25, 0x03, 0x01, 0x02,
                                  0x18, 0x18, 0x28, 0x07, 0x24, 0xff, 0x0c, 0x18};
    static const uint8_t resume[] = {
        0x15, 0x28, 0x00, 0x28, 0x01, 0x36, 0x02, 0x15, 0x37, 0x00, 0x24, 0x00, 0x02, 0x25,
        0x01, 0x01, 0x02, 0x24, 0x02, 0x06, 0x18, 0x35, 0x01, 0x30, 0x00, 0x08, 's',  'c',
        'h',  'e',  'd',  'u',  'l',  'e',  0x18, 0x18, 0x18, 0x24, 0xff, 0x0c, 0x18};
    const struct {
        const uint8_t *p;
        size_t         n;
        uint8_t        op;
    } of[] = {{set, sizeof set, 6}, {ask, sizeof ask, 3}, {resume, sizeof resume, 8}};
    uint8_t m[80];
    for (unsigned i = 0; i < 6000u; i++) {
        unsigned k = dice(3);
        size_t   n = of[k].n, op;
        memcpy(m, of[k].p, n);
        for (unsigned j = dice(3); j > 0u; j--) {
            m[dice((uint32_t)n)] = (uint8_t)dice(256);
        }
        n -= dice(4) == 0u ? dice((uint32_t)n) : 0u;
        if (dice(8) == 0u) {
            (void)home_do(dice(2) != 0u ? "zone 7 Loft" : "gone 7");
        }
        const uint8_t *p = say(true, true, 1, of[k].op, m, n, &op);
        while (p != NULL && op == 5u && dice(8) != 0u) {
            p = say(true, false, 1, 1, all_right, sizeof all_right, &op);
        }
        if (p != NULL) {
            thanks(true);
        }
        if (news.n != 0u && dice(4) != 0u) {
            n = dice(sizeof all_right + 1u);
            answer_news((uint8_t)(dice(4) == 0u ? dice(12) : 1u), all_right, n);
        }
        news.n = 0;
        for (unsigned z = 0; z < BRIDGE_ZONES_MAX; z++) {
            const struct bridge_zone *r = bridge_zone_slot_get(z);
            CHECK(!r->used || (r->target_c100 >= 500 && r->target_c100 <= 2500));
        }
    }
    CHECK(connect(true));
    (void)home_do("gone 7");
    now += 200000;
    settle();
    now += 40000;
    settle();
    news.n = 0;
    CHECK_EQ(read_all(2, THERMOSTAT, 0), 1);
}

/* The network loses one message of five: the app still ends up with what the
 * home has. */
static void test_told_lossy(void) {
    lose        = 5;
    uint32_t id = 0;
    for (unsigned i = 0; i < 10u && id == 0u; i++) {
        id = connect(true) ? subscribe(60) : 0u;
    }
    CHECK(id != 0u);
    long     known = 0;
    unsigned again = 0;
    for (unsigned i = 0; i < 60u; i++) {
        char line[40];
        int  t = 1500 + (int)dice(1000);
        snprintf(line, sizeof line, "temp 1 %d", t);
        CHECK(home_do(line));
        for (unsigned k = 0; k < 8u && known != t; k++) {
            if (hear(8000) >= 0 && fact(2, THERMOSTAT, 0) != NULL) {
                known = is_now(2, THERMOSTAT, 0);
            }
        }
        if (known != t) { /* too much was lost: the app asks anew, as it would */
            CHECK(subscribe(60) != 0u);
            known = is_now(2, THERMOSTAT, 0);
            again++;
        }
        CHECK_EQ(known, t);
    }
    CHECK(again < 12u);
    lose = 0;
}

/* A question over mDNS: to one that asks from a port of its own, and to all. */
static void test_mdns(void) {
    static const uint8_t ask[] = {0,   7,   0,   0,   0,   1,   0,   0,   0, 0,   0,   0,
                                  7,   '_', 'm', 'a', 't', 't', 'e', 'r', 4, '_', 't', 'c',
                                  'p', 5,   'l', 'O', 'c', 'a', 'l', 0,   0, 12,  0,   1};
    told.n                     = 0;
    matter_mdns_receive(&us, ask, sizeof ask);
    settle();
    CHECK(told.n > 100u && told.p[0] == 0u && told.p[1] == 7u && told.p[7] == 5u);
    CHECK(memmem(told.p, told.n, "\x08SII=1000", 9) != NULL);
    CHECK(memmem(told.p, told.n, "\x08SAI=1000", 9) != NULL);
    struct matter_addr all = us;
    all.port               = MATTER_PORT_MDNS;
    told.n                 = 0;
    matter_mdns_receive(&all, ask, sizeof ask);
    CHECK_EQ(told.n, 0);
    now += 130;
    settle();
    CHECK(told.n > 100u && told.p[1] == 0u);
    told.n = 0;
    uint8_t other[sizeof ask];
    memcpy(other, ask, sizeof ask);
    other[14] = 'k';
    matter_mdns_receive(&us, other, sizeof other);
    settle();
    CHECK_EQ(told.n, 0);
}

/* --- Over a restart ----------------------------------------------------------- */
/* The variables of the whole stack (tests/host/Makefile), as they were before it
 * began. What the framework and the storage hold stays. */
extern uint8_t  __start_mt_zero[], __stop_mt_zero[], __start_mt_data[], __stop_mt_data[];
static uint8_t *pristine;
/* Not memcpy(): the sanitizer's own space between two variables is in it. */
__attribute__((no_sanitize("address"), noinline)) static void
copy(volatile uint8_t *to, const volatile uint8_t *from, size_t n) {
    while (n-- > 0u) {
        *to++ = *from++;
    }
}
static void remember(void) {
    size_t zero = (size_t)(__stop_mt_zero - __start_mt_zero),
           data = (size_t)(__stop_mt_data - __start_mt_data);
    pristine    = malloc(zero + data);
    copy(pristine, __start_mt_zero, zero);
    copy(pristine + zero, __start_mt_data, data);
}
static void restart(void) {
    size_t zero = (size_t)(__stop_mt_zero - __start_mt_zero);
    copy(__start_mt_zero, pristine, zero);
    copy(__start_mt_data, pristine + zero, (size_t)(__stop_mt_data - __start_mt_data));
    calls  = 0;
    news.n = 0;
    now += 5000;
    home_restart();
    CHECK(!matter_is_ready() && matter_apps_count() == 0u);
    matter_init(now);
    settle();
}

static unsigned records_of(unsigned a) {
    return (records[a][0].n != 0u) + (records[a][1].n != 0u) + (records[a][2].n != 0u);
}

/* Several apps and connections. The one that is `app` is number `crowd_at`. */
static struct {
    struct app app;
    uint8_t    pub[MT_POINT];
} crowd[20];
static unsigned crowd_at;
static void     be(unsigned i) {
    crowd[crowd_at].app = app;
    memcpy(crowd[crowd_at].pub, csr_pub, MT_POINT);
    crowd_at = i;
    app      = crowd[i].app;
    memcpy(csr_pub, crowd[i].pub, MT_POINT);
}

/* The rule that this app has everything, or something less. */
static void put_rule(struct mt_writer *w, int tag, unsigned may, uint64_t who, unsigned targets) {
    mt_put_start(w, tag, MT_STRUCT);
    mt_put_uint(w, 1, may);
    mt_put_uint(w, 2, 2);
    mt_put_start(w, 3, MT_ARRAY);
    mt_put_uint(w, MT_ANON, who);
    mt_put_end(w);
    if (targets == 0u) {
        mt_put_null(w, 4);
    } else {
        mt_put_start(w, 4, MT_ARRAY);
        for (unsigned i = 0; i < targets; i++) {
            mt_put_start(w, MT_ANON, MT_STRUCT);
            mt_put_null(w, 0);
            mt_put_uint(w, 1, 2u + i);
            mt_put_null(w, 2);
            mt_put_end(w);
        }
        mt_put_end(w);
    }
    mt_put_uint(w, 254, 1);
    mt_put_end(w);
}
static uint8_t  rules_buf[600];
static unsigned write_rules(unsigned n, unsigned may, uint64_t who, unsigned targets) {
    struct mt_writer w;
    mt_writer_init(&w, rules_buf, sizeof rules_buf);
    mt_put_start(&w, 2, MT_ARRAY);
    for (unsigned i = 0; i < n; i++) {
        put_rule(
            &w, MT_ANON, i == 0u ? MT_ADMIN : may, i == 0u ? OURS : who, i == 0u ? 0 : targets);
    }
    mt_put_end(&w);
    CHECK(!w.full);
    return write_raw(0, 0x1F, 0, &w);
}

static unsigned rules_count(unsigned a) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_RULES; i++) {
        n += mt_rules[a][i].privilege != 0u;
    }
    return n;
}

static int label(const char *s) {
    uint8_t          m[40];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_string(&w, 0, s);
    return result(command(0x3E, 9, m, w.n));
}

static void home_first(void) {
    home_reset();
    CHECK(home_do("zone 1 Lounge") && home_do("valve 1 1") && home_do("serial 1 VA0123456789")
          && home_do("temp 1 2000") && home_do("zone 2 Kitchen") && home_do("wall 2 2")
          && home_do("serial 2 RU0123456780") && home_do("valve 3 1")
          && home_do("serial 3 VA0123456781") && home_do("water on"));
}
static void start_anew(void) {
    memset(records, 0, sizeof records);
    home_first();
    restart();
    CHECK_EQ(matter_apps_count(), 0);
}

static void test_restart(void) {
    struct mt_place was[MT_PLACES];
    start_anew();
    window_open();
    pair_and_connect();
    CHECK_EQ(records_of(0), 3);
    CHECK_EQ(label("Home"), 0);
    CHECK_EQ(write_rules(3, MT_OPERATE, 0x77, 2), 0);
    CHECK_EQ(rules_count(0), 3);
    CHECK(read_all(1, 0x1D, 3) != 0u);
    unsigned zones = fact(1, 0x1D, 3)->items;
    CHECK_EQ(zones, 6); /* two zones, three devices and the hot water */
    struct mt_app  a        = mt_apps[0];
    struct mt_rule rules[4] = {{.privilege = 0}};
    memcpy(rules, mt_rules[0], sizeof rules);
    memcpy(was, mt_places, sizeof was);
    /* The devices are known a moment after the start. Until then an app gets no
     * answer: without them it would forget them. */
    home_unknown = true;
    restart();
    CHECK(matter_is_ready() && matter_apps_count() == 1u && !matter_window_is_open());
    CHECK(memcmp(&a, &mt_apps[0], sizeof a) == 0);
    CHECK(memcmp(rules, mt_rules[0], sizeof rules) == 0);
    unsigned n = sent_count;
    (void)matter_receive(&us, message, 60);
    settle();
    CHECK_EQ(sent_count, n);
    CHECK_EQ(matter_next_ms(now), 10);
    home_unknown = false;
    settle();
    CHECK(memcmp(was, mt_places, sizeof was) == 0);
    CHECK(connect(true));
    CHECK(read_all(1, 0x1D, 3) != 0u);
    CHECK_EQ(fact(1, 0x1D, 3)->items, zones);
    CHECK(read_all(0, 0x3E, MT_ANY) > 10u); /* its certificates among them */
    /* A bridge that lost its radio network: the wait ends, nothing is forgotten,
     * and its zones and devices are the same once they are there again. */
    home_unknown = true;
    restart();
    now += 11000;
    settle();
    CHECK(connect(true));
    CHECK(read_all(1, 0x1D, 3) != 0u);
    CHECK_EQ(fact(1, 0x1D, 3)->items, 3);
    home_unknown = false;
    now += 1000;
    settle();
    CHECK(read_all(1, 0x1D, 3) != 0u);
    CHECK_EQ(fact(1, 0x1D, 3)->items, zones);
    CHECK(memcmp(was, mt_places, sizeof was) == 0);
    /* The power fails in a boost: it goes on, once the hot water has spoken, and then ends. */
    look();
    uint16_t water = named("Hot water");
    CHECK(home_do("water plan off") && boost(water, 600) == 0u);
    now += 3000;
    settle();
    CHECK(water_shows(water, true, true, WATER_PLAN));
    home_unknown = true;
    restart();
    CHECK(bridge_hot_water_get()->on);
    home_unknown = false;
    now += 2000;
    settle();
    CHECK(connect(true) && water_shows(water, true, true, WATER_PLAN));
    water_waits(600);
    CHECK(water_shows(water, false, false, WATER_PLAN));
    /* It can be stopped before the hot water has spoken. */
    CHECK_EQ(boost(water, 600), 0);
    water_waits(3);
    home_unknown = true;
    restart();
    CHECK(connect(true) && boost_stop(water) == 0u);
    home_unknown = false;
    water_waits(3);
    CHECK(water_shows(water, false, false, WATER_PLAN) && !boost_there());
    /* It was off by hand, which the flash has too. Its time runs out in the power cut. */
    CHECK(home_do("water plan 5500") && mode(water, WATER_OFF) == 0u && boost(water, 60) == 0u);
    now += 3000;
    settle();
    home_unknown = true;
    now += 100000;
    restart();
    home_unknown = false;
    CHECK(connect(true));
    water_waits(3);
    CHECK(water_shows(water, false, false, WATER_OFF));
    CHECK(home_do("water plan off"));
    CHECK(subscribe(60) != 0u);
    water_waits(10);
    CHECK(!boost_there());
    /* After a start the framework has it as off until its device has spoken. An app that turns
     * it off then is not told that it is done. */
    CHECK(home_do("water on"));
    settle();
    home_unknown = true;
    restart();
    CHECK(home_do("water seems off"));
    now += 11000;
    settle();
    home_refuse = true; /* as it knows no owner yet */
    CHECK(connect(true));
    CHECK_EQ(turn(water, false), MT_S_FAILURE);
    CHECK_EQ(boost(water, 60), MT_S_FAILURE);
    home_refuse = home_unknown = false;
    CHECK(home_do("water seems on"));
    CHECK_EQ(turn(water, false), 0);
    CHECK(!bridge_hot_water_get()->on);
    restart(); /* and the next has none to end */
    CHECK(home_do("water on"));
    now += 2000;
    settle();
    CHECK(bridge_hot_water_get()->on && connect(true));
    /* What is new gets an endpoint that nothing had, also right after a start, and
     * so does what comes in place of something that left. */
    uint16_t last = 0;
    for (unsigned i = 0; i < 4u; i++) {
        for (unsigned k = 0; k < MT_PLACES; k++) {
            last = mt_places[k].endpoint > last ? mt_places[k].endpoint : last;
        }
        CHECK(home_do("leave 3") && home_do("gone 2"));
        settle();
        CHECK(home_do("valve 3 1") && home_do("serial 3 VA0123456700") && home_do("zone 2 Study"));
        settle();
        CHECK(mt_places[1].endpoint > last && mt_places[MT_ZONES + 3u].endpoint > last);
        memcpy(was, mt_places, sizeof was);
        restart();
        CHECK(memcmp(was, mt_places, sizeof was) == 0);
    }
    /* A second time a removed app is not there either, and a new one has another
     * number. */
    CHECK(connect(true));
    remove_app();
    CHECK_EQ(records_of(0), 0);
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK(!connect(true));
    window_open();
    pair_and_connect();
    CHECK_EQ(mt_apps[0].index, a.index + 1);
}

/* The power goes after so many records were written or removed: `budget`. */
static uint16_t newest_endpoint(void) {
    uint16_t e = 0;
    for (unsigned i = 0; i < MT_PLACES; i++) {
        e = mt_places[i].endpoint > e ? mt_places[i].endpoint : e;
    }
    return e;
}

static void test_power_cut(void) {
    unsigned whole = 0, none = 0;
    /* An app may have seen a new zone before the table with it was written. The
     * number of that zone is not given to another one after the power cut. */
    start_anew();
    uint16_t old = newest_endpoint();
    budget       = 0;
    CHECK(home_do("zone 3 Study"));
    settle();
    uint16_t seen = newest_endpoint();
    CHECK(seen > old);
    CHECK(home_do("gone 3") && home_do("zone 4 Attic"));
    budget = UINT32_MAX;
    restart();
    CHECK(newest_endpoint() > seen);
    /* What an app says of itself before its pairing is finished is not kept
     * without the rest. */
    start_anew();
    window_open();
    new_app();
    CHECK(pase(code_of(code_text)) && arm(60) == 0 && attest_and_request()
          && result(certificates_give(true)) == 0 && connect(true));
    CHECK_EQ(label("Early"), 0);
    now += 100;
    settle();
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK_EQ(records_of(0), 0);
    for (unsigned k = 0; k < 9u; k++) {
        start_anew();
        busy   = 2;
        budget = k;
        CHECK(matter_window_open(now, 900, code_text, qr_text));
        settle();
        new_app();
        bool done = false;
        if (pase(code_of(code_text)) && arm(60) == 0 && attest_and_request()
            && result(certificates_give(true)) == 0 && connect(true)) {
            done = result(command(0x30, 4, NULL, 0)) == 0;
        }
        budget = UINT32_MAX;
        busy   = 0;
        restart();
        settle();
        if (matter_apps_count() == 0u) {
            CHECK(!done); /* it was not told that it is paired */
            CHECK_EQ(records_of(0), 0);
            none++;
        } else {
            CHECK(connect(true));
            CHECK_EQ(rules_count(0), 1);
            CHECK_EQ(records_of(0), 3);
            whole++;
        }
    }
    CHECK(whole > 1u && none > 2u);
    /* While it writes its rules: the old ones or the new ones. */
    unsigned news_ones = 0;
    for (unsigned k = 0; k < 3u; k++) {
        CHECK(connect(true));
        CHECK_EQ(write_rules(2, MT_VIEW, 0x50, 0), 0);
        busy         = 2;
        budget       = k;
        unsigned got = write_rules(4, MT_VIEW, 0x50, 1);
        budget       = UINT32_MAX;
        busy         = 0;
        restart();
        CHECK(rules_count(0) == 4u || (rules_count(0) == 2u && got != 0u));
        news_ones += rules_count(0) == 4u;
    }
    CHECK_EQ(news_ones, 2);
    /* While it removes itself: once it has its answer, it is gone for good. */
    for (unsigned k = 0; k < 4u; k++) {
        uint8_t          m[8];
        struct mt_writer w;
        if (matter_apps_count() == 0u) {
            window_open();
            pair_and_connect();
        }
        CHECK(connect(true));
        CHECK_EQ(read_all(0, 0x3E, 5), 1);
        mt_writer_init(&w, m, sizeof m);
        mt_put_uint(&w, 0, last_value);
        busy     = 2;
        budget   = k;
        int gone = result(command(0x3E, 10, m, w.n));
        now += 3000;
        settle();
        budget = UINT32_MAX;
        busy   = 0;
        restart();
        CHECK_EQ(gone, k == 0u ? -1 : 0);
        CHECK_EQ(matter_apps_count(), k == 0u);
        CHECK_EQ(records_of(0), k == 0u ? 3 : 0);
    }
}

/* After an update that replaced another protocol's image, the records say "not yet" until the
 * update is confirmed, for minutes. It waits, and is not a bridge without apps meanwhile. */
static void wait_for_records(void) {
    static const uint8_t ask[] = {0,   7,   0,   0,   0,   1,   0,   0,   0, 0,   0,   0,
                                  7,   '_', 'm', 'a', 't', 't', 'e', 'r', 4, '_', 't', 'c',
                                  'p', 5,   'l', 'o', 'c', 'a', 'l', 0,   0, 12,  0,   1};
    char                 code[MATTER_CODE_MAX];
    busy = UINT32_MAX;
    restart();
    told.n                              = 0;
    const unsigned            before    = sent_count;
    const uint32_t            from      = now;
    const struct bridge_apps *apps      = bridge_apps_get();
    char                      shown[16] = "x";
    while (now - from < 12u * 60000u) {
        CHECK(!matter_poll(now)); /* the other tasks have their turn */
        const uint32_t next = matter_next_ms(now);
        CHECK(next > 0u && next <= 1000u);
        now += next;
        if ((now - from) % 60000u < next) {
            CHECK(!matter_is_ready());
            CHECK_EQ(apps->window_open(), BRIDGE_BUSY);
            CHECK_EQ(apps->window_get(shown), 0);
            CHECK(shown[0] == '\0');
            CHECK(!matter_window_open(now, 900, code, NULL) && !matter_window_is_open());
            matter_mdns_receive(&us, ask, sizeof ask);
            matter_address_changed();
        }
    }
    CHECK(!connect(true));
    CHECK_EQ(sent_count, before);
    CHECK_EQ(told.n, 0);
    busy  = 0;
    calls = 0;
    settle();
    CHECK(matter_is_ready());
}
static void test_records_wait(void) {
    start_anew();
    window_open();
    pair_and_connect();
    now += 6000;
    settle();
    CHECK_EQ(records_of(0), 3);
    wait_for_records();
    CHECK_EQ(records_of(0), 3); /* nothing was removed */
    CHECK_EQ(matter_apps_count(), 1);
    CHECK(connect(true));
    /* With none, the first app can pair as soon as they answer. */
    start_anew();
    wait_for_records();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK(!matter_window_is_open());
    window_open();
    pair_and_connect();
    now += 6000;
    settle();
    restart();
    CHECK_EQ(matter_apps_count(), 1);
    start_anew();
}

/* Storage that fails is asked again, and an app is not told that all is well. */
static void test_storage_fails(void) {
    start_anew();
    window_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK(connect(true));
    broken = true;
    CHECK_EQ(command(0x30, 4, NULL, 0).status, MT_S_FAILURE);
    broken = false;
    now += 6000;
    settle();
    CHECK_EQ(records_of(0), 2); /* it is not kept behind the app's back */
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    CHECK_EQ(records_of(0), 3);
    broken = true;
    CHECK_EQ(command(0x3E, 9, (const uint8_t *)"\x2C\x00\x01X", 4).status, MT_S_FAILURE);
    CHECK_EQ(write_rules(2, MT_VIEW, 5, 0), 0x1000u + MT_S_FAILURE);
    CHECK_EQ(read_all(0, 0x3E, 5), 1);
    uint8_t          m[8];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, last_value);
    CHECK_EQ(command(0x3E, 10, m, w.n).status, MT_S_FAILURE);
    CHECK_EQ(matter_apps_count(), 1);
    broken = false;
    now += 6000;
    settle();
    restart();
    CHECK(strcmp(mt_apps[0].label, "X") == 0 && rules_count(0) == 2u);
    /* At a start that cannot read, nothing is removed. */
    broken = true;
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    broken = false;
    restart();
    CHECK_EQ(matter_apps_count(), 1);
    /* A record that is not one of ours is no app. */
    records[0][0].p[0] ^= 0x40u;
    restart();
    CHECK_EQ(matter_apps_count() + records_of(0), 0);
}

/* --- Rules ---------------------------------------------------------------------- */
/* Several parts in one message: the whole list first if `all`, then so many more. */
static uint8_t  many[MATTER_MTU];
static unsigned write_parts(bool first, bool all, unsigned n, unsigned may, bool more) {
    struct mt_writer w;
    struct mt_reader r, list, one, st;
    size_t           op;
    unsigned         bad = 0;
    mt_writer_init(&w, many, 1100);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_bool(&w, 1, false);
    mt_put_start(&w, 2, MT_ARRAY);
    for (unsigned i = all ? 0u : 1u; i <= n; i++) {
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_start(&w, 1, MT_LIST);
        mt_put_uint(&w, 2, 0);
        mt_put_uint(&w, 3, 0x1F);
        mt_put_uint(&w, 4, 0);
        if (i != 0u) {
            mt_put_null(&w, 5);
        }
        mt_put_end(&w);
        if (i == 0u) {
            mt_put_start(&w, 2, MT_ARRAY);
            mt_put_end(&w);
        } else {
            put_rule(&w, 2, may, OURS, 0);
        }
        mt_put_end(&w);
    }
    mt_put_end(&w);
    mt_put_bool(&w, 3, more);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    const uint8_t *p = say(true, first, 1, 6, many, w.n, &op);
    if (p == NULL || op != 7u || !mt_open(&r, p, message_n, MT_STRUCT) || !mt_next(&r)
        || !mt_enter(&r, &list)) {
        thanks(true);
        return 0xFFFF;
    }
    while (mt_next(&list)) {
        CHECK(mt_enter(&list, &one) && mt_next(&one) && mt_next(&one) && mt_enter(&one, &st)
              && mt_next(&st));
        bad = st.value != 0u ? (unsigned)st.value : bad;
    }
    if (!more) {
        thanks(true);
    }
    return bad;
}

static void test_rules_written(void) {
    start_anew();
    window_open();
    pair_and_connect();
    /* As the official controller does it: emptied, then rule by rule. */
    CHECK_EQ(write_parts(true, true, 2, MT_ADMIN, false), 0);
    CHECK_EQ(rules_count(0), 2);
    /* In several messages, and nothing is in force before the last one. */
    CHECK_EQ(write_parts(true, true, 0, 0, true), 0);
    CHECK_EQ(rules_count(0), 2);
    CHECK_EQ(write_parts(false, false, 3, MT_ADMIN, true), 0);
    CHECK_EQ(rules_count(0), 2);
    CHECK_EQ(write_parts(false, false, 1, MT_ADMIN, false), 0);
    CHECK_EQ(rules_count(0), 4);
    /* One more is one too many, and then all stays as it was. */
    CHECK_EQ(write_parts(true, false, 1, MT_ADMIN, false), MT_S_EXHAUSTED);
    CHECK_EQ(write_parts(true, true, 5, MT_ADMIN, false), MT_S_EXHAUSTED);
    CHECK_EQ(rules_count(0), 4);
    /* Added to those that there are. */
    CHECK_EQ(write_rules(1, 0, 0, 0), 0);
    CHECK_EQ(write_parts(true, false, 1, MT_VIEW, false), 0);
    CHECK_EQ(rules_count(0), 2);
    CHECK_EQ(mt_rules[0][1].privilege, MT_VIEW);
    /* Half a list, and the app is gone: the next one starts anew. */
    CHECK_EQ(write_parts(true, true, 0, 0, true), 0);
    now += 31000;
    settle();
    CHECK_EQ(write_parts(true, false, 1, MT_ADMIN, false), 0);
    CHECK_EQ(rules_count(0), 3);
    /* Another connection waits its turn, and no other list is touched. */
    CHECK_EQ(write_parts(true, true, 0, 0, true), 0);
    struct app first = app;
    CHECK(connect(true));
    CHECK_EQ(write_rules(1, 0, 0, 0), MT_S_BUSY);
    CHECK_EQ(rules_count(0), 3);
    first.plain_ctr = app.plain_ctr;
    app             = first;
    CHECK_EQ(write_parts(false, false, 1, MT_ADMIN, false), 0);
    CHECK_EQ(rules_count(0), 1);
    /* What the standard does not allow. */
    static const struct {
        uint8_t  p[24];
        size_t   n;
        unsigned status;
    } wrong[] = {
#define RULE(may, auth, ...) \
    {0x36, 0x02, 0x15, 0x24, 0x01, may, 0x24, 0x02, auth, __VA_ARGS__, 0x18, 0x18}
        {RULE(6, 2, 0x34, 0x03, 0x34, 0x04), 15, MT_S_CONSTRAINT},       /* no such right */
        {RULE(5, 1, 0x34, 0x03, 0x34, 0x04), 15, MT_S_CONSTRAINT},       /* the setup code */
        {RULE(5, 3, 0x34, 0x03, 0x34, 0x04), 15, MT_S_CONSTRAINT},       /* groups manage */
        {RULE(5, 2, 0x36, 0x03, 0x04, 0x00, 0x18), 16, MT_S_CONSTRAINT}, /* node 0 */
        {RULE(5, 2, 0x34, 0x03, 0x36, 0x04, 0x15, 0x18, 0x18), 18, MT_S_CONSTRAINT}, /* no target */
        {{0x24, 0x02, 0x01}, 3, MT_S_WRONG_TYPE},
    };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        struct mt_writer w = {.p = value, .n = wrong[i].n, .max = sizeof value};
        memcpy(value, wrong[i].p, wrong[i].n);
        CHECK_EQ(write_raw(0, 0x1F, 0, &w), wrong[i].status);
    }
    CHECK_EQ(rules_count(0), 1);
    CHECK_EQ(write_rules(2, MT_VIEW, 1, MT_TARGETS + 1u), MT_S_EXHAUSTED);
    CHECK_EQ(write_uint(0, 0x1F, 2, 1), MT_S_NO_WRITE);
    /* The rules are what counts: a zone to look at, and no more. */
    CHECK_EQ(write_rules(2, MT_OPERATE, 0x77, 1), 0);
    mt_rules[0][0].subjects[0] = 0x99;
    mt_rules[0][1].subjects[0] = OURS;
    CHECK(read_all(2, 0x1D, MT_ANY) != 0u);
    CHECK_EQ(read_all(3, 0x1D, MT_ANY), 0);
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2100), 0);
    CHECK_EQ(write_int(3, THERMOSTAT, TARGET, 2100), MT_S_DENIED);
    CHECK_EQ(write_rules(1, 0, 0, 0), MT_S_DENIED);
}

/* --- A window from an app ---------------------------------------------------------- */
static unsigned      timed_ms; /* 0: the command does not say that it is timed */
static struct answer command_timed(uint32_t cluster, uint32_t id, const uint8_t *p, size_t n) {
    static const uint8_t soon[] = {0x15, 0x25, 0x00, 0x88, 0x13, 0x24, 0xff, 0x0c, 0x18}; /* 5 s */
    size_t               op;
    const uint8_t       *a = say(true, true, 1, 10, soon, sizeof soon, &op);
    CHECK(a != NULL && op == 1u);
    now += timed_ms;
    follows          = true;
    struct answer an = command(cluster, id, p, n);
    follows          = false;
    return an;
}

static uint8_t window_buf[200];
static size_t  window_fields(uint32_t code, unsigned seconds, unsigned verifier, unsigned rounds) {
    uint8_t              v[MT_PRIV + MT_POINT + 1u] = {0}, w1[MT_PRIV];
    static const uint8_t salt[MT_SALT_MAX]          = "Another app's salt, 32 bytes";
    struct mt_writer     w;
    CHECK(mt_spake_secrets(code, salt, sizeof salt, rounds, v, w1)
          && mt_p256_mul_base(w1, v + MT_PRIV));
    mt_writer_init(&w, window_buf, sizeof window_buf);
    mt_put_uint(&w, 0, seconds);
    mt_put_bytes(&w, 1, v, verifier);
    mt_put_uint(&w, 2, 0xABC);
    mt_put_uint(&w, 3, rounds);
    mt_put_bytes(&w, 4, salt, sizeof salt);
    CHECK(!w.full);
    return w.n;
}

/* The app that is connected lets another one pair, which does. */
static void pair_as(uint32_t code) {
    new_app();
    CHECK(pase(code));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK(connect(true));
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
}

static void pair_another(uint32_t code, unsigned as) {
    CHECK_EQ(command_timed(0x3C, 0, window_buf, window_fields(code, 180, 97, 2000)).status, 0);
    CHECK(matter_window_is_open());
    be(as);
    rounds_are = 2000;
    pair_as(code);
    rounds_are = 1000;
    CHECK(!matter_window_is_open());
}

/* While a new app pairs, one that is there already cannot put a step of its own in between. */
static void test_pairing_is_ones_own(void) {
    start_anew();
    crowd_at = 0;
    window_open();
    pair_and_connect();
    CHECK_EQ(command_timed(0x3C, 0, window_buf, window_fields(1234567, 180, 97, 2000)).status, 0);
    be(1);
    rounds_are = 2000;
    new_app();
    CHECK(pase(1234567));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());

    be(0);
    CHECK_EQ(arm(60), 4); /* another is at it */
    uint8_t          nonce[32] = {1};
    struct mt_writer w;
    mt_writer_init(&w, big, sizeof big);
    mt_put_bytes(&w, 0, nonce, sizeof nonce);
    CHECK_EQ(command(0x3E, 4, big, w.n).status, MT_S_NEED_FAILSAFE);
    CHECK_EQ(certificates_give(true).status, MT_S_NEED_FAILSAFE);

    be(1); /* and the pairing goes on with its own key */
    CHECK_EQ(result(certificates_give(true)), 0);
    be(0);
    CHECK_EQ(certificates_give(true).status, MT_S_NEED_FAILSAFE);
    be(1);
    CHECK(connect(true));
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    rounds_are = 1000;
    CHECK_EQ(matter_apps_count(), 2);
}

static void test_window(void) {
    start_anew();
    window_open();
    CHECK(connect(false) == false);
    pair_and_connect();
    size_t n = window_fields(1234567, 180, 97, 1000);
    CHECK_EQ(command(0x3C, 0, window_buf, n).status, MT_S_NEED_TIMED);
    timed_ms = 6000;
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0x1000u + MT_S_TIMEOUT);
    timed_ms = 0;
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, MT_S_FAILURE);
    CHECK_EQ(cluster_status, 4);
    n = window_fields(1234567, 180, 96, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_FAILURE);
    CHECK_EQ(cluster_status, 3);
    n = window_fields(1234567, 180, 98, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_FAILURE);
    n = window_fields(1234567, 180, 97, 999);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_FAILURE);
    n = window_fields(1234567, 179, 97, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_INVALID_COMMAND);
    n = window_fields(1234567, 901, 97, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_INVALID_COMMAND);
    CHECK(!matter_window_is_open());
    CHECK_EQ(read_all(0, 0x3C, 0), 1);
    CHECK_EQ(last_value, 0);
    n      = window_fields(1234567, 180, 97, 1000);
    told.n = 0;
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    CHECK_EQ(told_mode, 2);
    CHECK_EQ(read_all(0, 0x3C, MT_ANY), 8);
    CHECK_EQ(fact(0, 0x3C, 0)->value, 1);
    CHECK_EQ(fact(0, 0x3C, 1)->value, mt_apps[0].index);
    CHECK_EQ(fact(0, 0x3C, 2)->value, 0xFFF1);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, MT_S_FAILURE);
    CHECK_EQ(cluster_status, 2);
    CHECK(!matter_window_open(now, 900, code_text, qr_text)); /* one at a time */
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, 0);
    CHECK(!matter_window_is_open());
    /* It shuts by itself, and with the app that was let in. */
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    now += 181000;
    settle();
    CHECK(!matter_window_is_open());
    /* The owner's own is not told to be an app's. */
    window_open();
    CHECK_EQ(told_mode, 1);
    CHECK_EQ(read_all(0, 0x3C, 0), 1);
    CHECK_EQ(last_value, 0);
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, 0);
    /* Closed while another is half way: nothing of that one stays. */
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    be(1);
    new_app();
    CHECK(pase(1234567));
    CHECK_EQ(arm(60), 0);
    be(0);
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, 0);
    CHECK(!mt_failsafe.armed);
    pair_another(7654321, 1);
    CHECK_EQ(matter_apps_count(), 2);
}

/* --- The apps on the config page ------------------------------------------------------- */
static const struct bridge_apps *page;
static char                      page_code[BRIDGE_APP_CODE_MAX];
static uint32_t                  page_left(void) {
    memset(page_code, 'x', sizeof page_code);
    return page->window_get(page_code);
}
/* The code that shows, as window_open() leaves it: without the dashes. */
static void page_open(void) {
    CHECK_EQ(page->window_open(), BRIDGE_OK);
    CHECK_EQ(page_left(), 900);
    CHECK(page_code[0] == '\0');
    settle();
    CHECK_EQ(page_left(), 900);
    CHECK(strlen(page_code) == 13u && page_code[4] == '-' && page_code[8] == '-');
    memcpy(code_text, page_code, 4);
    memcpy(code_text + 4, page_code + 5, 3);
    memcpy(code_text + 7, page_code + 9, 5);
}
static unsigned page_count(void) {
    struct bridge_app a;
    unsigned          n = 0;
    while (page->get(n, &a)) {
        CHECK(a.id != 0u && memchr(a.name, 0, sizeof a.name) != NULL);
        n++;
    }
    CHECK(!page->get(n + 1u, &a));
    return n;
}
static uint16_t page_id(unsigned i) {
    struct bridge_app a = {0};
    CHECK(page->get(i, &a));
    return a.id;
}

static unsigned sent_then, act_id;
static void     owner_removes(void) {
    acted = page->remove((uint16_t)act_id) == BRIDGE_OK;
    CHECK(acted && page_count() == 0u);
    CHECK_EQ(page->remove((uint16_t)act_id), BRIDGE_NO_APP);
    sent_then = home_sent;
}
static bool was_open;
static void owner_stops(void) {
    was_open = matter_window_is_open();
    page->window_close();
    acted = true;
    CHECK_EQ(page_left(), 0);
}

static void test_page(void) {
    struct bridge_app a;
    start_anew();
    page = bridge_apps_get();
    CHECK(strcmp(page->name, "Matter") == 0);
    CHECK(page_count() == 0u && page_left() == 0u && page_code[0] == '\0');
    page->window_close();
    CHECK(!matter_window_is_open());
    /* The time runs, and then the code is gone. */
    page_open();
    now += 1000;
    settle();
    CHECK_EQ(page_left(), 899);
    now += 898500;
    settle();
    CHECK_EQ(page_left(), 1);
    now += 1000;
    settle();
    CHECK(page_left() == 0u && page_code[0] == '\0' && !matter_window_is_open());
    /* Stopped: the code no longer works, nor does it for whoever has begun with it. */
    page_open();
    page->window_close();
    CHECK(page_left() == 0u);
    settle();
    new_app();
    CHECK(!pase(code_of(code_text)));
    now += 61000;
    settle();
    page_open();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK_EQ(page->window_open(), BRIDGE_BUSY); /* one is pairing */
    CHECK_EQ(page_left(), 900);
    page->window_close();
    settle();
    CHECK(!mt_failsafe.armed);
    /* An app shows once it is done, and by its name. */
    page_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK_EQ(matter_apps_count(), 1);
    CHECK_EQ(page_count(), 0);
    CHECK(connect(true));
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    CHECK(page_left() == 0u && page_code[0] == '\0');
    CHECK_EQ(page_count(), 1);
    CHECK(page->get(0, &a) && a.name[0] == '\0' && a.id == mt_apps[0].index);
    CHECK_EQ(label("12345678901234567890123456789012"), 0);
    CHECK(page->get(0, &a) && strcmp(a.name, "12345678901234567890123456789012") == 0);
    /* A window that an app opens has no code to show. The owner goes before it. */
    size_t n = window_fields(1234567, 180, 97, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    CHECK(page_left() == 0u && page_code[0] == '\0');
    page->window_close();
    settle();
    CHECK(matter_window_is_open());
    page_open();
    CHECK_EQ(mt_window_index(), 0);
    /* An app that sets its own time limit does not lose it as the window stops. */
    CHECK_EQ(arm(60), 0);
    page->window_close();
    settle();
    CHECK(mt_failsafe.armed && !matter_window_is_open());
    CHECK_EQ(arm(0), 0);
    settle();
    /* It goes with the app that opened it, as it could come back with that code. */
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    uint16_t id = page_id(0);
    CHECK_EQ(page->remove((uint16_t)(id + 1u)), BRIDGE_NO_APP);
    CHECK_EQ(page->remove(id), BRIDGE_OK);
    CHECK_EQ(page_count(), 0);
    CHECK_EQ(page->remove(id), BRIDGE_NO_APP);
    unsigned was = home_sent;
    CHECK(write_int(2, THERMOSTAT, TARGET, 2350) != 0u); /* with the bridge between two passes */
    CHECK_EQ(home_sent, was);
    CHECK(!matter_window_is_open());
    CHECK(matter_apps_count() == 0u && records_of(0) == 0u);
    CHECK(!connect(true));
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    /* The next one has another number. */
    page_open();
    pair_and_connect();
    CHECK(page_id(0) != id);
}

/* Whoever is in the middle of pairing or connecting, and has gone quiet, does not
 * keep its place once the owner says no. */
static void test_page_half_way(void) {
    start_anew();
    page_open();
    new_app();
    deaf = true;
    CHECK(!pase(code_of(code_text)));
    deaf = false;
    CHECK(mt_shake.next != 0u);
    page->window_close();
    settle();
    CHECK_EQ(mt_shake.next, 0);
    now += 1000;
    page_open();
    pair_and_connect();
    deaf = true;
    CHECK(!connect(true));
    deaf = false;
    CHECK(mt_shake.next != 0u);
    CHECK_EQ(page->remove(page_id(0)), BRIDGE_OK);
    settle();
    CHECK_EQ(mt_shake.next, 0);
    /* Nor does its time limit keep others from pairing. */
    page_open();
    pair_and_connect();
    CHECK_EQ(arm(60), 0);
    CHECK_EQ(page->remove(page_id(0)), BRIDGE_OK);
    settle();
    CHECK(!mt_failsafe.armed);
    /* An app that closes the window it came in by still finishes. */
    page_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    CHECK(connect(true));
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, 0);
    CHECK(!matter_window_is_open());
    CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    CHECK_EQ(page_count(), 1);
}

/* The owner removes the app at every point of what it does: connecting, setting
 * a target, naming itself. From then on it does nothing, and nothing of it stays. */
static void test_page_remove_any_time(void) {
    unsigned done = 0, early = 0;
    for (unsigned what = 0; what < 3u; what++) {
        start_anew();
        window_open();
        pair_and_connect();
        for (unsigned k = 0;; k++) {
            act_id      = page_id(0);
            acted       = false;
            busy        = 2;
            owner_after = k;
            owner_does  = owner_removes;
            bool ok     = what == 0u   ? connect(true)
                          : what == 1u ? write_int(2, THERMOSTAT, TARGET, 2350) == 0u
                                       : label("Late") == 0;
            bool in     = acted;
            if (!in) {
                owner_does = NULL;
                owner_removes();
            }
            settle();
            acted = false;
            busy  = 0;
            CHECK_EQ(home_sent, sent_then);
            CHECK(matter_apps_count() == 0u && records_of(0) == 0u && mt_shake.next == 0u);
            CHECK(!connect(true));
            CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2450) != 0u, true);
            CHECK_EQ(home_sent, sent_then);
            /* And it leaves the bridge well. */
            page_open();
            pair_and_connect();
            CHECK_EQ(records_of(0), 3);
            done += ok;
            early += !ok;
            if (!in) {
                CHECK(ok);
                break;
            }
        }
    }
    CHECK(done > 3u && early > 10u);
}

/* The owner presses "Stop" at every point of a pairing: the app is there whole,
 * or nothing of it is. */
static void test_page_stop_any_time(void) {
    unsigned whole = 0, none = 0;
    for (unsigned k = 0;; k++) {
        start_anew();
        page_open();
        new_app();
        acted       = false;
        busy        = 2;
        owner_after = k;
        owner_does  = owner_stops;
        bool done   = pase(code_of(code_text)) && arm(60) == 0 && attest_and_request()
                      && result(certificates_give(true)) == 0 && connect(true)
                      && result(command(0x30, 4, NULL, 0)) == 0;
        bool in     = acted;
        owner_does  = NULL;
        acted       = false;
        busy        = 0;
        settle();
        CHECK(!matter_window_is_open() && !mt_failsafe.armed && page_left() == 0u);
        CHECK_EQ(matter_apps_count(), done);
        CHECK(!(in && was_open && done)); /* in time: what has begun is undone too */
        CHECK_EQ(records_of(0), done ? 3 : 0);
        whole += done;
        none += !done;
        if (!in) {
            CHECK(done);
            break;
        }
    }
    CHECK(whole > 0u && none > 20u);
}

/* --- Five apps ----------------------------------------------------------------------- */
static unsigned sessions_of(unsigned a) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        n += mt_sessions[i].state == MT_CASE && mt_sessions[i].app == a;
    }
    return n;
}

/* Every connection hears of a change, whichever it is that the bridge tells next. */
static unsigned all_hear(unsigned connections) {
    unsigned heard = 0;
    for (unsigned t = 0; t < 400u; t++) {
        for (unsigned i = 0; news.n == 0u && last_out_n > 26u && i < connections; i++) {
            be(i); /* only the keys tell whose it is */
            (void)is_news(last_out, last_out_n);
        }
        last_out_n = 0;
        if (news.n != 0u) {
            heard++;
            CHECK(hear(0) == 1);
            t = 0;
        }
        now += 50;
        settle();
    }
    return heard;
}

/* The bridge misses a message as it is busy. The app acknowledges the bridge's
 * own again, and only then repeats its message, which has the older number. */
static void test_overtaken(void) {
    start_anew();
    window_open();
    overtaken = true;
    pair_and_connect();
    overtaken = false;
    /* An app that goes away while it connects does not hold up others for long. */
    deaf = true;
    CHECK(!connect(true));
    deaf = false;
    CHECK(mt_shake.exch != NULL);
    now += 20100;
    settle();
    CHECK(mt_shake.exch == NULL);
    CHECK(connect(true));
}

/* The last word of a new connection is acknowledged just when the bridge has a
 * message to work on: another app can connect all the same. */
static void test_acknowledged_while_busy(void) {
    start_anew();
    window_open();
    pair_and_connect();
    settle();
    ack_late = true;
    CHECK(connect(true));
    CHECK(!ack_late);
    CHECK(mt_shake.exch == NULL);
    unsigned n = sent_count;
    now += 5000;
    settle();
    CHECK_EQ(sent_count, n); /* nothing is said again */

    /* The same for a report: the app says once that it has it. */
    CHECK(subscribe(1000) != 0u);
    static const uint8_t heads[] = {0, 1, 4, 5};
    for (unsigned i = 0; i < sizeof heads; i++) {
        names = heads[i];
        CHECK(home_do((i & 1u) == 0u ? "temp 1 2110" : "temp 1 2230"));
        answer_late = true;
        CHECK(hear(3000) > 0);
        CHECK(!answer_late);
        CHECK(!mt_exch_ours_is_open());
        n = news.count;
        now += 5000;
        settle();
        CHECK_EQ(news.count, n);
        CHECK_EQ(subs_count(), 1);
        /* And for a report that only says that the bridge is there. */
        answer_late = true;
        CHECK_EQ(hear(1100000), 0);
        CHECK(was_quiet && !answer_late);
    }
    names = 0;
}

static void test_five(void) {
    start_anew();
    crowd_at = 0;
    window_open();
    pair_and_connect();
    /* Each new one is let in by the one before. */
    for (unsigned i = 1; i < MT_APPS; i++) {
        pair_another(1111 * i, i);
    }
    CHECK_EQ(matter_apps_count(), 5);
    CHECK_EQ(records_of(4), 3);
    page = bridge_apps_get();
    CHECK_EQ(page_count(), 5);
    CHECK_EQ(page->window_open(), BRIDGE_FULL);
    /* The third goes, and the next one may come at once. */
    uint16_t other = page_id(3);
    CHECK_EQ(page->remove(page_id(2)), BRIDGE_OK);
    CHECK_EQ(page_count(), 4);
    CHECK_EQ(page_id(2), other);
    page_open();
    be(2);
    pair_as(code_of(code_text));
    CHECK_EQ(page_count(), 5);
    CHECK_EQ(records[MT_APPS][0].n, 335);
    /* A sixth has no place, and leaves nothing behind. */
    be(0);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, window_fields(99, 180, 97, 1000)).status, 0);
    be(16);
    new_app();
    CHECK(pase(99));
    CHECK(attest_and_request());
    CHECK_EQ(certificates_give(true).status, MT_S_EXHAUSTED);
    now += 61000;
    settle();
    CHECK_EQ(matter_apps_count(), 5);
    be(0);
    CHECK_EQ(command_timed(0x3C, 2, NULL, 0).status, 0);
    /* All read everything at the same time. Two parts are out, and wait for
     * their apps. A message that cannot be answered until then does not keep
     * those apps from being heard. */
    size_t op;
    for (unsigned i = 0; i < 5u; i++) {
        be(i);
        deaf = i >= 2u;
        CHECK((read_begin(MT_ANY_EP, MT_ANY, MT_ANY, &op) == NULL) == deaf);
    }
    unsigned reads = 0;
    for (unsigned i = 0; i < MT_READS; i++) {
        reads += mt_reads[i].exch != NULL;
    }
    CHECK_EQ(reads, 5);
    struct app a = app;
    CHECK(say(true, true, 1, 2, all_right, 0, &op) == NULL);
    CHECK(mt_rx.n != 0u);
    app = a;
    be(0);
    (void)say(true, false, 1, 1, all_right, sizeof all_right, &op);
    CHECK_EQ(mt_rx.n, 0);
    /* The next place goes to an app that has had no part yet. */
    be(1);
    (void)say(true, false, 1, 1, all_right, sizeof all_right, &op);
    CHECK(!mt_reads[2].ready);
    deaf = false;
    now += 31000; /* they all go away */
    settle();
    /* Three connections each, and a report on each. */
    for (unsigned i = 0; i < 5u; i++) {
        be(i);
        for (unsigned k = 0; k < 3u; k++) {
            a = app;
            be(k * 5u + i);
            app = a;
            memcpy(csr_pub, crowd[i].pub, MT_POINT);
            if (k == 0u) {
                mt_sessions_close((uint8_t)i, NULL);
            }
            CHECK(connect(true));
            CHECK(subscribe_to(true, 0, 1000, 1, 2, THERMOSTAT, 0) != 0u);
        }
    }
    CHECK_EQ(subs_count(), MT_SUBS);
    for (unsigned i = 0; i < 5u; i++) {
        CHECK_EQ(sessions_of(i), 3);
    }
    be(0);
    CHECK(home_do("temp 1 2110"));
    settle();
    CHECK_EQ(all_hear(15), 15);
    /* One that connects again and again takes no other's place. */
    be(15);
    app = crowd[2].app;
    memcpy(csr_pub, crowd[2].pub, MT_POINT);
    for (unsigned i = 0; i < 12u; i++) {
        CHECK(connect(true));
        now += 10;
    }
    for (unsigned i = 0; i < 5u; i++) {
        CHECK_EQ(sessions_of(i), i == 2u ? 4 : 3);
    }
    /* There is always one place for pairing. */
    mt_app_remove(4);
    settle();
    CHECK(connect(true) && connect(true) && connect(true) && sessions_of(2) == 7u);
    /* One of another app is used least, and still stays. */
    uint8_t idle = 0;
    while (mt_sessions[idle].app != 0u) {
        idle++;
    }
    mt_subs_end(idle);
    be(3);
    CHECK(connect(true));        /* one more than three, while there is room */
    CHECK_EQ(sessions_of(3), 4); /* and the app that has most gives one back */
    CHECK_EQ(sessions_of(2), 6);
    CHECK_EQ(sessions_of(0), 3);
    window_open();
    be(17);
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(sessions_of(0) + sessions_of(1), 6);
    now += 61000;
    settle();
    matter_window_close();
    settle();
    /* All of them are there after a restart, each with its own. */
    be(0);
    CHECK_EQ(label("One"), 0);
    be(1);
    CHECK_EQ(label("One"), 10);
    CHECK_EQ(label("Two"), 0);
    be(3);
    CHECK_EQ(write_rules(3, MT_VIEW, 0x31, 0), 0);
    restart();
    CHECK_EQ(matter_apps_count(), 4);
    for (unsigned i = 0; i < 4u; i++) {
        be(i);
        CHECK(connect(true));
        CHECK_EQ(read_all(0, 0x3E, 5), 1);
        CHECK_EQ(last_value, mt_apps[i].index);
        CHECK_EQ(rules_count(i), i == 3u ? 3 : 1);
    }
    CHECK(strcmp(mt_apps[0].label, "One") == 0 && strcmp(mt_apps[1].label, "Two") == 0);
    /* An app sees that the others have rules, but not which, and changes its own. */
    be(0);
    CHECK_EQ(write_rules(2, MT_VIEW, 0x66, 0), 0);
    CHECK_EQ(rules_count(0) * 100u + rules_count(1) * 10u + rules_count(3), 213);
    /* Two removed at the same moment are both gone. */
    uint8_t          m[8];
    struct mt_writer w;
    for (unsigned i = 1; i < 4u; i++) {
        mt_writer_init(&w, m, sizeof m);
        mt_put_uint(&w, 0, mt_apps[i].index);
        CHECK_EQ(result(command(0x3E, 10, m, w.n)), 0);
    }
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 1);
    CHECK_EQ(records_of(1) + records_of(2) + records_of(3) + records_of(4), 0);
    restart();
    CHECK_EQ(matter_apps_count(), 1);
    CHECK(connect(true));
}

#ifndef MATTER_MAIN
#define MATTER_MAIN main
#endif
int MATTER_MAIN(void);
int MATTER_MAIN(void) {
    test_known();
    test_certificates_broken();
    remember();
    home_reset();
    matter_init(now);
    /* These take long and need nothing of the others: beside them. */
    pid_t beside = fork();
    if (beside == 0) {
        test_page();
        test_page_half_way();
        test_page_remove_any_time();
        test_page_stop_any_time();
        exit(TEST_REPORT("test_matter, the config page"));
    }
    test_pairing();
    test_rules();
    now += 10000;
    settle();
    test_mdns();
    test_nonsense();
    CHECK(connect(true));
    remove_app();
    test_wrong_codes();
    test_unfinished();
    matter_window_close();
    settle();
    test_lossy();
    window_open();
    pair_and_connect();
    test_zones();
    test_setting();
    test_told();
    test_zones_change();
    test_subscriptions();
    test_zones_nonsense();
    test_told_lossy();
    news.n = 0;
    test_devices();
    test_quiet();
    test_hot_water();
    test_full_home();
    news.n = 0;
    test_restart();
    test_power_cut();
    test_storage_fails();
    test_records_wait();
    test_rules_written();
    test_window();
    test_pairing_is_ones_own();
    test_overtaken();
    test_acknowledged_while_busy();
    test_five();
    news.n = 0;
    CHECK(connect(true));
    remove_app();
    CHECK_EQ(subs_count(), 0);
    int status = 1;
    CHECK(beside > 0 && waitpid(beside, &status, 0) == beside && status == 0);
    return TEST_REPORT("test_matter");
}
