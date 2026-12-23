#ifndef BRIDGE_SERVER_H
#define BRIDGE_SERVER_H

/* The interface for a server that runs the home, such as tado's cloud or
 * tanoclo (docs/bridge-framework.md). What connects to it, with its sign-in
 * and its encryption, stays outside the framework (src/server/session.c on the
 * bridge) and is plugged in here. Every message between the server and the
 * devices goes through the framework, which reads it and passes its bytes on
 * unchanged: it understands only part of them.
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

struct bridge_server {
    /* A device's message for the server. False if it cannot be taken now: it
     * is then given again. True too if it is dropped, as without a
     * connection; the device repeats what matters. */
    bool (*send)(const uint8_t ipv6[16], uint16_t udp_port, const uint8_t *coap, size_t len);
};

/* Once, before any message; server stays in place. Without one the devices'
 * messages are read and go no further. */
void bridge_server_set(const struct bridge_server *server);

/* The server's message to a device, which the caller has found to be one of
 * the home's. False if it could not be queued for the radio: the server
 * repeats it. */
bool bridge_server_receive(const uint8_t  ipv6[16],
                           uint16_t       udp_port,
                           const uint8_t *coap,
                           size_t         len);

#endif
