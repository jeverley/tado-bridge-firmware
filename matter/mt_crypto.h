#ifndef MT_CRYPTO_H
#define MT_CRYPTO_H

/* The cryptography of Matter, all of it mbedTLS's. A function that says
 * P-256 takes hundreds of milliseconds on the bridge: one for each pass. */

#include "mbedtls/sha256.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MT_KEY   16u /* an AES key */
#define MT_TAG   16u /* what proves a message, at its end */
#define MT_HASH  32u
#define MT_PRIV  32u
#define MT_POINT 65u /* uncompressed */
#define MT_SIG   64u /* r and s */

void mt_sha256(const void *p, size_t n, uint8_t out[MT_HASH]);
void mt_hmac(const uint8_t *key, size_t key_n, const void *p, size_t n, uint8_t out[MT_HASH]);
void mt_hkdf(const void *key,
             size_t      key_n,
             const void *salt,
             size_t      salt_n,
             const char *info,
             uint8_t    *out,
             size_t      n);
bool mt_equal(const void *a, const void *b, size_t n); /* takes as long for any difference */
void mt_wipe(void *p, size_t n);

/* In place: n bytes at p, and the tag after them. */
bool mt_seal(const uint8_t  key[MT_KEY],
             const uint8_t  nonce[13],
             const uint8_t *aad,
             size_t         aad_n,
             uint8_t       *p,
             size_t         n);
bool mt_unseal(const uint8_t  key[MT_KEY],
               const uint8_t  nonce[13],
               const uint8_t *aad,
               size_t         aad_n,
               uint8_t       *p,
               size_t         n);

/* P-256, each one long step. */
bool mt_p256_key(uint8_t priv[MT_PRIV], uint8_t pub[MT_POINT]);
bool mt_p256_mul(const uint8_t k[MT_PRIV], const uint8_t point[MT_POINT], uint8_t out[MT_POINT]);
bool mt_p256_mul_base(const uint8_t k[MT_PRIV], uint8_t out[MT_POINT]);
bool mt_p256_sign(const uint8_t priv[MT_PRIV], const uint8_t hash[MT_HASH], uint8_t sig[MT_SIG]);
bool mt_p256_verify(const uint8_t pub[MT_POINT],
                    const uint8_t hash[MT_HASH],
                    const uint8_t sig[MT_SIG]);
/* Short: a + b, or a - b. */
bool mt_p256_add(const uint8_t a[MT_POINT],
                 const uint8_t b[MT_POINT],
                 bool          minus,
                 uint8_t       out[MT_POINT]);

/* SPAKE2+: the two secrets of a setup code. Two steps in one. */
bool                 mt_spake_secrets(uint32_t       code,
                                      const uint8_t *salt,
                                      size_t         salt_n,
                                      unsigned       rounds,
                                      uint8_t        w0[MT_PRIV],
                                      uint8_t        w1[MT_PRIV]);
extern const uint8_t mt_spake_m[MT_POINT], mt_spake_n[MT_POINT];

#endif
