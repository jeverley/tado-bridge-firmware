/* What the bridge provides to the bridge framework
 * (bridge/include/bridge_port.h), but for the storage (port_flash.c), sending
 * (src/server/session.c, or coord_port.c with no server) and the status
 * page's build and uptime (src/status/status_tcp.c). */
#include "bridge_network.h"
#include "bridge_port.h"

#include "devlist.h"
#include "log.h"
#include "rng.h"
#include "server_mode.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

#if !BRIDGE_FRAMEWORK
#error "the bridge framework is built only with BRIDGE_FRAMEWORK=1"
#endif
#if BRIDGE_COORDINATOR != SERVER_MODE_NONE
#error "the framework runs the home when there is no server, and only then"
#endif

/* It guards copies of at most the arena (2560 B): microseconds, shorter than
 * an SPI1 transaction's critical section (src/spi1.c). */
void port_lock(void) {
    taskENTER_CRITICAL();
}

void port_unlock(void) {
    taskEXIT_CRITICAL();
}

bool port_device_get(unsigned slot, struct port_device *out) {
    struct devlist_slot s;
    if (slot >= devlist_count()) {
        return false;
    }
    /* The radio task may change the list meanwhile (higher priority): ask
     * again, or a device would seem to have left its network. */
    for (unsigned t = 0; t < 4u; t++) {
        if (devlist_slot(slot, &s)) {
            memcpy(out->iid, s.iid, 8);
            memcpy(out->serial, s.serial, 8);
            out->removed = s.removed;
            out->gen     = s.gen;
            return true;
        }
    }
    return false;
}

/* tado's serials live with the device list, which keeps them over a
 * restart. The radio task takes a new one at its next loop. */
void port_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    (void)devlist_serial(slot, iid, serial);
}

void port_random_get(uint8_t *out, size_t n) {
    rng_bytes(out, n);
}

void port_log_write(const char *line) {
    log_line(line);
}
