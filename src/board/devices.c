/* The devices of the home (src/board/devices.h). */
#include "devices.h"

#include "devlist.h"
#include "link.h"
#include "log.h"
#include "radio.h"
#include "relay.h"
#if BRIDGE_FRAMEWORK
#include "bridge_port.h"
#endif

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

_Static_assert(MEMBERS_MAX == RELAY_PEERS, "as many members as the relay's devices");
static struct members table;

/* The devices of the device list (#61) are members from the start: once, as
 * soon as the radio task has published the list it loaded at boot (right
 * after network_boot(), long before a session can carry a downlink). */
static void load(uint32_t now_ms) {
    static bool done;
    if (done || !devlist_ready()) {
        return;
    }
    done       = true;
    unsigned n = devlist_count(), got = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t ll[16] = {0xFE, 0x80};
        bool    ok     = false;
        /* The radio task may append meanwhile (higher priority): ask again. */
        for (unsigned t = 0; t < 4u && !ok; t++) {
            ok = devlist_entry(i, ll + 8);
        }
        if (ok) {
            members_heard(&table, ll, now_ms);
            got++;
        }
    }
    LOG("devices: %u of %u devices of the device list are devices of our network from the start",
        got,
        n);
}

struct members *devices(uint32_t now_ms) {
    load(now_ms);
    return &table;
}

bool devices_message_send(const uint8_t  ipv6[16],
                          uint16_t       udp_port,
                          const uint8_t *coap,
                          size_t         len) {
    if (!members_has(devices((uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS), ipv6)) {
        return false;
    }
    bool queued = link_message_put(ipv6, udp_port, coap, len);
    radio_notify_link();
    return queued;
}

#if BRIDGE_FRAMEWORK
/* The framework's message to a device, its own or the server's
 * (bridge/include/bridge_port.h). */
bool port_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    uint8_t ipv6[16] = {0xFE, 0x80};
    memcpy(ipv6 + 8, iid, 8);
    return devices_message_send(ipv6, udp_port, coap, len);
}
#endif
