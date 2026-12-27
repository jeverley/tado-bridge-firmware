/* A connection by an app that has paired: each side shows its certificate and
 * proves that it has the key (the standard's CASE, "Sigma"). */
#include "mt.h"

#include <string.h>

#define S mt_shake.u.sigma

static void hash_so_far(uint8_t out[MT_HASH]) {
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_clone(&c, &mt_shake.hash);
    (void)mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
}

static void hash_add(const void *p, size_t n) {
    (void)mbedtls_sha256_update(&mt_shake.hash, p, n);
}

/* The hash of what a side signs: its certificates and both short keys. As the
 * encoding has it, and never put together in memory. */
static void signed_hash(const uint8_t *noc,
                        size_t         noc_n,
                        const uint8_t *icac,
                        size_t         icac_n,
                        const uint8_t *first,
                        const uint8_t *second,
                        uint8_t        out[MT_HASH]) {
    mbedtls_sha256_context c;
    uint8_t                b[8];
    struct mt_writer       w;
    const struct {
        const uint8_t *p;
        size_t         n;
    } parts[4] = {{noc, noc_n}, {icac, icac_n}, {first, MT_POINT}, {second, MT_POINT}};
    mbedtls_sha256_init(&c);
    (void)mbedtls_sha256_starts(&c, 0);
    mt_writer_init(&w, b, sizeof b);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    (void)mbedtls_sha256_update(&c, b, w.n);
    for (int i = 0; i < 4; i++) {
        if (parts[i].n == 0u) {
            continue;
        }
        mt_writer_init(&w, b, sizeof b);
        (void)mt_put_room(&w, i + 1, parts[i].n); /* the head alone fits */
        (void)mbedtls_sha256_update(&c, b, w.n);
        (void)mbedtls_sha256_update(&c, parts[i].p, parts[i].n);
    }
    mt_writer_init(&w, b, sizeof b);
    mt_put_end(&w);
    (void)mbedtls_sha256_update(&c, b, w.n);
    (void)mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
}

/* A key from the shared secret and what was said. */
static void key(const char *info, const uint8_t *more, size_t more_n, uint8_t *out, size_t n) {
    uint8_t salt[MT_KEY + 32u + MT_POINT + MT_HASH];
    size_t  at = 0;
    memcpy(salt, mt_apps[S.app].ipk_used, MT_KEY);
    at += MT_KEY;
    if (more_n != 0u) {
        memcpy(salt + at, more, more_n);
        at += more_n;
        memcpy(salt + at, S.own, MT_POINT);
        at += MT_POINT;
    }
    hash_so_far(salt + at);
    mt_hkdf(S.shared, MT_PRIV, salt, at + MT_HASH, info, out, n);
}

static bool begin(void) {
    struct mt_reader r      = {.bad = true};
    const uint8_t   *random = NULL, *to = NULL, *their = NULL;
    uint16_t         peer = 0;
    if (mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT)) {
        while (mt_next(&r)) {
            if (r.tag == 1 && mt_is_bytes(&r, 32, 32)) {
                random = r.data;
            } else if (r.tag == 2 && mt_is_uint(&r, 0xFFFF)) {
                peer = (uint16_t)r.value;
            } else if (r.tag == 3 && mt_is_bytes(&r, 32, 32)) {
                to = r.data;
            } else if (r.tag == 4 && mt_is_bytes(&r, MT_POINT, MT_POINT)) {
                their = r.data;
            } /* 6 and 7, resuming a connection: always answered with a new one */
        }
    }
    if (r.bad || random == NULL || to == NULL || their == NULL || peer == 0u) {
        mt_shake_refuse(MT_INVALID);
        return true;
    }
    uint8_t app = mt_app_find(to, random);
    if (app == MT_NO_APP) {
        mt_shake_refuse(MT_NO_ROOTS);
        return true;
    }
    struct mt_session *s = mt_session_new(app);
    if (s == NULL) {
        mt_shake_refuse(MT_BUSY);
        return true;
    }
    mt_shake_start(MT_OP_SIGMA1, s);
    s->peer_id = peer;
    s->addr    = mt_rx.from;
    s->app     = app;
    S.app      = app;
    memcpy(S.their, their, MT_POINT);
    hash_add(mt_rx.data, mt_rx.data_n);
    mt_rx.step = 1;
    return false;
}

static struct mt_tx    *answer; /* Sigma2 while it is put together */
static struct mt_writer out;

/* The certificates are read to where they belong in the answer, and are
 * signed and encrypted there. */
static bool second_message(void) {
    bool ok = true;
    switch (mt_rx.step) {
        case 1:
            ok = mt_p256_key(S.priv, S.own);
            break;
        case 2: {
            uint8_t p[MT_POINT];
            ok = mt_p256_mul(S.priv, S.their, p);
            memcpy(S.shared, p + 1, MT_PRIV);
            mt_wipe(p, sizeof p);
            break;
        }
        case 3:
            answer = mt_msg_begin(mt_rx.exch, &out);
            if (answer == NULL) {
                return false;
            }
            break;
        case 4: {
            /* As far as possible to the back, so that what comes before it can
             * be written without a second buffer. */
            size_t          n  = 0;
            uint8_t        *at = out.p + (out.max - MT_CREDS_MAX);
            enum matter_io  io = mt_store_read(S.app, MATTER_RECORD_CREDS, at, MT_CREDS_MAX, &n);
            struct mt_creds c;
            if (io == MATTER_IO_BUSY) {
                return false;
            }
            ok = io == MATTER_IO_DONE && mt_creds_open(&c, at, n);
            if (ok) {
                uint8_t hash[MT_HASH];
                signed_hash(c.noc, c.noc_n, c.icac, c.icac_n, S.own, S.their, hash);
                S.noc_p  = c.noc;
                S.noc_n  = c.noc_n;
                S.icac_n = c.icac_n;
                /* The key is used at once, in the next pass, from `priv`. */
                memcpy(S.priv, c.key, MT_PRIV);
                mt_wipe(at, MT_CREDS_HEAD);
                memcpy(S.key, hash, MT_KEY);
                memcpy(S.random, hash + MT_KEY, MT_HASH - MT_KEY);
            }
            break;
        }
        case 5: {
            uint8_t hash[MT_HASH];
            memcpy(hash, S.key, MT_KEY);
            memcpy(hash + MT_KEY, S.random, MT_HASH - MT_KEY);
            ok = mt_p256_sign(S.priv, hash, S.sig);
            mt_wipe(S.priv, sizeof S.priv);
            break;
        }
        default: {
            uint8_t resume[16];
            matter_port_random(S.random, sizeof S.random);
            matter_port_random(resume, sizeof resume);
            key("Sigma2", S.random, sizeof S.random, S.key, MT_KEY);
            mt_put_start(&out, MT_ANON, MT_STRUCT);
            mt_put_bytes(&out, 1, S.random, sizeof S.random);
            mt_put_uint(&out, 2, mt_shake.session->id);
            mt_put_bytes(&out, 3, S.own, MT_POINT);
            /* Its content: a structure of the certificates, the signature and a
             * number to resume by. The sizes of the heads are 2 bytes more for
             * one of 256 or more. */
            size_t   n  = 1u + (S.noc_n > 255u ? 4u : 3u) + S.noc_n
                          + (S.icac_n == 0u ? 0u : (S.icac_n > 255u ? 4u : 3u) + S.icac_n) + 3u
                          + MT_SIG + 3u + sizeof resume + 1u;
            uint8_t *in = mt_put_room(&out, 4, n + MT_TAG);
            struct mt_writer w;
            ok = in != NULL;
            if (ok) {
                /* They move towards the front, each only onto what is done with:
                 * the heads before them are shorter than the room left above. */
                const uint8_t *noc = S.noc_p, *icac = S.noc_p + S.noc_n;
                mt_writer_init(&w, in, n);
                mt_put_start(&w, MT_ANON, MT_STRUCT);
                uint8_t *to = mt_put_room(&w, 1, S.noc_n);
                ok          = to != NULL && to <= noc;
                if (ok) {
                    memmove(to, noc, S.noc_n);
                }
                if (ok && S.icac_n != 0u) {
                    to = mt_put_room(&w, 2, S.icac_n);
                    ok = to != NULL && to <= icac;
                    if (ok) {
                        memmove(to, icac, S.icac_n);
                    }
                }
                mt_put_bytes(&w, 3, S.sig, MT_SIG);
                mt_put_bytes(&w, 4, resume, sizeof resume);
                mt_put_end(&w);
                ok = ok && !w.full && w.n == n
                     && mt_seal(S.key, (const uint8_t *)"NCASE_Sigma2N", NULL, 0, in, n);
            }
            mt_put_retry(&out);
            mt_put_end(&out);
            if (!ok || out.full) {
                ok = false;
                break;
            }
            hash_add(out.p, out.n);
            mt_shake.next = MT_OP_SIGMA3;
            mt_msg_send(answer, MT_PROTO_SECURE, MT_OP_SIGMA2, out.n);
            answer = NULL;
            return true;
        }
    }
    mt_rx.step++;
    if (!ok) {
        if (answer != NULL) {
            mt_msg_cancel(answer);
            answer = NULL;
        }
        mt_shake_refuse(MT_INVALID);
    }
    return !ok;
}

/* Their certificates and their proof. One signature for each pass. */
static bool third_message(void) {
    bool ok = true;
    switch (mt_rx.step) {
        case 0: {
            struct mt_reader r;
            ok = mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT) && mt_next(&r) && r.tag == 1
                 && r.type == MT_BYTES && r.len > MT_TAG;
            if (!ok) {
                break;
            }
            uint8_t *in = mt_rx.buf + (r.data - mt_rx.buf);
            size_t   n  = r.len - MT_TAG;
            key("Sigma3", NULL, 0, S.key, MT_KEY);
            /* The hash is of the message as it came, so before it is decrypted. */
            hash_add(mt_rx.data, mt_rx.data_n);
            ok                 = mt_unseal(S.key, (const uint8_t *)"NCASE_Sigma3N", NULL, 0, in, n)
                                 && mt_open(&r, in, n, MT_STRUCT);
            const uint8_t *sig = NULL;
            while (ok && mt_next(&r)) {
                if (r.tag == 1 && mt_is_bytes(&r, 1, MT_CERT_MAX)) {
                    S.noc_p = r.data;
                    S.noc_n = r.len;
                } else if (r.tag == 2 && mt_is_bytes(&r, 1, MT_CERT_MAX)) {
                    S.icac_p = r.data;
                    S.icac_n = r.len;
                } else if (r.tag == 3 && mt_is_bytes(&r, MT_SIG, MT_SIG)) {
                    sig = r.data;
                }
            }
            ok = ok && !r.bad && S.noc_n != 0u && sig != NULL;
            if (ok) {
                memcpy(S.sig, sig, MT_SIG);
            }
            break;
        }
        case 1: {
            /* Who issued them, up to the root that this app gave. */
            const struct mt_app *a = &mt_apps[S.app];
            ok = mt_cert_read(&S.noc, S.noc_p, S.noc_n, MT_CERT_NODE) && S.noc.fabric == a->fabric;
            if (ok && S.icac_n != 0u) {
                ok = mt_cert_read(&S.icac, S.icac_p, S.icac_n, MT_CERT_ICAC)
                     && (S.icac.fabric == 0u || S.icac.fabric == a->fabric)
                     && mt_cert_is_by(&S.noc, &S.icac);
            }
            break;
        }
        case 2:
            ok = S.icac_n == 0u || mt_p256_verify(mt_apps[S.app].root, S.icac.hash, S.icac.sig);
            break;
        case 3:
            ok = mt_p256_verify(
                S.icac_n == 0u ? mt_apps[S.app].root : S.icac.pub, S.noc.hash, S.noc.sig);
            break;
        case 4: {
            uint8_t hash[MT_HASH];
            signed_hash(S.noc_p, S.noc_n, S.icac_p, S.icac_n, S.their, S.own, hash);
            ok = mt_p256_verify(S.noc.pub, hash, S.sig);
            break;
        }
        default: {
            if (!mt_status_report(mt_rx.exch, MT_OK)) {
                return false;
            }
            struct mt_session *s = mt_shake.session;
            uint8_t            keys[3 * MT_KEY];
            key("SessionKeys", NULL, 0, keys, sizeof keys);
            mt_session_keys(s, keys);
            mt_wipe(keys, sizeof keys);
            s->peer = S.noc.node;
            memcpy(s->cats, S.noc.cats, sizeof s->cats);
            s->state = MT_CASE;
            mt_shake_end(true);
            return true;
        }
    }
    mt_rx.step++;
    if (!ok) {
        mt_shake_refuse(MT_INVALID);
    }
    return !ok;
}

bool mt_case_message(void) {
    if (mt_rx.op == MT_OP_SIGMA1 && mt_shake.next == 0u && mt_rx.step == 0u) {
        return begin();
    }
    if (mt_rx.op == MT_OP_SIGMA1 && mt_shake.next == MT_OP_SIGMA1 && mt_rx.step != 0u) {
        return second_message();
    }
    if (mt_rx.op == MT_OP_SIGMA3 && mt_shake.next == MT_OP_SIGMA3) {
        return third_message();
    }
    mt_shake_refuse(MT_INVALID);
    return true;
}
