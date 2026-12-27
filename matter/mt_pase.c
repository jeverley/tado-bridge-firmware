/* Pairing with the setup code: the window that the owner opens, and the
 * standard's exchange (SPAKE2+), in which neither side shows the code. */
#include "mt.h"

#include <string.h>

/* At least 1000 by the standard. More takes the bridge longer, and the code
 * works for minutes only. */
#define ROUNDS   1000u
#define SALT     16u /* bytes; that of an app may be longer */
#define TRIES    20u /* codes that were not the right one, then the window closes; the standard's */
#define SHAKE_MS 60000u
/* All other apps wait for one that connects. After a power cut all of them come
 * at once, so one that goes away in the middle must not hold them up for long. */
#define CONNECT_MS 20000u

struct mt_shake mt_shake;
uint16_t        mt_window_discriminator;

/* The code itself is wiped once the secrets are worked out. */
static struct {
    enum { SHUT, SECRETS, POINT, OPEN } state;
    uint32_t until, code;
    uint32_t rounds;
    uint8_t  salt[MT_SALT_MAX], w0[MT_PRIV], w1[MT_PRIV], l[MT_POINT];
    uint8_t  salt_n;
    uint8_t  wrong;
    uint8_t  index; /* the app that opened it, 0: the owner did */
} window;

bool matter_window_is_open(void) {
    return window.state == OPEN;
}

void matter_window_close(void) {
    if (window.state != SHUT) {
        mt_wipe(&window, sizeof window);
        mt_mdns_announce();
        mt_touch(0, MT_C_WINDOW);
    }
}

bool mt_window_may_stop(uint8_t but) {
    return mt_failsafe.armed
           && (mt_failsafe.owner == MT_NO_APP
               || (mt_failsafe.owner == mt_failsafe.app && mt_failsafe.owner != but));
}

bool mt_window_is_overstayed(void) {
    return window.state != SHUT ? mt_due(window.until) : mt_window_may_stop(MT_NO_APP);
}

void mt_window_stop(uint8_t but) {
    matter_window_close();
    if (mt_shake.next == MT_OP_PAKE1 || mt_shake.next == MT_OP_PAKE3) {
        mt_shake_end(false);
    }
    if (mt_window_may_stop(but)) {
        mt_failsafe_undo();
    }
}

uint32_t mt_window_left(void) {
    return window.state == SHUT || window.index != 0u || mt_due(window.until)
               ? 0u
               : window.until - mt_now;
}

uint8_t mt_window_index(void) {
    return window.state == OPEN ? window.index : 0u;
}

bool mt_window_open_for(const struct mt_window *w) {
    if (window.state != SHUT || mt_failsafe.armed) {
        return false;
    }
    memcpy(window.w0, w->verifier, MT_PRIV);
    memcpy(window.l, w->verifier + MT_PRIV, MT_POINT);
    memcpy(window.salt, w->salt, w->salt_n);
    window.salt_n           = (uint8_t)w->salt_n;
    window.rounds           = w->rounds;
    window.index            = w->index;
    window.until            = mt_now + 1000u * w->seconds;
    window.state            = OPEN;
    mt_window_discriminator = w->discriminator;
    mt_mdns_announce();
    mt_touch(0, MT_C_WINDOW);
    return true;
}

/* The standard's check digit (Verhoeff). */
static char check_digit(const char *s, unsigned n) {
    static const uint8_t mul[10][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
                                        {1, 2, 3, 4, 0, 6, 7, 8, 9, 5},
                                        {2, 3, 4, 0, 1, 7, 8, 9, 5, 6},
                                        {3, 4, 0, 1, 2, 8, 9, 5, 6, 7},
                                        {4, 0, 1, 2, 3, 9, 5, 6, 7, 8},
                                        {5, 9, 8, 7, 6, 0, 4, 3, 2, 1},
                                        {6, 5, 9, 8, 7, 1, 0, 4, 3, 2},
                                        {7, 6, 5, 9, 8, 2, 1, 0, 4, 3},
                                        {8, 7, 6, 5, 9, 3, 2, 1, 0, 4},
                                        {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}};
    static const uint8_t next[10]    = {1, 5, 7, 6, 2, 8, 3, 0, 9, 4};
    static const uint8_t inverse[10] = {0, 4, 3, 2, 1, 5, 6, 7, 8, 9};
    unsigned             c           = 0;
    for (unsigned i = 1; i <= n; i++) {
        unsigned v = (unsigned)(s[n - i] - '0');
        for (unsigned k = 0; k < i % 8u; k++) {
            v = next[v];
        }
        c = mul[c][v];
    }
    return (char)('0' + inverse[c]);
}

static void decimal(char *out, uint32_t v, unsigned n) {
    while (n-- > 0u) {
        out[n] = (char)('0' + v % 10u);
        v /= 10u;
    }
}

static void
codes(uint32_t code, uint16_t disc, char text[MATTER_CODE_MAX], char qr[MATTER_QR_MAX]) {
    /* 1, 5 and 4 digits: the discriminator's upper four bits and the code. */
    unsigned top = disc >> 8;
    decimal(text, top >> 2, 1);
    decimal(text + 1, (top & 3u) << 14 | (code & 0x3FFFu), 5);
    decimal(text + 6, code >> 14, 4);
    text[10] = check_digit(text, 10);
    text[11] = '\0';
    if (qr == NULL) {
        return;
    }
    /* 88 bits, lowest first: version 3, vendor 16, product 16, flow 2, where
     * it is found 8 (bit 2: on the network), discriminator 12, code 27. */
    uint8_t  b[12] = {0};
    unsigned at    = 0;
    const struct {
        uint32_t v;
        uint8_t  n;
    } f[] = {{0, 3}, {MT_VENDOR, 16}, {MT_PRODUCT, 16}, {0, 2}, {4, 8}, {disc, 12}, {code, 27}};
    for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++) {
        for (unsigned k = 0; k < f[i].n; k++, at++) {
            b[at / 8u] |= (uint8_t)((f[i].v >> k & 1u) << (at % 8u));
        }
    }
    static const char base38[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.";
    memcpy(qr, "MT:", 3);
    qr += 3;
    for (unsigned i = 0; i < 11u; i += 3u) {
        unsigned n = i + 3u <= 11u ? 3u : 2u;
        uint32_t v = b[i] | (uint32_t)b[i + 1u] << 8 | (n == 3u ? (uint32_t)b[i + 2u] << 16 : 0u);
        for (unsigned k = 0; k < (n == 3u ? 5u : 4u); k++) {
            *qr++ = base38[v % 38u];
            v /= 38u;
        }
    }
    *qr = '\0';
    mt_wipe(b, sizeof b);
}

bool matter_window_open(uint32_t now_ms,
                        uint16_t seconds,
                        char     code[MATTER_CODE_MAX],
                        char     qr[MATTER_QR_MAX]) {
    mt_now = now_ms;
    if (!mt_ready || window.state != SHUT || mt_failsafe.armed) {
        return false;
    }
    /* Any of 1 to 99999998 but those that people would guess first. */
    uint32_t v;
    bool     easy;
    do {
        matter_port_random(&v, sizeof v);
        v &= 0x7FFFFFFu;
        easy = v == 0u || v > 99999998u || v % 11111111u == 0u || v == 12345678u || v == 87654321u;
    } while (easy);
    matter_port_random(&mt_window_discriminator, 2);
    mt_window_discriminator &= 0xFFFu;
    matter_port_random(window.salt, SALT);
    window.salt_n = SALT;
    window.rounds = ROUNDS;
    window.code   = v;
    window.until  = now_ms + 1000u * (seconds > 900u ? 900u : seconds);
    window.state  = SECRETS;
    codes(v, mt_window_discriminator, code, qr);
    return true;
}

bool mt_window_step(void) {
    if (window.state == SECRETS) {
        if (!mt_spake_secrets(window.code, window.salt, SALT, ROUNDS, window.w0, window.w1)) {
            matter_window_close();
            return true;
        }
        mt_wipe(&window.code, sizeof window.code);
        window.state = POINT;
        return true;
    }
    if (window.state == POINT) {
        bool ok = mt_p256_mul_base(window.w1, window.l);
        mt_wipe(window.w1, sizeof window.w1);
        if (!ok) {
            matter_window_close();
            return true;
        }
        window.state = OPEN;
        mt_mdns_announce();
        return true;
    }
    return false;
}

void mt_window_poll(void) {
    /* An app that has begun to pair may finish. */
    if (window.state != SHUT && mt_due(window.until) && !mt_failsafe.armed && mt_shake.next == 0u) {
        matter_window_close();
    }
}

uint32_t mt_window_next(void) {
    return window.state == SHUT || mt_failsafe.armed ? UINT32_MAX
           : mt_due(window.until)                    ? 1000u
                                                     : window.until - mt_now;
}

/* --- One pairing or connection at a time ----------------------------------- */
void mt_shake_start(uint8_t next, struct mt_session *s) {
    memset(&mt_shake.u, 0, sizeof mt_shake.u);
    (void)mbedtls_sha256_starts(&mt_shake.hash, 0);
    mt_shake.session = s;
    mt_shake.next    = next;
    mt_shake.until   = mt_now + (next == MT_OP_SIGMA1 ? CONNECT_MS : SHAKE_MS);
}

/* After a good end the conversation stays until its last message is acknowledged. */
void mt_shake_end(bool ok) {
    mt_shake.next = 0;
    mt_wipe(&mt_shake.u, sizeof mt_shake.u);
    mbedtls_sha256_free(&mt_shake.hash);
    mbedtls_sha256_init(&mt_shake.hash);
    struct mt_session *s = mt_shake.session;
    mt_shake.session     = NULL;
    if (!ok) {
        if (s != NULL) {
            mt_session_free(s);
        }
        if (mt_shake.exch != NULL) {
            mt_exch_free(mt_shake.exch);
        }
        if (window.state == OPEN && window.wrong >= TRIES) {
            matter_window_close();
        }
    }
}

/* Said once, and the place is free again: anyone can cause it, from an address that
 * need not be theirs. An app that does not hear it asks again. */
void mt_shake_refuse(uint16_t code) {
    if (mt_shake.exch != NULL) {
        (void)mt_status_report(mt_shake.exch, code);
    }
    mt_shake_end(false);
}

/* --- The exchange ----------------------------------------------------------- */
static void hash_add(const void *p, size_t n) {
    (void)mbedtls_sha256_update(&mt_shake.hash, p, n);
}

static bool begin(void) {
    struct mt_reader r;
    const uint8_t   *random = NULL;
    uint16_t         peer   = 0;
    bool             known  = false;
    if (window.state == OPEN && mt_due(window.until) && !mt_failsafe.armed) {
        matter_window_close(); /* one after the other could keep it open */
    }
    if (window.state != OPEN || mt_failsafe.armed) {
        mt_exch_free(mt_rx.exch);
        return true;
    }
    if (!mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT)) {
        mt_shake_refuse(MT_INVALID);
        return true;
    }
    while (mt_next(&r)) {
        if (r.tag == 1 && mt_is_bytes(&r, 32, 32)) {
            random = r.data;
        } else if (r.tag == 2 && mt_is_uint(&r, 0xFFFF)) {
            peer = (uint16_t)r.value;
        } else if (r.tag == 3 && !(mt_is_uint(&r, 0xFFFF) && r.value == 0u)) {
            r.bad = true;
        } else if (r.tag == 4 && r.type == MT_BOOL) {
            known = r.value != 0u;
        }
    }
    if (r.bad || random == NULL || peer == 0u) {
        mt_shake_refuse(MT_INVALID);
        return true;
    }
    struct mt_writer w;
    struct mt_tx    *t = mt_msg_begin(mt_rx.exch, &w);
    if (t == NULL) {
        return false;
    }
    struct mt_session *s = mt_session_new(MT_NO_APP);
    if (s == NULL) {
        mt_msg_cancel(t);
        mt_shake_refuse(MT_BUSY);
        return true;
    }
    mt_shake_start(MT_OP_PAKE1, s);
    s->peer_id = peer;
    s->addr    = mt_rx.from;
    uint8_t own[32];
    matter_port_random(own, sizeof own);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, random, 32);
    mt_put_bytes(&w, 2, own, sizeof own);
    mt_put_uint(&w, 3, s->id);
    if (!known) {
        mt_put_start(&w, 4, MT_STRUCT);
        mt_put_uint(&w, 1, window.rounds);
        mt_put_bytes(&w, 2, window.salt, window.salt_n);
        mt_put_end(&w);
    }
    mt_put_retry(&w);
    mt_put_end(&w);
    static const char context[] = "CHIP PAKE V1 Commissioning";
    hash_add(context, sizeof context - 1u);
    hash_add(mt_rx.data, mt_rx.data_n);
    hash_add(w.p, w.n);
    mt_msg_send(t, MT_PROTO_SECURE, MT_OP_PBKDF_RESP, w.n);
    return true;
}

static void part(const void *p, size_t n) {
    const uint8_t len[8] = {(uint8_t)n, (uint8_t)(n >> 8)};
    hash_add(len, sizeof len);
    hash_add(p, n);
}

/* One long step for each call. Y = y*P + w0*N, Z = y*(X - w0*M), V = y*L. */
static bool first_proof(void) {
    uint8_t *y = mt_shake.u.pase.y, *a = mt_shake.u.pase.a, *z = mt_shake.u.pase.z;
    bool     ok = true;
    switch (mt_rx.step++) {
        case 0: {
            struct mt_reader r;
            ok = mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT) && mt_next(&r) && r.tag == 1
                 && mt_is_bytes(&r, MT_POINT, MT_POINT);
            if (ok) {
                memcpy(mt_shake.u.pase.x, r.data, MT_POINT);
            }
            break;
        }
        case 1:
            ok = mt_p256_key(y, mt_shake.u.pase.own);
            break;
        case 2:
            ok = mt_p256_mul(window.w0, mt_spake_n, a)
                 && mt_p256_add(mt_shake.u.pase.own, a, false, mt_shake.u.pase.own);
            break;
        case 3:
            ok =
                mt_p256_mul(window.w0, mt_spake_m, a) && mt_p256_add(mt_shake.u.pase.x, a, true, a);
            break;
        case 4:
            ok = mt_p256_mul(y, a, z);
            break;
        case 5:
            ok = mt_p256_mul(y, window.l, mt_shake.u.pase.v);
            break;
        default: {
            struct mt_writer w;
            struct mt_tx    *t = mt_msg_begin(mt_rx.exch, &w);
            if (t == NULL) {
                mt_rx.step--;
                return false;
            }
            uint8_t context[MT_HASH], ka_ke[MT_HASH], mac[MT_HASH];
            (void)mbedtls_sha256_finish(&mt_shake.hash, context);
            (void)mbedtls_sha256_starts(&mt_shake.hash, 0);
            part(context, sizeof context);
            part("", 0);
            part("", 0);
            part(mt_spake_m, MT_POINT);
            part(mt_spake_n, MT_POINT);
            part(mt_shake.u.pase.x, MT_POINT);
            part(mt_shake.u.pase.own, MT_POINT);
            part(z, MT_POINT);
            part(mt_shake.u.pase.v, MT_POINT);
            part(window.w0, MT_PRIV);
            (void)mbedtls_sha256_finish(&mt_shake.hash, ka_ke);
            /* The first half proves, the second half becomes the keys. */
            mt_hkdf(ka_ke, 16, NULL, 0, "ConfirmationKeys", mt_shake.u.pase.keys, 32);
            mt_hmac(mt_shake.u.pase.keys + 16, 16, mt_shake.u.pase.x, MT_POINT, mac);
            mt_put_start(&w, MT_ANON, MT_STRUCT);
            mt_put_bytes(&w, 1, mt_shake.u.pase.own, MT_POINT);
            mt_put_bytes(&w, 2, mac, sizeof mac);
            mt_put_end(&w);
            mt_hmac(mt_shake.u.pase.keys, 16, mt_shake.u.pase.own, MT_POINT, mac);
            memcpy(mt_shake.u.pase.keys, mac, MT_HASH);
            memcpy(mt_shake.u.pase.keys + MT_HASH, ka_ke + 16, 16);
            mt_wipe(ka_ke, sizeof ka_ke);
            mt_shake.next = MT_OP_PAKE3;
            /* This proof tells the other side already whether its code was right, so it
             * counts from here on, also if we never hear from it again. */
            window.wrong++;
            mt_msg_send(t, MT_PROTO_SECURE, MT_OP_PAKE2, w.n);
            return true;
        }
    }
    if (!ok) {
        mt_shake_refuse(MT_INVALID);
    }
    return !ok;
}

static bool last_proof(void) {
    struct mt_reader r;
    bool ok = mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT) && mt_next(&r) && r.tag == 1
              && mt_is_bytes(&r, MT_HASH, MT_HASH)
              && mt_equal(r.data, mt_shake.u.pase.keys, MT_HASH);
    if (!ok) {
        matter_port_log("pairing: a wrong code", window.wrong);
        mt_shake_refuse(MT_INVALID);
        return true;
    }
    uint8_t keys[3 * MT_KEY];
    mt_hkdf(mt_shake.u.pase.keys + MT_HASH, 16, NULL, 0, "SessionKeys", keys, sizeof keys);
    if (!mt_status_report(mt_rx.exch, MT_OK)) {
        return false;
    }
    mt_session_keys(mt_shake.session, keys);
    mt_wipe(keys, sizeof keys);
    mt_shake.session->state = MT_PASE;
    mt_shake_end(true);
    window.wrong = 0;
    /* An app that has paired has a minute to begin, as the standard says. */
    mt_failsafe.armed = true;
    mt_failsafe.until = mt_now + 60000u;
    mt_failsafe.last  = mt_now + 1000u * MT_FAILSAFE_MAX;
    return true;
}

bool mt_pase_message(void) {
    if (mt_rx.op == MT_OP_PBKDF_REQ && mt_shake.next == 0u) {
        return begin();
    }
    if (mt_rx.op == MT_OP_STATUS) { /* the app gives up */
        mt_shake_end(false);
        return true;
    }
    if (window.state != OPEN || mt_rx.op != mt_shake.next) {
        mt_shake_refuse(MT_INVALID);
        return true;
    }
    return mt_rx.op == MT_OP_PAKE1 ? first_proof() : last_proof();
}
