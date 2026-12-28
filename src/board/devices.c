/* What the radio task's code (src/radio.h) gives the bridge framework: its
 * queues of messages, the device list, new devices, the pairing window and the
 * network's key (bridge/include/board_interface.h). The net task's side: one task
 * calls all of this. Every board that runs the radio code uses this file. */
#include "board_interface.h"

#include "ccm.h"
#include "devlist.h"
#include "link.h"
#include "log.h"
#include "members.h"
#include "network.h"
#include "pair_found.h"
#include "pair_remote.h"
#include "radio.h"
#include "relay.h"

#include "mbedtls/platform_util.h"

#include <string.h>

/* --- Devices and their messages ------------------------------------------------ */
_Static_assert(MEMBERS_MAX == RELAY_PEERS, "as many members as the relay's devices");
_Static_assert(MEMBERS_MAX == STORE_DEVLIST_MAX, "every slot of the device list is looked at");
_Static_assert(BOARD_SEND_MAX == RELAY_COAP_MAX, "the longest message to a device");

bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    uint8_t ipv6[16] = {0xFE, 0x80};
    if (!devlist_ready()) {
        return false; /* the radio task has not set up its queues yet */
    }
    memcpy(ipv6 + 8, iid, 8);
    bool queued = link_message_put(ipv6, udp_port, coap, len);
    radio_notify_link();
    return queued;
}

bool board_uplink_peek(struct board_uplink *out) {
    static uint8_t     msg[RELAY_MSG_MAX];
    struct relay_frame f;
    size_t             n;
    while ((n = link_uplink_peek(msg, sizeof msg)) != 0) {
        if (relay_frame_parse(msg, n, &f)) {
            memcpy(out->ipv6, f.ipv6, sizeof out->ipv6);
            out->udp_port = f.port;
            out->coap     = f.coap;
            out->len      = f.coap_len;
            return true;
        }
        LOG("relay: a device's message is cut short (%u bytes)", (unsigned)n);
        link_uplink_pop(); /* never: src/link.c made the frame */
    }
    return false;
}

void board_uplink_pop(void) {
    link_uplink_pop();
}

bool board_devices_is_ready(void) {
    return devlist_ready();
}

bool board_network_is_active(void) {
    return devlist_is_bound();
}

bool board_device_get(unsigned slot, struct board_device *out) {
    struct devlist_slot s;
    if (slot >= devlist_count()) {
        return false;
    }
    /* The radio task may change the list meanwhile: ask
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

/* --- New devices ---------------------------------------------------------------- */
_Static_assert(BRIDGE_KEY_LEN == PAIR_FOUND_KEY_LEN && BRIDGE_KEY_LEN == CCM_KEY_LEN,
               "the network key");

bool board_joiner_peek(struct bridge_joiner *out) {
    static uint32_t full_seen;
    uint32_t        full = pair_found_full_count();
    if (full != full_seen) {
        LOG("pair: %lu new device(s) not reported, queue of %u full",
            (unsigned long)(full - full_seen),
            PAIR_FOUND_QUEUE);
        full_seen = full;
    }
    if (!out) {
        return pair_found_peek(NULL);
    }
    struct pair_found_report r;
    if (!pair_found_peek(&r)) {
        return false;
    }
    memcpy(out->ipv6, r.ipv6, sizeof out->ipv6);
    memcpy(out->key, r.key, sizeof out->key);
    out->has_key = r.has_key;
    mbedtls_platform_zeroize(&r, sizeof r);
    return true;
}

void board_joiner_pop(void) {
    pair_found_pop();
}

bool board_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return pair_found_unsent(ipv6, but_oldest);
}

/* --- Pairing window --------------------------------------------------------------- */
bool board_pairing_request(bool open, uint32_t secs) {
    if (!pair_remote_post(open, open ? pair_remote_window_ms(secs) : 0u)) {
        return false;
    }
    radio_request_remote_pairing();
    return true;
}

bool board_pairing_withdraw(void) {
    return pair_remote_withdraw();
}

bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    if (!pair_remote_result(rc, secs)) {
        return false;
    }
    if (*rc == BRIDGE_PAIRING_OPENED) {
        LOG("pair: window open on channel %u, for any tado device", network_channel());
    }
    return true;
}

bool board_pairing_is_open(void) {
    return radio_pairing_open();
}

/* --- Network key -------------------------------------------------------------------- */
bool board_network_key_get(uint8_t out[BRIDGE_KEY_LEN]) {
    return link_net_key(out);
}
