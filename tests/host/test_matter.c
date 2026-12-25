/* The Matter stack (matter/): its cryptography and certificates against the
 * public test data of the Matter SDK, and all of it against a small app that
 * pairs, connects, reads, sets rooms, is told of changes and sends nonsense.
 * The rooms are in the framework's own tables (matter/home.h). That real controllers pair with
 * it is checked by hand, with matter/tap.c. */
#include "bridge.h"
#include "matter/home.h"
#include "matter/vectors.h"
#include "mt.h"
#include "test.h"

#include <stdlib.h>

/* --- The board --------------------------------------------------------------- */
static uint32_t now          = 1000;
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

static struct {
    uint8_t p[MATTER_RECORD_MAX];
    size_t  n;
} records[MT_APPS][MATTER_RECORDS];
static unsigned busy; /* so many calls before one is done */
static unsigned calls;
static bool     broken;
enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n) {
    if (calls++ < busy) {
        return MATTER_IO_BUSY;
    }
    calls = 0;
    CHECK(app < MT_APPS && records[app][what].n <= max);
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
    calls    = 0;
    size_t k = 0;
    if (broken) {
        return MATTER_IO_FAILED;
    }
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
} sent, told;         /* told: over mDNS */
static unsigned lose; /* one of so many datagrams is lost */
static unsigned sent_count;
static bool     is_news(const uint8_t *p, size_t n); /* a report that the bridge began */
void matter_port_send(const struct matter_addr *to, bool mdns, const void *data, size_t n) {
    CHECK(n <= MATTER_MTU);
    if (mdns) {
        CHECK(to->port != 0u);
        memcpy(told.p, data, n);
        told.n = n;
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
static bool is_news(const uint8_t *data, size_t n) {
    uint8_t m[MATTER_MTU], no[13] = {0};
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

/* Lets the bridge work until it waits. */
static void settle(void) {
    for (unsigned i = 0; i < 2000u && matter_poll(now); i++) {
    }
}

static uint8_t message[MATTER_MTU];
static size_t  message_n;
/* Sends one message, and gives the content of the answer; NULL if none. */
static const uint8_t *
say(bool secure, bool first, uint16_t proto, uint8_t op, const uint8_t *p, size_t n, size_t *got) {
    uint8_t *m = message, no[13] = {0};
    size_t   head;
    app.exch = first ? (uint16_t)(app.exch + 1u) : app.exch;
    m[0]     = secure ? 0 : 4;
    put_le(m + 1, secure ? app.peer_session : 0u, 2);
    m[3] = 0;
    put_le(m + 4, secure ? app.ctr : app.plain_ctr, 4);
    head = 8;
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
    sent.n    = 0;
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
    (void)matter_receive(&us, p, n);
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
    unsigned rounds = 0;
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
    }
    CHECK_EQ(rounds, 1000);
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
    CHECK(p != NULL && op == MT_OP_STATUS);
    thanks(false);
    if (p == NULL || get_le(p, 2) != 0u) {
        CHECK(!right);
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
static struct answer command_at(
    uint16_t endpoint, uint32_t cluster, uint32_t id, const uint8_t *fields, size_t fields_n) {
    uint8_t          m[1100];
    struct mt_writer w;
    struct answer    a = {.command = 0xFFFF, .status = 0xFFFF};
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_bool(&w, 1, false);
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
    const uint8_t *p = say(true, true, 1, 8, m, w.n, &op);
    if (p == NULL) {
        return a;
    }
    struct mt_reader r, list, one, in, x;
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
                        a.status = (unsigned)x.value;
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
        CHECK_EQ(a.command, id + 1u);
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
    }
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
    p = say(false, false, 0, MT_OP_SIGMA3, m, w.n, &op);
    CHECK(p != NULL && op == MT_OP_STATUS && get_le(p, 2) == 0u);
    thanks(false);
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
static unsigned read_all(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    uint8_t          m[80];
    struct mt_writer w;
    unsigned         n = 0;
    uint32_t         id;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 0, MT_ARRAY);
    put_path(&w, MT_ANON, endpoint, cluster, attribute);
    mt_put_end(&w);
    mt_put_bool(&w, 3, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    size_t         op;
    const uint8_t *p = say(true, true, 1, 2, m, w.n, &op);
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
    memset(m, 0, 8);
    put_le(m + 1, app.peer_session, 2);
    put_le(m + 4, app.ctr, 4);
    m[8] = op == MT_OP_ACK ? 2 : 6;
    m[9] = op;
    put_le(m + 10, news.exch, 2);
    put_le(m + 12, op == MT_OP_ACK ? 0 : 1, 2);
    put_le(m + 14, news.ctr, 4);
    memcpy(m + 18, p, n);
    put_le(no + 1, app.ctr++, 4);
    put_le(no + 5, app.node, 8);
    CHECK(mt_seal(app.to, no, m, 8, m + 8, 10u + n));
    news.n = 0;
    (void)matter_receive(&us, m, 18u + n + MT_TAG);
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
        CHECK_EQ(records[i][0].n + records[i][1].n, 0);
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
    CHECK_EQ(records[0][0].n + records[0][1].n, 0);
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

/* --- The rooms ------------------------------------------------------------- */
#define THERMOSTAT 0x201u
#define ABOUT      0x39u
#define TARGET     0x12u
#define MODE       0x1Cu
#define PRESET     0x4Eu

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

static void test_rooms(void) {
    CHECK(home_do("room 1 Lounge") && home_do("temp 1 1950") && home_do("humidity 1 4510")
          && home_do("plan 1 1800"));
    CHECK(home_do("room 2 Kitchen"));
    settle();
    CHECK(connect(true));
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 150u);
    CHECK_EQ(parts(0), 1u << 1 | 1u << 2 | 1u << 3);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3);
    CHECK_EQ(fact(2, 0x1D, 0)->items, 3);
    CHECK_EQ(fact(2, 0x1D, 1)->items, 5);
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
    CHECK_EQ(is_now(2, THERMOSTAT, 0xFFFC), 0x101);
    CHECK(strcmp(fact(2, THERMOSTAT, PRESET)->text, "schedule") == 0);
    CHECK_EQ(fact(2, THERMOSTAT, 0x50)->items, 1);
    /* No device has measured anything in the other, and it has no schedule. */
    CHECK_EQ(is_now(3, THERMOSTAT, 0), -1);
    CHECK_EQ(is_now(3, 0x405, 0), -1);
    CHECK_EQ(is_now(3, THERMOSTAT, PRESET), -1);
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 0);
    /* 40 bytes are the framework's most, 32 an app's: cut between two letters. */
    CHECK(home_do("room 2 Bedroom of the two children a\xc3\xa9\xc3\xa9"));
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
 * app hears of. Room 1 is endpoint 2 and follows its schedule at 18. */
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
    /* Everywhere at once: each room that has it. */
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
    CHECK_EQ(hear(1000), 3);
    CHECK(is_now(2, THERMOSTAT, TARGET) == 2200 && is_now(2, THERMOSTAT, PRESET) == -1
          && is_now(2, THERMOSTAT, MODE) == 4);
    /* A schedule that comes and goes; it is looked at each second. */
    CHECK(home_do("plan 2 1700"));
    CHECK(hear(3000) > 0);
    if (fact(3, THERMOSTAT, 0x50) == NULL) {
        CHECK(hear(3000) > 0);
    }
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 1);
    CHECK(home_do("plan 2 0"));
    CHECK(hear(3000) > 0);
    if (fact(3, THERMOSTAT, 0x50) == NULL) {
        CHECK(hear(3000) > 0);
    }
    CHECK_EQ(fact(3, THERMOSTAT, 0x50)->items, 0);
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

/* A room that is made, renamed and removed while the app watches. */
static void test_rooms_change(void) {
    CHECK(home_do("room 3 Study") && home_do("temp 3 1800"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(0), 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 4);
    CHECK(strcmp(fact(4, ABOUT, 5)->text, "Study") == 0);
    CHECK_EQ(is_now(4, THERMOSTAT, 0), 1800);
    CHECK_EQ(fact(4, THERMOSTAT, 0xFFFB)->items, 16);
    CHECK(fact(2, THERMOSTAT, 0) == NULL);
    CHECK(home_do("room 3 Office"));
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
    /* The next room, in the same slot and even with the same number, is a new
     * one: the app must not take it for the old one. */
    CHECK(home_do("room 3 Study"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 5);
    /* Made and removed between two looks. */
    CHECK(home_do("gone 3") && home_do("room 4 Attic"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 6);
    CHECK(strcmp(fact(6, ABOUT, 5)->text, "Attic") == 0);
    /* Its devices are away for a time: it comes back as what it was. */
    CHECK(home_do("leave 4"));
    CHECK(hear(1000) > 0);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3);
    CHECK(home_do("room 4 Attic"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(parts(1), 1u << 2 | 1u << 3 | 1u << 6);
    CHECK(home_do("gone 4"));
    CHECK(hear(1000) > 0);
    /* A full home. */
    char line[40];
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "room %u Room number %u", i, i);
        CHECK(home_do(line));
    }
    CHECK(!home_do("room 17 Too many"));
    CHECK(hear(1000) > 14 * 40);
    CHECK_EQ(fact(1, 0x1D, 3)->items, 16);
    CHECK_EQ(subscribe(60) != 0u, 1);
    CHECK_EQ(fact(0, 0x1D, 3)->items, 17);
    /* One takes the slot of another between two looks. */
    long last = is_now(1, 0x1D, 3);
    CHECK(home_do("gone 16") && home_do("room 17 Cellar"));
    CHECK(hear(1000) > 40);
    CHECK_EQ(is_now(1, 0x1D, 3), last + 1);
    CHECK(strcmp(fact((uint16_t)(last + 1), ABOUT, 5)->text, "Cellar") == 0);
    CHECK(home_do("gone 17"));
    /* What changes while a long report goes out comes with the next. */
    CHECK(home_do("room 16 Shed"));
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
    CHECK(home_do("room 5 Hall") && home_do("room 6 Bath"));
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
#define SWITCH      0x6u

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
    CHECK_EQ(parts_n(), 2); /* the two rooms */
    CHECK(home_do("room 1 Lounge") && home_do("valve 20 1") && home_do("serial 20 VA0123456789"));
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
    /* Its own readings, which are not the room's. */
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
    /* A second of a kind has a number, and a name follows the room's. */
    CHECK(home_do("valve 22 1") && home_do("serial 22 VA1123456789") && hear_all() > 40);
    look();
    uint16_t second = named("Lounge TRV 2");
    CHECK(second != 0u && named("Lounge TRV") == trv);
    CHECK(home_do("room 1 Bedroom of the two children a\xc3\xa9\xc3\xa9") && hear_all() > 0);
    look();
    CHECK(named("Bedroom of the two childre TRV 2") == second);
    CHECK(named("Bedroom of the t wall thermostat") == wall);
    CHECK(home_do("room 1 Bedroom of the two children \xc3\xa9\xc3\xa9"));
    CHECK(home_do("room 1 123456789012345678901234 \xc3\xa9\xc3\xa9") && hear_all() > 0);
    look();
    CHECK(named("123456789012345678901234 TRV 2") == second);
    CHECK(home_do("room 1 Lounge") && hear_all() > 0);
    /* It moves to another room: the same device under another name. */
    CHECK(home_do("valve 22 2") && hear_all() > 0);
    look();
    CHECK(strcmp(fact(second, ABOUT, 5)->text, zone(2)->name) != 0 && parts_n() == 5);
    CHECK(strstr(fact(second, ABOUT, 5)->text, " TRV") != NULL);
    /* In no room for a time, and back. */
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

/* Quiet by the framework's rule: the device goes, and its room only once it has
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

static unsigned turn(uint16_t endpoint, uint8_t command) {
    return command_at(endpoint, SWITCH, command, NULL, 0).status;
}
static void test_hot_water(void) {
    CHECK(home_do("water off") && hear_all() > 20);
    look();
    uint16_t water = named("Hot water");
    CHECK(water != 0u && parts_n() == 5);
    facts_n = 0;
    CHECK(read_all(water, MT_ANY, MT_ANY) > 20u);
    CHECK_EQ(fact(water, 0x1D, 0)->items, 2);
    CHECK(is_now(water, SWITCH, 0) == 0 && is_now(water, ABOUT, 0x11) == 1);
    unsigned n = home_sent;
    CHECK_EQ(turn(water, 0), 0); /* off already: its schedule goes on */
    CHECK_EQ(home_sent, n);
    CHECK_EQ(turn(water, 1), 0);
    CHECK(bridge_hot_water_get()->on && home_sent == n + 1u);
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(is_now(water, SWITCH, 0), 1);
    CHECK_EQ(turn(water, 2), 0);
    CHECK(!bridge_hot_water_get()->on);
    CHECK_EQ(hear(1000), 1);
    CHECK(home_do("water on")); /* its schedule did */
    CHECK_EQ(hear(1000), 1);
    CHECK_EQ(is_now(water, SWITCH, 0), 1);
    CHECK_EQ(turn(water, 3), MT_S_NO_COMMAND);
    CHECK_EQ(write_uint(water, SWITCH, 0, 0), MT_S_NO_WRITE);
    CHECK_EQ(turn(2, 1), MT_S_NO_CLUSTER);
    home_refuse = true;
    CHECK_EQ(turn(water, 0), MT_S_FAILURE);
    CHECK(bridge_hot_water_get()->on);
    home_refuse              = false;
    struct mt_rule was       = mt_rules[0][0];
    mt_rules[0][0].privilege = MT_VIEW;
    CHECK_EQ(turn(water, 0), MT_S_DENIED);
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
    /* A room that is gone has the number 0, which is the hot water's: an app
     * that still knows the room does not reach it. */
    CHECK(home_do("room 3 Study") && home_do("plan 3 1900") && home_do("wall 3 3")
          && hear_all() > 40);
    look();
    uint16_t study = named("Study");
    CHECK(study != 0u && home_do("water on") && hear_all() == 0);
    n = home_sent;
    CHECK(home_do("gone 3"));
    CHECK_EQ(preset(study, "schedule"), MT_S_NO_ENDPOINT);
    CHECK_EQ(preset(study, NULL), MT_S_NO_ENDPOINT);
    CHECK_EQ(write_int(study, THERMOSTAT, TARGET, 2000), MT_S_NO_ENDPOINT);
    CHECK_EQ(write_uint(study, THERMOSTAT, MODE, 0), MT_S_NO_ENDPOINT);
    CHECK(home_sent == n && bridge_hot_water_get()->on);
    (void)hear_all();
    /* The home has none, then the same one again. */
    CHECK(home_do("water none") && hear_all() > 0);
    CHECK_EQ(turn(water, 1), MT_S_NO_ENDPOINT);
    CHECK(home_do("water off") && hear_all() > 20);
    look();
    CHECK_EQ(named("Cylinder"), water);
}

/* All that a home can have: 16 rooms, 64 devices less the one that no line can
 * name, and hot water. An app reads it and is told of a change. */
static void test_full_home(void) {
    char line[40];
    for (unsigned i = 1; i <= 16u; i++) {
        snprintf(line, sizeof line, "room %u Room number %u", i, i);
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
    uint16_t last = named("Room number 15 TRV 3");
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

/* Messages of a room that are changed at random. */
static void test_rooms_nonsense(void) {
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
            (void)home_do(dice(2) != 0u ? "room 7 Loft" : "gone 7");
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

int main(void) {
    test_known();
    test_certificates_broken();
    matter_init(now);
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
    test_rooms();
    test_setting();
    test_told();
    test_rooms_change();
    test_subscriptions();
    test_rooms_nonsense();
    test_told_lossy();
    news.n = 0;
    test_devices();
    test_quiet();
    test_hot_water();
    test_full_home();
    news.n = 0;
    CHECK(connect(true));
    remove_app();
    CHECK_EQ(subs_count(), 0);
    return TEST_REPORT("test_matter");
}
