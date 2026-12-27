/* Matter on this board (docs/matter.md): what the network task calls of a
 * local protocol, and what the stack needs besides the network. Its apps and
 * the setup code are on the config page alone (matter/mt_page.c). */
#include "local_protocol.h"
#include "matter_lwip.h"
#include "matter_port.h"

#include "bridge.h"
#include "bridge_records.h"

#include "log.h"
#include "rng.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include <libopencm3/stm32/rcc.h>

static bool begun, more;

static uint32_t now(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

void local_protocol_boot(void) {
    while (!bridge_kvs_is_ready()) {
        watchdog_checkin(WDG_NET);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

bool local_protocol_poll(struct netif *netif, bool has_addr) {
    if (bridge_kvs_reset_is_pending()) {
        bridge_kvs_reset_apply(now());
    }
    if (bridge_kvs_reset_is_applied()) {
        return false; /* the apps are being forgotten, and the restart follows */
    }
    if (!begun) {
        if (!has_addr) {
            return false;
        }
        begun = true;
        matter_init(now());
        if (!matter_lwip_init(netif)) {
            LOG("matter: no room for its ports");
        }
    }
    matter_lwip_poll();
    more = matter_poll(now());
    return false; /* not at once, see below */
}

/* After a long step the loop waits for one tick, so that the housekeeping
 * task, which has a lower priority, can feed the watchdog. */
uint32_t local_protocol_next_ms(void) {
    return !begun || bridge_kvs_reset_is_applied() ? UINT32_MAX : more ? 1u : matter_next_ms(now());
}

void local_protocol_address_changed(void) {
    if (begun) {
        matter_address_changed();
    }
}

void local_protocol_reset_request(bool everything) {
    static const uint8_t drop[] = {BRIDGE_KVS_DOMAIN_FRAMEWORK};
    bridge_kvs_reset_request(drop, everything ? sizeof drop : 0u);
}

void matter_port_random(void *out, size_t n) {
    rng_bytes(out, n);
}

void matter_port_log(const char *what, uint32_t value) {
    LOG("matter: %s %lu", what, (unsigned long)value);
}

/* A power cut sets the flag of a brown-out too, so it is asked for first. */
enum matter_boot matter_port_boot(void) {
    uint32_t csr = watchdog_reset_csr();
    return (csr & RCC_CSR_IWDGRSTF) != 0u  ? MATTER_BOOT_WATCHDOG
           : (csr & RCC_CSR_SFTRSTF) != 0u ? MATTER_BOOT_SOFTWARE
           : (csr & RCC_CSR_PORRSTF) != 0u ? MATTER_BOOT_POWER
           : (csr & RCC_CSR_BORRSTF) != 0u ? MATTER_BOOT_BROWNOUT
                                           : MATTER_BOOT_UNKNOWN;
}

/* The framework's records, three for each app and one more. */
_Static_assert(MATTER_RECORDS *MATTER_APPS < BRIDGE_RECORDS_MAX, "a place for each");
_Static_assert(MATTER_RECORD_MAX <= BRIDGE_RECORD_MAX, "and room in it");
static unsigned place(unsigned app, enum matter_record what) {
    return MATTER_RECORDS * app + (unsigned)what;
}

static enum matter_io answer(enum bridge_io io) {
    return io == BRIDGE_IO_DONE   ? MATTER_IO_DONE
           : io == BRIDGE_IO_BUSY ? MATTER_IO_BUSY
                                  : MATTER_IO_FAILED;
}

enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n) {
    return answer(bridge_record_read(place(app, what), out, max, n));
}

enum matter_io matter_port_write(unsigned                  app,
                                 enum matter_record        what,
                                 const struct matter_part *parts,
                                 unsigned                  n) {
    _Static_assert(MATTER_PARTS_MAX <= BRIDGE_RECORD_PARTS_MAX, "parts");
    struct bridge_part p[BRIDGE_RECORD_PARTS_MAX] = {{NULL, 0}};
    if (n == 0u) {
        return answer(bridge_record_remove(place(app, what)));
    }
    for (unsigned i = 0; i < n && i < BRIDGE_RECORD_PARTS_MAX; i++) {
        p[i] = (struct bridge_part){parts[i].p, parts[i].n};
    }
    return answer(bridge_record_write(place(app, what), p, n));
}
