/* Managing the bridge (bridge_manage.h), and what a server's connection asks
 * of it (bridge_server.h). The board does the work. One caller at a time so
 * far (docs/bridge-interfaces.md, step 4). */
#include "bridge_manage.h"

#include "board_interface.h"
#include "bridge_server.h"

bool bridge_pairing_request(bool open, uint32_t secs) {
    return board_pairing_request(open, secs);
}

bool bridge_pairing_withdraw(void) {
    return board_pairing_withdraw();
}

bool bridge_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    return board_pairing_result_take(rc, secs);
}

bool bridge_pairing_is_open(void) {
    return board_pairing_is_open();
}

bool bridge_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    return board_update_block(num, more, data, len, signed_in);
}

bool bridge_update_is_busy(void) {
    return board_update_is_busy();
}

bool bridge_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    return board_update_result_take(rc, why, cap);
}

void bridge_update_cancel(void) {
    board_update_cancel();
}

size_t bridge_update_status_get(char *out, size_t cap) {
    return board_update_status_get(out, cap);
}

void bridge_images_get(struct bridge_images *out) {
    board_images_get(out);
}

void bridge_restart(void) {
    board_restart();
}

#if !BRIDGE_COORDINATOR
enum bridge_identity_state bridge_server_identity_get(const struct store_id **out) {
    return board_identity_get(out);
}

bool bridge_server_network_key_get(uint8_t out[BRIDGE_KEY_LEN]) {
    return board_network_key_get(out);
}

bool bridge_server_joiner_peek(struct bridge_joiner *out) {
    return board_joiner_peek(out);
}

void bridge_server_joiner_pop(void) {
    board_joiner_pop();
}

bool bridge_server_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return board_joiner_is_waiting(ipv6, but_oldest);
}

void bridge_server_light_set(bool on) {
    board_light_set(on);
}
#endif
