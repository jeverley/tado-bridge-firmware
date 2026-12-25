#include "mt_cert.h"

#include "mt_tlv.h"

#include <string.h>

/* The largest that a certificate of MT_CERT_MAX bytes becomes, without its
 * signature. A larger one is refused. */
#define DER_MAX 640u

struct der {
    uint8_t p[DER_MAX];
    size_t  n;
    bool    full;
};

static void bytes(struct der *d, const void *p, size_t n) {
    if (d->full || sizeof d->p - d->n < n) {
        d->full = true;
        return;
    }
    memcpy(d->p + d->n, p, n);
    d->n += n;
}

static void value(struct der *d, uint8_t tag, const void *p, size_t n) {
    const uint8_t head[2] = {tag, (uint8_t)n};
    if (n > 127u) {
        d->full = true; /* none is that long but a container, below */
        return;
    }
    bytes(d, head, 2);
    bytes(d, p, n);
}

/* A container: its length is filled in at its end. */
static size_t start(struct der *d, uint8_t tag) {
    bytes(d, (const uint8_t[]){tag, 0}, 2);
    return d->n;
}

static void end(struct der *d, size_t at) {
    if (d->full) {
        return;
    }
    size_t n    = d->n - at;
    size_t more = n > 255u ? 2u : n > 127u ? 1u : 0u;
    if (sizeof d->p - d->n < more) {
        d->full = true;
        return;
    }
    memmove(d->p + at + more, d->p + at, n);
    if (more == 0u) {
        d->p[at - 1u] = (uint8_t)n;
    } else {
        d->p[at - 1u] = (uint8_t)(0x80u | more);
        if (more == 2u) {
            d->p[at] = (uint8_t)(n >> 8);
        }
        d->p[at + more - 1u] = (uint8_t)n;
    }
    d->n += more;
}

#define SEQUENCE  0x30u
#define SET       0x31u
#define OID       0x06u
#define INTEGER   0x02u
#define BOOLEAN   0x01u
#define BITS      0x03u
#define OCTETS    0x04u
#define UTF8      0x0Cu
#define PRINTABLE 0x13u
#define IA5       0x16u

static const uint8_t oid_ecdsa_sha256[8] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
static const uint8_t oid_ec_key[7]       = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
static const uint8_t oid_p256[8]         = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
static const uint8_t oid_domain[10] = {0x09, 0x92, 0x26, 0x89, 0x93, 0xf2, 0x2c, 0x64, 0x01, 0x19};
static const uint8_t oid_matter[10] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0xa2, 0x7c, 0x01, 0x00};
/* 2.5.4.x of the name attributes 1 to 15. */
static const uint8_t name_x[15] = {3, 4, 5, 6, 7, 8, 10, 11, 12, 41, 42, 43, 44, 46, 65};

static size_t hex(char *out, uint64_t v, unsigned digits) {
    for (unsigned i = 0; i < digits; i++) {
        out[i] = "0123456789ABCDEF"[v >> (4u * (digits - 1u - i)) & 15u];
    }
    return digits;
}

/* An issuer or a subject. c: where to note what a subject says, or NULL. */
static bool name(struct der *d, const struct mt_reader *in, struct mt_cert *c) {
    struct mt_reader r;
    if (in->type != MT_LIST || !mt_enter(in, &r)) {
        return false;
    }
    size_t   all  = start(d, SEQUENCE);
    unsigned cats = 0;
    while (mt_next(&r)) {
        unsigned t         = (unsigned)r.tag & 0x7Fu;
        bool     printable = r.tag >= 0x80;
        if (r.tag <= 0 || r.tag > 0xFF || t == 0u) {
            return false;
        }
        size_t set = start(d, SET), pair = start(d, SEQUENCE);
        if (t <= 16u) {
            if (r.type != MT_STRING) {
                return false;
            }
            if (t == 16u) {
                value(d, OID, oid_domain, sizeof oid_domain);
            } else {
                value(d, OID, (const uint8_t[]){0x55, 0x04, name_x[t - 1u]}, 3);
            }
            value(d, printable ? PRINTABLE : t == 16u ? IA5 : UTF8, r.data, r.len);
        } else if (t <= 22u && r.type == MT_UINT && !printable) {
            uint8_t oid[sizeof oid_matter];
            char    text[16];
            memcpy(oid, oid_matter, sizeof oid);
            oid[sizeof oid - 1u] = (uint8_t)(t - 16u);
            value(d, OID, oid, sizeof oid);
            value(d, UTF8, text, hex(text, r.value, t == 22u ? 8u : 16u));
            if (c != NULL) {
                if (t == 17u) {
                    c->node = r.value;
                } else if (t == 19u) {
                    c->names_icac = true;
                } else if (t == 20u) {
                    c->names_root = true;
                } else if (t == 21u) {
                    c->fabric = r.value;
                } else if (t == 22u) {
                    if (cats == 3u || r.value > UINT32_MAX) {
                        return false;
                    }
                    c->cats[cats++] = (uint32_t)r.value;
                }
            }
        } else {
            return false;
        }
        end(d, pair);
        end(d, set);
    }
    end(d, all);
    return !r.bad;
}

static void digits(char *out, unsigned v, unsigned n) {
    while (n-- > 0u) {
        out[n] = (char)('0' + v % 10u);
        v /= 10u;
    }
}

/* Seconds since 2000 as X.509 writes a time. 0 as an end is "never". */
static void time_put(struct der *d, uint32_t s, bool is_end) {
    char t[15];
    if (s == 0u && is_end) {
        value(d, 0x18u, "99991231235959Z", 15);
        return;
    }
    unsigned day = s / 86400u, sec = s % 86400u, year = 2000, month = 0;
    for (;; year++) {
        unsigned n = year % 4u == 0u && year != 2100u ? 366u : 365u;
        if (day < n) {
            break;
        }
        day -= n;
    }
    for (;; month++) {
        unsigned n = month == 1u ? (year % 4u == 0u && year != 2100u ? 29u : 28u)
                                 : 30u + ((0xAD5u >> month) & 1u);
        if (day < n) {
            break;
        }
        day -= n;
    }
    digits(t, year, 4);
    digits(t + 4, month + 1u, 2);
    digits(t + 6, day + 1u, 2);
    digits(t + 8, sec / 3600u, 2);
    digits(t + 10, sec / 60u % 60u, 2);
    digits(t + 12, sec % 60u, 2);
    t[14] = 'Z';
    if (year < 2050u) {
        value(d, 0x17u, t + 2, 13);
    } else {
        value(d, 0x18u, t, 15);
    }
}

static bool extension(struct der *d, const struct mt_reader *r, struct mt_cert *c) {
    /* 2.5.29.x of the extensions 1 to 5, and whether each is critical. */
    static const uint8_t x[5] = {19, 15, 37, 14, 35};
    if (r->tag == 6) { /* one that is not known: as it is, and not if it matters */
        if (r->type != MT_BYTES) {
            return false;
        }
        static const uint8_t critical[3] = {BOOLEAN, 1, 0xFF};
        for (size_t i = 0; i + 3u <= r->len; i++) {
            if (memcmp(r->data + i, critical, 3) == 0) {
                return false;
            }
        }
        bytes(d, r->data, r->len);
        return true;
    }
    if (r->tag < 1 || r->tag > 5) {
        return false;
    }
    size_t ext = start(d, SEQUENCE);
    value(d, OID, (const uint8_t[]){0x55, 0x1d, x[r->tag - 1]}, 3);
    if (r->tag <= 3) {
        value(d, BOOLEAN, (const uint8_t[]){0xFF}, 1);
    }
    size_t           octets = start(d, OCTETS);
    struct mt_reader in;
    if (r->tag == 1) {
        if (r->type != MT_STRUCT || !mt_enter(r, &in)) {
            return false;
        }
        size_t seq = start(d, SEQUENCE);
        while (mt_next(&in)) {
            if (in.tag == 1 && in.type == MT_BOOL) {
                c->is_ca = in.value != 0u;
                if (c->is_ca) {
                    value(d, BOOLEAN, (const uint8_t[]){0xFF}, 1);
                }
            } else if (in.tag == 2 && mt_is_uint(&in, 127)) {
                c->path_len = (int8_t)in.value;
                value(d, INTEGER, (const uint8_t[]){(uint8_t)in.value}, 1);
            } else {
                return false;
            }
        }
        end(d, seq);
        if (in.bad) {
            return false;
        }
    } else if (r->tag == 2) {
        if (!mt_is_uint(r, 0x1FF) || r->value == 0u) {
            return false;
        }
        c->usage     = (uint16_t)r->value;
        uint8_t b[3] = {0};
        for (unsigned i = 0; i < 9u; i++) {
            if ((c->usage >> i & 1u) != 0u) {
                b[1u + i / 8u] |= (uint8_t)(0x80u >> i % 8u);
                b[0] = (uint8_t)(7u - i % 8u); /* bits at the end that are not used */
            }
        }
        value(d, BITS, b, c->usage > 0xFFu ? 3 : 2);
    } else if (r->tag == 3) {
        if (r->type != MT_ARRAY || !mt_enter(r, &in)) {
            return false;
        }
        size_t seq = start(d, SEQUENCE);
        while (mt_next(&in)) {
            static const uint8_t last[6] = {1, 2, 3, 4, 8, 9};
            if (!mt_is_uint(&in, 6) || in.value == 0u) {
                return false;
            }
            c->purposes |= (uint8_t)(1u << in.value);
            value(d,
                  OID,
                  (const uint8_t[]){0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, last[in.value - 1u]},
                  8);
        }
        end(d, seq);
        if (in.bad) {
            return false;
        }
    } else {
        if (!mt_is_bytes(r, 20, 20)) {
            return false;
        }
        if (r->tag == 4) {
            c->skid = r->data;
            value(d, OCTETS, r->data, 20);
        } else {
            c->akid    = r->data;
            size_t seq = start(d, SEQUENCE);
            value(d, 0x80u, r->data, 20);
            end(d, seq);
        }
    }
    end(d, octets);
    end(d, ext);
    return true;
}

static bool parse(struct der *d, struct mt_cert *c, struct mt_reader *r) {
    size_t tbs = start(d, SEQUENCE), seq;
    bytes(d, (const uint8_t[]){0xA0, 3, INTEGER, 1, 2}, 5); /* version 3 */
    if (!mt_next(r) || r->tag != 1 || !mt_is_bytes(r, 1, 20)) {
        return false;
    }
    value(d, INTEGER, r->data, r->len);
    if (!mt_next(r) || r->tag != 2 || !mt_is_uint(r, 1) || r->value != 1u) {
        return false;
    }
    seq = start(d, SEQUENCE);
    value(d, OID, oid_ecdsa_sha256, sizeof oid_ecdsa_sha256);
    end(d, seq);
    if (!mt_next(r) || r->tag != 3 || !name(d, r, NULL)) {
        return false;
    }
    c->issuer   = r->data;
    c->issuer_n = (uint16_t)r->len;
    seq         = start(d, SEQUENCE);
    for (int tag = 4; tag <= 5; tag++) {
        if (!mt_next(r) || r->tag != tag || !mt_is_uint(r, UINT32_MAX)) {
            return false;
        }
        time_put(d, (uint32_t)r->value, tag == 5);
    }
    end(d, seq);
    if (!mt_next(r) || r->tag != 6 || !name(d, r, c)) {
        return false;
    }
    c->subject   = r->data;
    c->subject_n = (uint16_t)r->len;
    for (int tag = 7; tag <= 8; tag++) { /* an EC key, on P-256 */
        if (!mt_next(r) || r->tag != tag || !mt_is_uint(r, 1) || r->value != 1u) {
            return false;
        }
    }
    if (!mt_next(r) || r->tag != 9 || !mt_is_bytes(r, MT_POINT, MT_POINT)) {
        return false;
    }
    c->pub     = r->data;
    seq        = start(d, SEQUENCE);
    size_t alg = start(d, SEQUENCE);
    value(d, OID, oid_ec_key, sizeof oid_ec_key);
    value(d, OID, oid_p256, sizeof oid_p256);
    end(d, alg);
    bytes(d, (const uint8_t[]){BITS, 1u + MT_POINT, 0}, 3);
    bytes(d, c->pub, MT_POINT);
    end(d, seq);
    struct mt_reader in;
    if (!mt_next(r) || r->tag != 10 || r->type != MT_LIST || !mt_enter(r, &in)) {
        return false;
    }
    size_t   outer = start(d, 0xA3u);
    unsigned seen  = 0;
    seq            = start(d, SEQUENCE);
    while (mt_next(&in)) {
        if (in.tag < 1 || in.tag > 6 || (in.tag < 6 && (seen >> in.tag & 1u) != 0u)
            || !extension(d, &in, c)) {
            return false;
        }
        seen |= 1u << in.tag;
    }
    end(d, seq);
    end(d, outer);
    end(d, tbs);
    if (in.bad || !mt_next(r) || r->tag != 11 || !mt_is_bytes(r, MT_SIG, MT_SIG)) {
        return false;
    }
    c->sig = r->data;
    return !mt_next(r) && !r->bad && !d->full && c->skid != NULL && c->akid != NULL;
}

/* A function of its own, so that its buffer is gone from the stack before any
 * P-256 step. */
__attribute__((noinline)) bool
mt_cert_read(struct mt_cert *c, const uint8_t *p, size_t n, enum mt_cert_kind kind) {
    struct der       d;
    struct mt_reader r;
    d.n    = 0;
    d.full = false;
    memset(c, 0, sizeof *c);
    c->path_len = -1;
    if (n > MT_CERT_MAX || !mt_open(&r, p, n, MT_STRUCT) || !parse(&d, c, &r)) {
        return false;
    }
    mt_sha256(d.p, d.n, c->hash);
    if (kind == MT_CERT_NODE) {
        /* 0 and numbers from 0xFFFFFFF000000000 on are not nodes. */
        return !c->is_ca && c->node != 0u && c->node < 0xFFFFFFF000000000u && c->fabric != 0u
               && (c->usage & 1u) != 0u && (c->purposes & 6u) == 6u;
    }
    return c->is_ca && (c->usage & 0x20u) != 0u && c->node == 0u
           && (kind == MT_CERT_ROOT ? c->names_root : c->names_icac);
}

bool mt_cert_is_by(const struct mt_cert *c, const struct mt_cert *by) {
    return c->issuer_n == by->subject_n && memcmp(c->issuer, by->subject, c->issuer_n) == 0
           && memcmp(c->akid, by->skid, 20) == 0;
}

size_t mt_sig_der(const uint8_t sig[MT_SIG], uint8_t out[72]) {
    size_t n = 2;
    for (unsigned i = 0; i < 2u; i++) {
        const uint8_t *v = sig + 32u * i;
        size_t         k = 32;
        while (k > 1u && *v == 0u) {
            v++;
            k--;
        }
        bool pad = (*v & 0x80u) != 0u;
        out[n++] = INTEGER;
        out[n++] = (uint8_t)(k + pad);
        if (pad) {
            out[n++] = 0;
        }
        memcpy(out + n, v, k);
        n += k;
    }
    out[0] = SEQUENCE;
    out[1] = (uint8_t)(n - 2u);
    return n;
}
