/* What this bridge gives a server's connection (src/server/server_port.h):
 * the net task's side of the radio task's queues, the update task and the
 * board. */
#include "server/server_port.h"

#include "board.h"
#include "build_id.h"
#include "ccm.h"
#include "devices.h"
#include "fault_led.h"
#include "fwupd_task.h"
#include "identity.h"
#include "image_report.h"
#include "link.h"
#include "log.h"
#include "pair_found.h"
#include "pair_remote.h"
#include "radio.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include "mbedtls/platform_util.h"

#include <string.h>

static uint32_t now_ms(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* --- Identity ---------------------------------------------------------------- */
/* No identity record (#21): the power LED shows FAULT_IDENTITY, short
 * flashes and a pause every 2.5 s (src/fault_led.h), as fault_flash_ms() in
 * src/net.c does for the entropy code (docs/hardware.md, "LED roles"), but
 * without blocking: this task keeps its watchdog check-in and the Ethernet
 * side. The net task drives the power LED only after the entropy check
 * passed, so the two codes never mix. At the tick counter's wrap one cycle
 * is cut short. */
_Static_assert(FAULT_IDENTITY <= FAULT_LED_CODE_MAX, "the flashes fit the cycle");

enum server_port_identity_state server_port_identity_get(const struct store_id **out) {
    *out = NULL;
    switch (identity_state()) {
        case IDENTITY_PENDING:
            return SERVER_PORT_IDENTITY_PENDING;
        case IDENTITY_NONE:
            board_led(LED_POWER, fault_led_on(FAULT_IDENTITY, now_ms()));
            return SERVER_PORT_IDENTITY_NONE;
        default:
            *out = identity();
            return SERVER_PORT_IDENTITY_READY;
    }
}

/* --- Devices' messages --------------------------------------------------------- */
bool server_port_message_send(const uint8_t  ipv6[16],
                              uint16_t       udp_port,
                              const uint8_t *coap,
                              size_t         len) {
    return devices_message_send(ipv6, udp_port, coap, len);
}

size_t server_port_uplink_peek(uint8_t *out, size_t cap) {
    return link_uplink_peek(out, cap);
}

void server_port_uplink_pop(void) {
    link_uplink_pop();
}

struct members *server_port_devices(void) {
    return devices(now_ms());
}

/* --- New devices ---------------------------------------------------------------- */
_Static_assert(SERVER_PORT_KEY_LEN == PAIR_FOUND_KEY_LEN && SERVER_PORT_KEY_LEN == CCM_KEY_LEN,
               "the network key");

bool server_port_joiner_peek(struct server_port_joiner *out) {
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

void server_port_joiner_pop(void) {
    pair_found_pop();
}

bool server_port_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return pair_found_unsent(ipv6, but_oldest);
}

/* --- Pairing window --------------------------------------------------------------- */
bool server_port_pairing_request(bool open, uint32_t secs) {
    if (!pair_remote_post(open, open ? pair_remote_window_ms(secs) : 0u)) {
        return false;
    }
    radio_request_remote_pairing();
    return true;
}

bool server_port_pairing_withdraw(void) {
    return pair_remote_withdraw();
}

bool server_port_pairing_result_take(enum pair_remote_rc *rc, uint32_t *secs) {
    if (!pair_remote_result(rc, secs)) {
        return false;
    }
    if (*rc == PAIR_REMOTE_OPENED) {
        LOG("pair: window open on channel %u, for %s", RADIO_CHANNEL, radio_pair_scope());
    }
    return true;
}

bool server_port_pairing_is_open(void) {
    return radio_pairing_open();
}

/* --- Network key -------------------------------------------------------------------- */
bool server_port_network_key_get(uint8_t out[SERVER_PORT_KEY_LEN]) {
    return link_net_key(out);
}

/* --- Updates ------------------------------------------------------------------------- */
bool server_port_update_block(
    uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok) {
    return fwupd_task_submit(num, more, data, len, session_ok);
}

bool server_port_update_is_busy(void) {
    return fwupd_task_busy();
}

bool server_port_update_result_take(enum fwupd_rc *rc, char *why, size_t cap) {
    return fwupd_task_result(rc, why, cap);
}

void server_port_update_cancel(void) {
    fwupd_task_abort();
}

size_t server_port_update_status_get(char *out, size_t cap) {
    return fwupd_status_text(out, cap);
}

/* fwupd_info() copies the update task's status in a short critical section
 * (src/fwupd_task.c). */
void server_port_firmware_get(struct report_fw *out) {
    struct fwupd_info in;
    fwupd_info(&in);
    image_report_from(out, &in, build_id, watchdog_stock_reset_code(watchdog_reset_csr()));
}

/* --- Bridge ---------------------------------------------------------------------------- */
void server_port_restart(void) {
    fwupd_task_restart();
}

void server_port_light_set(bool on) {
    board_led(LED_CLOUD, on);
}
