/* What this bridge gives the bridge framework's model of the home
 * (bridge/include/board_interface.h), but for the storage (storage.c). What
 * every image needs is in core.c. */
#include "board_interface.h"
#include "bridge_network.h"

#include "devlist.h"
#include "fwupd.h"
#include "rng.h"
#include "server_mode.h"

#include "FreeRTOS.h"
#include "mbedtls/sha256.h"
#include "task.h"

#if !BRIDGE_MODEL
#error "the model is built only with BRIDGE_MODEL=1"
#endif
#if BRIDGE_COORDINATOR != SERVER_MODE_NONE
#error "the framework runs the home when there is no server, and only then"
#endif

/* It guards copies of at most an arena (2 KB): microseconds, shorter than
 * an SPI1 transaction's critical section (src/spi1.c). */
void board_lock(void) {
    taskENTER_CRITICAL();
}

void board_unlock(void) {
    taskEXIT_CRITICAL();
}

/* tado's serials live with the device list, which keeps them over a
 * restart. The radio task takes a new one at its next loop. */
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    (void)devlist_serial(slot, iid, serial);
}

bool board_device_remove(const uint8_t iid[8]) {
    return devlist_remove_ask(iid);
}

void board_random_get(uint8_t *out, size_t n) {
    rng_bytes(out, n);
}

#if BRIDGE_COORDINATOR
void board_sha256_get(const uint8_t *p, size_t n, uint8_t out[32]) {
    (void)mbedtls_sha256(p, n, out, 0);
}
#endif

#if HOMEKIT || BRIDGE_RECORDS
bool board_image_is_confirmed(void) {
    struct fwupd_info i;
    fwupd_info(&i);
    return i.settled;
}
#endif
