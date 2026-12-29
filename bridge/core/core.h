#ifndef BRIDGE_CORE_H
#define BRIDGE_CORE_H

/* The core, which every image has: it passes the messages between the devices
 * and the server on, knows the home's devices and manages the bridge
 * (docs/bridge-interfaces.md). For the framework's own files alone. It never
 * uses the parts above it: the model plugs its reader in here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A line for board_log_write(). Either task. */
#define BRIDGE_LOG_MAX 192u
void bridge_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Who reads along. ipv6 is the device's link-local address. */
struct core_reader {
    /* A device's message, before the server gets it. True if it goes no
     * further: it answers one of the framework's own, or there is no server
     * and the framework has answered it. */
    bool (*uplink)(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms);
    /* The server's message to a device, before the device gets it. */
    void (*downlink)(const uint8_t ipv6[16], const uint8_t *coap, size_t len);
    /* This device has just paired, before any message of its own. Only with no server: one is told
     * by its connection (bridge_server.h). */
    void (*paired)(const uint8_t ipv6[16]);
};
/* Before any message; reader stays in place. Without one they are only passed on. */
void core_reader_set(const struct core_reader *reader);

/* Queues a message to a device, as the board does, and only if it is one
 * of the home's. Whatever goes to a device goes through here. */
bool core_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len);

#endif
