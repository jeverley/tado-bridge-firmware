/* What the core calls on a local protocol (src/local_protocol.h), in an image
 * that has none: the framework then only keeps its model, shows the status
 * page and, with no server, runs the home.
 * An image with a protocol builds that protocol's own calls instead. */
#include "local_protocol.h"

#include "bridge.h"

#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

void local_protocol_boot(void) {
    while (!bridge_kvs_is_ready()) {
        watchdog_checkin(WDG_NET);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

bool local_protocol_poll(struct netif *netif, bool has_addr) {
    (void)netif;
    (void)has_addr;
    if (bridge_kvs_reset_is_pending()) {
        bridge_kvs_reset_apply(xTaskGetTickCount());
    }
    return false;
}

uint32_t local_protocol_next_ms(void) {
    return UINT32_MAX;
}

void local_protocol_address_changed(void) {}

/* What a protocol of an earlier image kept goes with either reset (bridge_reset()). */
void local_protocol_reset_request(bool everything) {
    static const uint8_t drop[] = {BRIDGE_KVS_DOMAIN_FRAMEWORK};
    bridge_kvs_reset_request(drop, everything ? sizeof drop : 0u);
}
