#ifndef BRIDGE_CRC32_H
#define BRIDGE_CRC32_H

/* CRC-32 (IEEE 802.3, reflected, as zlib), for the records the framework
 * keeps. Bitwise, so no table takes flash or RAM. */

#include <stddef.h>
#include <stdint.h>

/* The CRC of what crc covers and then of p. That of nothing is 0. */
static inline uint32_t bridge_crc32_more(uint32_t crc, const uint8_t *p, size_t n) {
    uint32_t c = ~crc;
    while (n--) {
        c ^= *p++;
        for (unsigned b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

static inline uint32_t bridge_crc32(const uint8_t *p, size_t n) {
    return bridge_crc32_more(0, p, n);
}

#endif
