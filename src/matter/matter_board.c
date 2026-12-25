/* Matter on this board (docs/matter.md): what the network task calls of a
 * local protocol, and what the stack needs besides the network.
 *
 * Step M1 is there to be measured. Nothing is kept over a restart yet, as the
 * storage for it is still to come, and the setup code goes to the debug log,
 * as the config page has no place for it yet. Not for use in a home. */
#include "local_protocol.h"
#include "matter_lwip.h"
#include "matter_port.h"

#include "bridge.h"

#include "log.h"
#include "rng.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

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
    if (!begun) {
        if (!has_addr) {
            return false;
        }
        begun = true;
        matter_init(now());
        char code[MATTER_CODE_MAX], qr[MATTER_QR_MAX];
        if (!matter_lwip_init(netif)) {
            LOG("matter: no room for its ports");
        } else if (matter_window_open(now(), 900, code, qr)) {
            LOG("matter: pairing for 15 minutes, code %s", code);
        }
    }
    matter_lwip_poll();
    more = matter_poll(now());
    return false; /* not at once, see below */
}

/* After a long step the loop waits for one tick, so that the housekeeping
 * task, which has a lower priority, can feed the watchdog. */
uint32_t local_protocol_next_ms(void) {
    return !begun ? UINT32_MAX : more ? 1u : matter_next_ms(now());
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

/* Until the framework has a place for records of this size. */
enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n) {
    (void)app;
    (void)what;
    (void)out;
    (void)max;
    *n = 0;
    return MATTER_IO_FAILED;
}

enum matter_io matter_port_write(unsigned                  app,
                                 enum matter_record        what,
                                 const struct matter_part *parts,
                                 unsigned                  n) {
    (void)app;
    (void)what;
    (void)parts;
    return n == 0u ? MATTER_IO_DONE : MATTER_IO_FAILED;
}
