#ifndef FRAMEWORK_CRC32_H
#define FRAMEWORK_CRC32_H

/* CRC-32 (IEEE 802.3, reflected, as zlib), for the records the framework
 * keeps. Bitwise, so no table takes flash or RAM. */

#include <stddef.h>
#include <stdint.h>

static inline uint32_t framework_crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (unsigned b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

#endif
