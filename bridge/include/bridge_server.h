#ifndef BRIDGE_SERVER_H
#define BRIDGE_SERVER_H

/* The interface for a server that runs the home, such as tado's cloud or
 * tanoclo (docs/bridge-framework.md). What connects to it, with its sign-in
 * and its encryption, stays outside the framework (src/server/session.c on the
 * bridge) and is plugged in here. Every message between the server and the
 * devices goes through the framework, which reads it if the model is built and
 * passes its bytes on unchanged: it understands only part of them.
 *
 * Pairing, updates and a restart are in bridge_manage.h, as they are not a
 * server's alone.
 *
 * Not with BRIDGE_COORDINATOR=1: the framework then answers the devices
 * itself. The framework's task alone.
 *
 * ipv6 is the device's link-local address and coap a CoAP message, as in
 * bridge_network.h. udp_port is the device's: the one it sent from, or the
 * one a request of the server's goes to, 0 for the usual. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Messages -------------------------------------------------------------------- */
/* Both are asked from within bridge_uplink_poll() (bridge_network.h), which the
 * connection calls once a pass. */
struct bridge_server {
    /* A device's message for the server. False if it cannot be taken now: it
     * is then given again. True too if it is dropped, as without a
     * connection; the device repeats what matters. */
    bool (*send)(const uint8_t ipv6[16], uint16_t udp_port, const uint8_t *coap, size_t len);
    /* The messages of this device are to wait, as the server does not know of
     * it yet. They are held 10 s at most, and other devices' go on. */
    bool (*must_wait)(const uint8_t ipv6[16]);
};

/* Once, before any message; server stays in place. Without one the devices'
 * messages are read and go no further. */
void bridge_server_set(const struct bridge_server *server);

/* The server's message to a device. False if it is not one of the home's, the
 * message is too long, or it could not be queued for the radio. */
bool bridge_server_receive(const uint8_t  ipv6[16],
                           uint16_t       udp_port,
                           const uint8_t *coap,
                           size_t         len);

/* --- Devices ----------------------------------------------------------------------- */
/* The home's devices and when each was last heard (members.h), for the report
 * of the bridge's neighbours: it marks in the table which ones it told of. It
 * starts with the devices kept from before the restart; each one heard is
 * added, and the connection adds one that joins. */
struct members;
struct members *bridge_server_devices(uint32_t now_ms);

/* A device that has just paired. */
#define BRIDGE_KEY_LEN 16u
struct bridge_joiner {
    uint8_t ipv6[16];
    uint8_t key[BRIDGE_KEY_LEN]; /* the network key it was given: wipe it after use */
    bool    has_key;
};
static inline void bridge_joiner_wipe(struct bridge_joiner *j) {
    volatile uint8_t *p = (volatile uint8_t *)j;
    for (size_t i = 0; i < sizeof *j; i++) {
        p[i] = 0;
    }
}
/* The one that paired longest ago and is not popped yet; out may be NULL. A
 * device is here before any message of its own is given to the server. */
bool bridge_server_joiner_peek(struct bridge_joiner *out);
void bridge_server_joiner_pop(void);
/* The device is among them. but_oldest: not counting the oldest one. */
bool bridge_server_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest);

/* --- Signing in ----------------------------------------------------------------------- */
enum bridge_identity_state {
    BRIDGE_IDENTITY_PENDING, /* not read yet: ask again */
    BRIDGE_IDENTITY_NONE,    /* there is none: nothing connects */
    BRIDGE_IDENTITY_READY,
};
struct store_id; /* store.h: serial, EUI-64, the stock login if it has one */
/* *out stays the firmware's, so the login is never copied: NULL unless READY.
 * With NONE the bridge also shows it, so it is asked on every pass. */
enum bridge_identity_state bridge_server_identity_get(const struct store_id **out);
/* False if no network is in use. Never logged, and the caller wipes it. */
bool bridge_server_network_key_get(uint8_t out[BRIDGE_KEY_LEN]);
/* The light that shows the server's connection. */
void bridge_server_light_set(bool on);

#endif
