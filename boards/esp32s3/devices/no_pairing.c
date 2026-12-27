/* What needs the radio's code, without it: no device joins, every request for
 * the pairing window ends with "no radio", and the bridge has neither an
 * identity nor a network (bridge/include/board_interface.h). */
#include "board_interface.h"
#include "devices.h"

static bool asked; /* a request has its outcome */

bool board_joiner_peek(struct bridge_joiner *out) {
    (void)out;
    return false;
}
void board_joiner_pop(void) {}
bool board_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    (void)ipv6, (void)but_oldest;
    return false;
}

bool board_pairing_request(bool open, uint32_t secs) {
    (void)open, (void)secs;
    if (asked) {
        return false;
    }
    asked = true;
    return true;
}
bool board_pairing_withdraw(void) {
    return false; /* its outcome is there at once */
}
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    if (!asked) {
        return false;
    }
    asked = false;
    *rc   = BRIDGE_PAIRING_NO_RADIO;
    *secs = 0;
    return true;
}
bool board_pairing_is_open(void) {
    return false;
}

enum bridge_identity_state board_identity_get(const struct store_id **out) {
    *out = NULL;
    return BRIDGE_IDENTITY_NONE;
}
void devices_serial_get(char *out, size_t cap) {
    (void)cap;
    out[0] = 0;
}
bool board_network_key_get(uint8_t out[BRIDGE_KEY_LEN]) {
    (void)out;
    return false;
}
