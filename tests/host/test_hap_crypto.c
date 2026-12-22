/* The HomeKit ADK's crypto backend, ported to mbedTLS 3.6
 * (src/homekit/hap_crypto_mbedtls3.c, docs/homekit.md "HomeKit stack").
 *
 * Apple's own test, vendor/HomeKitADK/Tests/HAPCryptoTest.c, runs first and
 * unchanged: Ed25519, X25519, SRP-6a (verifier, public key, session key, M1,
 * M2), ChaCha20-Poly1305, AES-CTR, HKDF-SHA512 and HMAC-SHA1, against the
 * vectors in the ADK. It aborts on the first wrong answer. Apple's test has
 * no vector for PBKDF2-HMAC-SHA1, the one function whose body the port
 * rewrote rather than renamed (mbedTLS 3.6 dropped the call the ADK made),
 * so the RFC 6070 vectors follow. */
#define main hap_crypto_test_main
#include "Tests/HAPCryptoTest.c"
#undef main

#include "test.h"

#include <stdlib.h>

/* The firmware's mbedTLS allocates through tls_calloc() and tls_free()
 * (src/tado_mbedtls_config.h), from the FreeRTOS heap. Here they come from
 * the host heap, and count, so that the test reports the most mbedTLS held
 * at once: a first figure for the heap a HomeKit pairing needs. */
static size_t heap_now, heap_peak;

void *tls_calloc(size_t n, size_t size) {
    if (size != 0 && n > (SIZE_MAX - sizeof(max_align_t)) / size) {
        return NULL;
    }
    size_t bytes = n * size;
    max_align_t *p = calloc(1, sizeof(max_align_t) + bytes);
    if (p == NULL) {
        return NULL;
    }
    *(size_t *) p = bytes;
    heap_now += bytes;
    if (heap_now > heap_peak) {
        heap_peak = heap_now;
    }
    return p + 1;
}

void tls_free(void *ptr) {
    if (ptr != NULL) {
        max_align_t *p = (max_align_t *) ptr - 1;
        heap_now -= *(size_t *) p;
        free(p);
    }
}

/* Every long step of SRP must be preceded by a pause (src/homekit/hap_crypto_port.h). */
static unsigned pauses;
void hap_crypto_port_pause(void) {
    pauses++;
}

/* And every curve operation by the shorter one. */
static unsigned breaths;
void hap_crypto_port_breathe(void) {
    breaths++;
}

static void check_pauses(void) {
    static uint8_t s[SRP_PREMASTER_SECRET_BYTES], a[SRP_PUBLIC_KEY_BYTES], v[SRP_VERIFIER_BYTES];
    uint8_t salt[SRP_SALT_BYTES] = {1}, b[SRP_SECRET_KEY_BYTES] = {2};
    uint8_t u[SRP_SCRAMBLING_PARAMETER_BYTES] = {3};
    a[0] = 4;
    pauses = 0;
    HAP_srp_verifier(v, salt, (const uint8_t *) "u", 1, (const uint8_t *) "p", 1);
    CHECK_EQ(pauses, 1);
    HAP_srp_public_key(s, b, v);
    CHECK_EQ(pauses, 2);
    CHECK_EQ(HAP_srp_premaster_secret(s, a, b, u, v), 0);
    CHECK_EQ(pauses, 4);
    uint8_t sk[32] = {5}, pk[32], sig[64], r[32], base[32] = {9};
    breaths = 0;
    HAP_ed25519_public_key(pk, sk);
    CHECK_EQ(breaths, 1);
    HAP_ed25519_sign(sig, u, sizeof u, sk, pk);
    CHECK_EQ(breaths, 2);
    CHECK(HAP_ed25519_verify(sig, u, sizeof u, pk) == 0);
    CHECK_EQ(breaths, 3);
    HAP_X25519_scalarmult_base(r, sk);
    CHECK_EQ(breaths, 4);
    HAP_X25519_scalarmult(pk, sk, base);
    CHECK_EQ(breaths, 5);
    CHECK(memcmp(r, pk, 32) == 0);
}

/* A public key that gives no secret (https://cr.yp.to/ecdh.html#validate),
 * which anyone on the network can send, must not stop the bridge, and the
 * secret must not be one the sender can know. */
static void check_bad_keys(void) {
    static const uint8_t zero[X25519_BYTES];
    uint8_t n[X25519_SCALAR_BYTES], p[X25519_BYTES], r1[X25519_BYTES], r2[X25519_BYTES];
    memset(n, 7, sizeof n);
    for (unsigned k = 0; k < 4u; k++) {
        memset(p, k < 2u ? 0 : 0xff, sizeof p);
        p[0] = k < 2u ? (uint8_t) k : (uint8_t) (0xed - 2u + k); /* 0, 1, P, P + 1 */
        p[31] = k < 2u ? 0 : 0x7f;
        memset(r1, 0, sizeof r1);
        memset(r2, 0, sizeof r2);
        HAP_X25519_scalarmult(r1, n, p);
        HAP_X25519_scalarmult(r2, n, p);
        CHECK(memcmp(r1, zero, sizeof r1) != 0);
        CHECK(memcmp(r1, r2, sizeof r1) != 0);
    }
    memset(p, 0, sizeof p);
    p[0] = 9;
    HAP_X25519_scalarmult(r1, n, p);
    HAP_X25519_scalarmult_base(r2, n);
    CHECK_MEM(r1, r2, sizeof r1);
}

static void check_pbkdf2(const char *password, const char *salt, uint32_t count,
                         const uint8_t *want, size_t len) {
    uint8_t got[25];
    HAP_pbkdf2_hmac_sha1(got, len, (const uint8_t *) password, strlen(password),
                         (const uint8_t *) salt, strlen(salt), count);
    CHECK_MEM(got, want, len);
}

int main(void) {
    CHECK_EQ(hap_crypto_test_main(), 0);

    /* RFC 6070 section 2. */
    static const uint8_t c1[20] = { 0x0c, 0x60, 0xc8, 0x0f, 0x96, 0x1f, 0x0e, 0x71, 0xf3, 0xa9,
                                    0xb5, 0x24, 0xaf, 0x60, 0x12, 0x06, 0x2f, 0xe0, 0x37, 0xa6 };
    static const uint8_t c2[20] = { 0xea, 0x6c, 0x01, 0x4d, 0xc7, 0x2d, 0x6f, 0x8c, 0xcd, 0x1e,
                                    0xd9, 0x2a, 0xce, 0x1d, 0x41, 0xf0, 0xd8, 0xde, 0x89, 0x57 };
    static const uint8_t c4096[20] = { 0x4b, 0x00, 0x79, 0x01, 0xb7, 0x65, 0x48, 0x9a, 0xbe, 0xad,
                                       0x49, 0xd9, 0x26, 0xf7, 0x21, 0xd0, 0x65, 0xa4, 0x29, 0xc1 };
    static const uint8_t c25[25] = { 0x3d, 0x2e, 0xec, 0x4f, 0xe4, 0x1c, 0x84, 0x9b, 0x80,
                                     0xc8, 0xd8, 0x36, 0x62, 0xc0, 0xe4, 0x4a, 0x8b, 0x29,
                                     0x1a, 0x96, 0x4c, 0xf2, 0xf0, 0x70, 0x38 };
    check_pbkdf2("password", "salt", 1, c1, sizeof c1);
    check_pbkdf2("password", "salt", 2, c2, sizeof c2);
    check_pbkdf2("password", "salt", 4096, c4096, sizeof c4096);
    check_pbkdf2("passwordPASSWORDpassword", "saltSALTsaltSALTsaltSALTsaltSALTsalt", 4096, c25,
                 sizeof c25);

    check_pauses();
    check_bad_keys();

    CHECK_EQ(heap_now, 0);
    printf("test_hap_crypto: mbedTLS heap peak %zu bytes\n", heap_peak);
    return TEST_REPORT("test_hap_crypto");
}
