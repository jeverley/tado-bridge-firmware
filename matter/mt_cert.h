#ifndef MT_CERT_H
#define MT_CERT_H

/* Certificates in Matter's own encoding. Their signature is over the X.509
 * form, which is put together here to check it. */

#include "mt_crypto.h"

#define MT_CERT_MAX 400u /* the standard's */

struct mt_cert {
    const uint8_t *issuer, *subject; /* as encoded */
    const uint8_t *pub;              /* MT_POINT */
    const uint8_t *skid, *akid;      /* 20 bytes each */
    const uint8_t *sig;              /* MT_SIG */
    uint16_t       issuer_n, subject_n;
    uint64_t       node, fabric;           /* 0: not in the subject */
    bool           names_root, names_icac; /* whose number may be 0 */
    uint32_t       cats[3];
    bool           is_ca;
    int8_t         path_len; /* -1: no limit */
    uint16_t       usage;
    uint8_t        purposes; /* bit n: purpose n */
    uint8_t        hash[MT_HASH];
};

enum mt_cert_kind { MT_CERT_ROOT, MT_CERT_ICAC, MT_CERT_NODE };

/* Reads it, checks that it can be one of that kind, and works out the hash
 * that is signed. It points into p. */
bool mt_cert_read(struct mt_cert *c, const uint8_t *p, size_t n, enum mt_cert_kind kind);
/* The names and key numbers say that `by` issued it. The signature is then to
 * be checked with mt_p256_verify(by->pub, c->hash, c->sig). */
bool mt_cert_is_by(const struct mt_cert *c, const struct mt_cert *by);

/* The signature as X.509 has it, at most 72 bytes. */
size_t mt_sig_der(const uint8_t sig[MT_SIG], uint8_t out[72]);

#endif
