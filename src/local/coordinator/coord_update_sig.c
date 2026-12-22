/* The signature check of the bridge's update with no server
 * (src/local/coordinator/coord_update.h): ECDSA on P-256 with SHA-256, with
 * the mbedTLS that also checks a server's certificate in other images. */
#include "coord_update.h"

#include "mbedtls/ecdsa.h"
#include "mbedtls/sha256.h"

#include <string.h>

/* The curve and the key as a point on it. */
static bool load(mbedtls_ecp_group *g, mbedtls_ecp_point *q, const uint8_t key[COORD_UPDATE_KEY]) {
    uint8_t p[1u + COORD_UPDATE_KEY] = {0x04}; /* uncompressed: x, y */
    memcpy(p + 1, key, COORD_UPDATE_KEY);
    return mbedtls_ecp_group_load(g, MBEDTLS_ECP_DP_SECP256R1) == 0
           && mbedtls_ecp_point_read_binary(g, q, p, sizeof p) == 0
           && mbedtls_ecp_check_pubkey(g, q) == 0;
}

bool coord_update_key_ok(const uint8_t key[COORD_UPDATE_KEY]) {
    mbedtls_ecp_group g;
    mbedtls_ecp_point q;
    mbedtls_ecp_group_init(&g);
    mbedtls_ecp_point_init(&q);
    bool ok = load(&g, &q, key);
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&g);
    return ok;
}

bool coord_update_verify(const uint8_t  key[COORD_UPDATE_KEY],
                         const uint8_t  sig[COORD_UPDATE_SIG],
                         const uint8_t *m,
                         size_t         n) {
    uint8_t           hash[32];
    mbedtls_ecp_group g;
    mbedtls_ecp_point q;
    mbedtls_mpi       r, s;
    mbedtls_ecp_group_init(&g);
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    /* mbedtls_ecdsa_verify() refuses an r or s outside 1..N-1. */
    bool ok = load(&g, &q, key) && mbedtls_sha256(m, n, hash, 0) == 0
              && mbedtls_mpi_read_binary(&r, sig, 32) == 0
              && mbedtls_mpi_read_binary(&s, sig + 32, 32) == 0
              && mbedtls_ecdsa_verify(&g, hash, sizeof hash, &q, &r, &s) == 0;
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&g);
    return ok;
}
