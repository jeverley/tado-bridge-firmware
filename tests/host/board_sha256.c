/* The board's SHA-256 (bridge/include/board_interface.h) for the host tests, from the same mbedTLS
 * as the firmware's. */
#include "board_interface.h"

#include "mbedtls/sha256.h"

void board_sha256_get(const uint8_t *p, size_t n, uint8_t out[32]) {
    (void)mbedtls_sha256(p, n, out, 0);
}
