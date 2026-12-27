#include "mt_crypto.h"

#include "matter_port.h"

#include "mbedtls/ccm.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"

#include <string.h>

/* The two points that the standard's SPAKE2+ mixes in (RFC 9383, P-256). */
const uint8_t mt_spake_m[MT_POINT] = {
    0x04, 0x88, 0x6e, 0x2f, 0x97, 0xac, 0xe4, 0x6e, 0x55, 0xba, 0x9d, 0xd7, 0x24,
    0x25, 0x79, 0xf2, 0x99, 0x3b, 0x64, 0xe1, 0x6e, 0xf3, 0xdc, 0xab, 0x95, 0xaf,
    0xd4, 0x97, 0x33, 0x3d, 0x8f, 0xa1, 0x2f, 0x5f, 0xf3, 0x55, 0x16, 0x3e, 0x43,
    0xce, 0x22, 0x4e, 0x0b, 0x0e, 0x65, 0xff, 0x02, 0xac, 0x8e, 0x5c, 0x7b, 0xe0,
    0x94, 0x19, 0xc7, 0x85, 0xe0, 0xca, 0x54, 0x7d, 0x55, 0xa1, 0x2e, 0x2d, 0x20};
const uint8_t mt_spake_n[MT_POINT] = {
    0x04, 0xd8, 0xbb, 0xd6, 0xc6, 0x39, 0xc6, 0x29, 0x37, 0xb0, 0x4d, 0x99, 0x7f,
    0x38, 0xc3, 0x77, 0x07, 0x19, 0xc6, 0x29, 0xd7, 0x01, 0x4d, 0x49, 0xa2, 0x4b,
    0x4f, 0x98, 0xba, 0xa1, 0x29, 0x2b, 0x49, 0x07, 0xd6, 0x0a, 0xa6, 0xbf, 0xad,
    0xe4, 0x50, 0x08, 0xa6, 0x36, 0x33, 0x7f, 0x51, 0x68, 0xc6, 0x4d, 0x9b, 0xd3,
    0x60, 0x34, 0x80, 0x8c, 0xd5, 0x64, 0x49, 0x0b, 0x1e, 0x65, 0x6e, 0xdb, 0xe7};

static int rng(void *ctx, unsigned char *out, size_t n) {
    (void)ctx;
    matter_port_random(out, n);
    return 0;
}

void mt_sha256(const void *p, size_t n, uint8_t out[MT_HASH]) {
    (void)mbedtls_sha256(p, n, out, 0);
}

void mt_hmac(const uint8_t *key, size_t key_n, const void *p, size_t n, uint8_t out[MT_HASH]) {
    (void)mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, key_n, p, n, out);
}

void mt_hkdf(const void *key,
             size_t      key_n,
             const void *salt,
             size_t      salt_n,
             const char *info,
             uint8_t    *out,
             size_t      n) {
    (void)mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                       salt,
                       salt_n,
                       key,
                       key_n,
                       (const unsigned char *)info,
                       strlen(info),
                       out,
                       n);
}

bool mt_equal(const void *a, const void *b, size_t n) {
    return mbedtls_ct_memcmp(a, b, n) == 0;
}

void mt_wipe(void *p, size_t n) {
    mbedtls_platform_zeroize(p, n);
}

bool mt_seal(const uint8_t  key[MT_KEY],
             const uint8_t  nonce[13],
             const uint8_t *aad,
             size_t         aad_n,
             uint8_t       *p,
             size_t         n) {
    mbedtls_ccm_context c;
    mbedtls_ccm_init(&c);
    bool ok =
        mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, key, 8u * MT_KEY) == 0
        && mbedtls_ccm_encrypt_and_tag(&c, n, nonce, 13, aad, aad_n, p, p, p + n, MT_TAG) == 0;
    mbedtls_ccm_free(&c);
    return ok;
}

bool mt_unseal(const uint8_t  key[MT_KEY],
               const uint8_t  nonce[13],
               const uint8_t *aad,
               size_t         aad_n,
               uint8_t       *p,
               size_t         n) {
    mbedtls_ccm_context c;
    mbedtls_ccm_init(&c);
    bool ok = mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, key, 8u * MT_KEY) == 0
              && mbedtls_ccm_auth_decrypt(&c, n, nonce, 13, aad, aad_n, p, p, p + n, MT_TAG) == 0;
    mbedtls_ccm_free(&c);
    return ok;
}

/* What every operation on the curve uses. */
struct curve {
    mbedtls_ecp_group g;
    mbedtls_ecp_point a, b;
    mbedtls_mpi       k, s;
};

static bool curve_init(struct curve *c) {
    mbedtls_ecp_group_init(&c->g);
    mbedtls_ecp_point_init(&c->a);
    mbedtls_ecp_point_init(&c->b);
    mbedtls_mpi_init(&c->k);
    mbedtls_mpi_init(&c->s);
    return mbedtls_ecp_group_load(&c->g, MBEDTLS_ECP_DP_SECP256R1) == 0;
}

static bool curve_free(struct curve *c, bool ok) {
    mbedtls_ecp_group_free(&c->g);
    mbedtls_ecp_point_free(&c->a);
    mbedtls_ecp_point_free(&c->b);
    mbedtls_mpi_free(&c->k);
    mbedtls_mpi_free(&c->s);
    return ok;
}

/* A point from outside is on the curve, or refused. */
static bool point_read(struct curve *c, mbedtls_ecp_point *p, const uint8_t in[MT_POINT]) {
    return in[0] == 0x04 && mbedtls_ecp_point_read_binary(&c->g, p, in, MT_POINT) == 0
           && mbedtls_ecp_check_pubkey(&c->g, p) == 0;
}

static bool point_write(struct curve *c, const mbedtls_ecp_point *p, uint8_t out[MT_POINT]) {
    size_t n = 0;
    return mbedtls_ecp_point_write_binary(&c->g, p, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, out, MT_POINT)
               == 0
           && n == MT_POINT;
}

bool mt_p256_key(uint8_t priv[MT_PRIV], uint8_t pub[MT_POINT]) {
    struct curve c;
    bool ok = curve_init(&c) && mbedtls_ecp_gen_keypair(&c.g, &c.k, &c.a, rng, NULL) == 0
              && mbedtls_mpi_write_binary(&c.k, priv, MT_PRIV) == 0 && point_write(&c, &c.a, pub);
    return curve_free(&c, ok);
}

bool mt_p256_mul(const uint8_t k[MT_PRIV], const uint8_t point[MT_POINT], uint8_t out[MT_POINT]) {
    struct curve c;
    bool         ok = curve_init(&c) && point_read(&c, &c.a, point)
                      && mbedtls_mpi_read_binary(&c.k, k, MT_PRIV) == 0
                      && mbedtls_ecp_mul(&c.g, &c.b, &c.k, &c.a, rng, NULL) == 0
                      && point_write(&c, &c.b, out);
    return curve_free(&c, ok);
}

bool mt_p256_mul_base(const uint8_t k[MT_PRIV], uint8_t out[MT_POINT]) {
    struct curve c;
    bool         ok = curve_init(&c) && mbedtls_mpi_read_binary(&c.k, k, MT_PRIV) == 0
                      && mbedtls_ecp_mul(&c.g, &c.b, &c.k, &c.g.G, rng, NULL) == 0
                      && point_write(&c, &c.b, out);
    return curve_free(&c, ok);
}

bool mt_p256_sign(const uint8_t priv[MT_PRIV], const uint8_t hash[MT_HASH], uint8_t sig[MT_SIG]) {
    struct curve c;
    mbedtls_mpi  r;
    mbedtls_mpi_init(&r);
    bool ok = curve_init(&c) && mbedtls_mpi_read_binary(&c.k, priv, MT_PRIV) == 0
              && mbedtls_ecdsa_sign(&c.g, &r, &c.s, &c.k, hash, MT_HASH, rng, NULL) == 0
              && mbedtls_mpi_write_binary(&r, sig, 32) == 0
              && mbedtls_mpi_write_binary(&c.s, sig + 32, 32) == 0;
    mbedtls_mpi_free(&r);
    return curve_free(&c, ok);
}

bool mt_p256_verify(const uint8_t pub[MT_POINT],
                    const uint8_t hash[MT_HASH],
                    const uint8_t sig[MT_SIG]) {
    struct curve c;
    bool         ok = curve_init(&c) && point_read(&c, &c.a, pub)
                      && mbedtls_mpi_read_binary(&c.k, sig, 32) == 0
                      && mbedtls_mpi_read_binary(&c.s, sig + 32, 32) == 0
                      && mbedtls_ecdsa_verify(&c.g, hash, MT_HASH, &c.a, &c.k, &c.s) == 0;
    return curve_free(&c, ok);
}

bool mt_p256_add(const uint8_t a[MT_POINT],
                 const uint8_t b[MT_POINT],
                 bool          minus,
                 uint8_t       out[MT_POINT]) {
    struct curve      c;
    mbedtls_ecp_point sum;
    mbedtls_ecp_point_init(&sum);
    /* Times 1 and -1, which mbedTLS does without a multiplication. The
     * secret multiplications are never given to mbedtls_ecp_muladd(), as its
     * time tells about them. */
    bool ok = curve_init(&c) && point_read(&c, &c.a, a) && point_read(&c, &c.b, b)
              && mbedtls_mpi_lset(&c.k, 1) == 0 && mbedtls_mpi_lset(&c.s, minus ? -1 : 1) == 0
              && mbedtls_ecp_muladd(&c.g, &sum, &c.k, &c.a, &c.s, &c.b) == 0
              && !mbedtls_ecp_is_zero(&sum) && point_write(&c, &sum, out);
    mbedtls_ecp_point_free(&sum);
    return curve_free(&c, ok);
}

bool mt_spake_secrets(uint32_t       code,
                      const uint8_t *salt,
                      size_t         salt_n,
                      unsigned       rounds,
                      uint8_t        w0[MT_PRIV],
                      uint8_t        w1[MT_PRIV]) {
    const uint8_t pass[4] = {
        (uint8_t)code, (uint8_t)(code >> 8), (uint8_t)(code >> 16), (uint8_t)(code >> 24)};
    uint8_t      ws[80];
    struct curve c;
    bool         ok = mbedtls_pkcs5_pbkdf2_hmac_ext(
                          MBEDTLS_MD_SHA256, pass, sizeof pass, salt, salt_n, rounds, sizeof ws, ws)
                      == 0;
    ok              = curve_init(&c) && ok;
    for (unsigned i = 0; i < 2u && ok; i++) {
        ok = mbedtls_mpi_read_binary(&c.k, ws + 40u * i, 40) == 0
             && mbedtls_mpi_mod_mpi(&c.k, &c.k, &c.g.N) == 0
             && mbedtls_mpi_write_binary(&c.k, i == 0u ? w0 : w1, MT_PRIV) == 0;
    }
    mt_wipe(ws, sizeof ws);
    return curve_free(&c, ok);
}
