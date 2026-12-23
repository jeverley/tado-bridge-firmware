/* mbedTLS's allocator: the FreeRTOS heap (src/tado_mbedtls_config.h). In
 * every image, also one without src/server/tls.c (SERVER_MODE=none). */
#include "mbedtls/build_info.h"

#include "FreeRTOS.h"

#include <stddef.h>
#include <stdint.h>

/* pvPortMalloc(0) returns NULL and calls the malloc-failed hook, which
 * panics (src/hooks.c), so a zero-size request gets a dummy block. A real
 * shortage still panics: the heap is sized for the handshake peak
 * (docs/build.md, P4 TLS memory). */
static uint8_t zero_block;

void *tls_calloc(size_t n, size_t size) {
    if (n == 0u || size == 0u) {
        return &zero_block;
    }
    return pvPortCalloc(n, size);
}

void tls_free(void *p) {
    if (p != NULL && p != &zero_block) {
        vPortFree(p);
    }
}
