/* The devices of the home, for the net task: with a server and with none, and
 * sending to them (bridge/include/board_interface.h). The radio task has its
 * own table (src/link.c). */
#include "board_interface.h"

#include "devlist.h"
#include "link.h"
#include "log.h"
#include "members.h"
#include "radio.h"
#include "relay.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

_Static_assert(MEMBERS_MAX == RELAY_PEERS, "as many members as the relay's devices");
_Static_assert(BOARD_SEND_MAX == RELAY_COAP_MAX, "the longest message to a device");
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

struct members *board_devices_heard(void) {
    load((uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS);
    return &table;
}

bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    uint8_t ipv6[16] = {0xFE, 0x80};
    memcpy(ipv6 + 8, iid, 8);
    if (!members_has(board_devices_heard(), ipv6)) {
        return false;
    }
    bool queued = link_message_put(ipv6, udp_port, coap, len);
    radio_notify_link();
    return queued;
}
