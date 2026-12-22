/* mbedTLS configuration for a HOMEKIT=1 image (docs/homekit.md "HomeKit
 * stack"): the firmware's own src/tado_mbedtls_config.h, unchanged, plus the
 * primitives the HomeKit Accessory Protocol needs and nothing else uses.
 * Ed25519 is not in mbedTLS 3.6, so the ADK brings its own
 * (vendor/HomeKitADK/PAL/Crypto/MbedTLS/Ed25519, built inside
 * hap_crypto_mbedtls3.c). */
#ifndef HOMEKIT_MBEDTLS_CONFIG_H
#define HOMEKIT_MBEDTLS_CONFIG_H

#include "tado_mbedtls_config.h"

/* Pair Setup: SRP-6a with SHA-512 over the 3072-bit group, and the
 * session keys derived from it with HKDF-SHA512. The 3072-bit numbers fit
 * the default MBEDTLS_MPI_MAX_SIZE of 1024 bytes. */
#define MBEDTLS_SHA512_C
#define MBEDTLS_HKDF_C
/* Pair Verify: X25519 key agreement. */
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
/* Every message after pairing: ChaCha20-Poly1305. */
#define MBEDTLS_CHACHA20_C
#define MBEDTLS_POLY1305_C
#define MBEDTLS_CHACHAPOLY_C
/* HAP_aes_ctr and HAP_pbkdf2_hmac_sha1 are part of the ADK's crypto
 * interface. Neither is used on the IP transport alone, but keeping the
 * interface whole lets Apple's own crypto test run unchanged. */
#define MBEDTLS_CIPHER_MODE_CTR
#define MBEDTLS_PKCS5_C

/* The modular exponentiation window: only SRP uses it (the session has no
 * RSA). A window of 1 holds Pair Setup's heap peak at 8256 bytes instead of
 * mbedTLS's default 3 and 10560 bytes (tests/host/test_hap_crypto.c), at
 * some cost in time: its exponents are short (256 and 512 bits), so a few
 * hundred milliseconds on the F411 [I], measured at H1 (docs/homekit.md
 * Q3). */
#define MBEDTLS_MPI_WINDOW_SIZE 1

#endif
