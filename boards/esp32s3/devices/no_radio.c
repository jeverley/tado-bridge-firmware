/* The devices' side of the board interface with no radio, or with one that only
 * listens (radio/start_listener.c): the home has no device, and nothing is sent. A
 * radio that can do more takes the place of this file. */
#include "board_interface.h"
#include "devices.h"

#include "sdkconfig.h"

#if !CONFIG_BRIDGE_DEVICES_SX1262
void devices_start(void) {}
void devices_poll(uint32_t now_ms) {
    (void)now_ms;
}
#endif

bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    (void)iid, (void)udp_port, (void)coap, (void)len;
    return false;
}
bool board_uplink_peek(struct board_uplink *out) {
    (void)out;
    return false;
}
void board_uplink_pop(void) {}

bool board_devices_is_ready(void) {
    return true;
}
bool board_network_is_active(void) {
    return false;
}
bool board_device_get(unsigned slot, struct board_device *out) {
    (void)slot, (void)out;
    return false;
}
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    (void)slot, (void)iid, (void)serial;
}
bool board_device_remove(const uint8_t iid[8]) {
    (void)iid;
    return false;
}
