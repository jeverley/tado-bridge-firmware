/* The Matter stack (matter/): its cryptography and certificates against the
 * public test data of the Matter SDK, and all of it against a small app that
 * pairs, connects, reads and sends nonsense. That real controllers pair with
 * it is checked by hand, with matter/tap.c. */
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
void matter_port_send(const struct matter_addr *to, bool mdns, const void *data, size_t n) {
    CHECK(n <= MATTER_MTU);
    if (mdns) {
        CHECK(to->port != 0u);
        memcpy(told.p, data, n);
        told.n = n;
    } else if (n != (*(const uint8_t *)data == 0u ? 34u : 26u)
               && (lose == 0u || dice(lose) != 0u)) {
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
static struct answer
command(uint32_t cluster, uint32_t id, const uint8_t *fields, size_t fields_n) {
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
    mt_put_uint(&w, 0, 0);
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

/* Reads, and counts the attributes and what was refused. */
static unsigned refused, chunks;
static uint64_t last_value;
static unsigned read_all(uint16_t endpoint, uint32_t cluster, uint32_t attribute) {
    uint8_t          m[80];
    struct mt_writer w;
    unsigned         n = 0;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 0, MT_ARRAY);
    mt_put_start(&w, MT_ANON, MT_LIST);
    if (endpoint != MT_ANY_EP) {
        mt_put_uint(&w, 2, endpoint);
    }
    if (cluster != MT_ANY) {
        mt_put_uint(&w, 3, cluster);
    }
    if (attribute != MT_ANY) {
        mt_put_uint(&w, 4, attribute);
    }
    mt_put_end(&w);
    mt_put_end(&w);
    mt_put_bool(&w, 3, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    size_t         op;
    const uint8_t *p = say(true, true, 1, 2, m, w.n, &op);
    refused = chunks = 0;
    for (;;) {
        struct mt_reader r, list, one, in;
        bool             more = false;
        if (p == NULL || op != 5u || !mt_open(&r, p, message_n, MT_STRUCT)) {
            return 0;
        }
        chunks++;
        while (mt_next(&r)) {
            if (r.tag == 1 && mt_enter(&r, &list)) {
                while (mt_next(&list)) {
                    CHECK(mt_enter(&list, &one) && mt_next(&one) && mt_enter(&one, &in));
                    n += one.tag == 1;
                    refused += one.tag == 0;
                    while (one.tag == 1 && mt_next(&in)) {
                        last_value = in.tag == 2 ? in.value : last_value;
                    }
                }
                CHECK(!list.bad);
            } else if (r.tag == 3) {
                more = r.value != 0u;
            }
        }
        CHECK(!r.bad);
        if (!more) {
            break;
        }
        const uint8_t ok[] = {0x15, 0x24, 0x00, 0x00, 0x24, 0xff, 0x0c, 0x18};
        p                  = say(true, false, 1, 1, ok, sizeof ok, &op);
    }
    thanks(true);
    return n;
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
    return TEST_REPORT("test_matter");
}
