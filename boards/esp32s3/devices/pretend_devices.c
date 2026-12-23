/* Made-up devices in place of a radio, for test_emulator.sh: a valve that asks
 * for the time and reports its zone and a temperature. The log then has what the framework
 * answered and what it kept. On the second start it says what
 * was still there. Every number here is made up. */
#include "board_interface.h"
#include "bridge_network.h"
#include "coap.h"
#include "devices.h"

#include "esp_log.h"

#include <inttypes.h>
#include <string.h>

#define TAG  "pretend"
#define SLOT 3u /* the valve's place in the device list */
#define PORT 40001u
/* A key of its own in the framework's store, as a protocol would have. */
#define KVS_DOMAIN 0x40u
#define KVS_KEY    1u

static const uint8_t valve[8] = {0x02, 0x1B, 0xC5, 0xFF, 0xFE, 0x00, 0x00, SLOT};
static uint8_t       valve_serial[8];
static bool          valve_removed;

static uint8_t msg[128];
static size_t  msg_len; /* 0: none waits */

static void ask(uint8_t code, const char *const *path, const uint8_t *body, size_t n) {
    static uint16_t    mid = 0x1000;
    struct coap_writer w;
    coap_begin(&w, msg, sizeof msg, COAP_CON, code, mid++, (const uint8_t *)"\x0A\x0B", 2);
    for (; *path; path++) {
        coap_option(&w, COAP_OPT_URI_PATH, *path, strlen(*path));
    }
    if (n) {
        coap_payload(&w, body, n);
    }
    msg_len = w.overflow ? 0 : w.len;
}

void devices_start(void) {}
void devices_poll(uint32_t now_ms) {
    static const char *const time[]   = {"time", NULL};
    static const char *const zone[]   = {"h", "424242", "z", "1", "act", NULL};
    static const char *const sensor[] = {"d", "VA1234567890", "sen", NULL};
    static unsigned          step;
    static uint32_t          since;
    static bool              saved;
    if (step != 0 && now_ms - since < 1000u) {
        return;
    }
    since = now_ms;
    switch (step++) {
        case 0: {
            char   kept[8];
            size_t n;
            bool   found = false;
            (void)bridge_kvs_get(KVS_DOMAIN, KVS_KEY, kept, sizeof kept, &n, &found);
            uint8_t              s[BRIDGE_SCHEDULE_MAX];
            size_t               sn = 0;
            const enum bridge_rc rc = bridge_schedule_get(1, s, &sn);
            if (rc == BRIDGE_BUSY) {
                step = 0; /* it is being read: ask again */
                return;
            }
            const bool schedule = rc == BRIDGE_OK && sn == 5u;
            ESP_LOGI(TAG,
                     "kept from the last run: value %s, schedule %s, zone %s",
                     found && n == 4u && memcmp(kept, "kept", 4) == 0 ? "yes" : "no",
                     schedule ? "yes" : "no",
                     bridge_zone_get(1) != NULL ? "yes" : "no");
            break;
        }
        case 1:
            if (!bridge_time_is_known()) {
                step = 1; /* it comes over the network */
                return;
            }
            ask(COAP_GET, time, NULL, 0);
            break;
        case 2: {
            uint8_t       body[16];
            size_t        n    = 0;
            const uint8_t t[2] = {2153u >> 8, 2153u & 0xFFu}; /* 21.53 C */
            if (tlv_put(body, sizeof body, &n, 0x012D, t, sizeof t)) {
                ask(COAP_PUT, sensor, body, n);
            }
            break;
        }
        case 3: {
            uint8_t       body[8];
            size_t        n         = 0;
            const uint8_t closed[1] = {0}; /* the valve's opening */
            if (tlv_put(body, sizeof body, &n, 0x40A0, closed, sizeof closed)) {
                ask(COAP_PUT, zone, body, n);
            }
            break;
        }
        case 4: {
            uint8_t s[5] = {0x7F, 1}; /* every day, one block from 0:00 at 18 C */
            bridge_schedule_block_put(s + 2, 0, 180);
            enum bridge_rc tz = bridge_time_zone_set("UTC0", now_ms);
            ESP_LOGI(TAG,
                     "time zone %d, schedule %d",
                     (int)tz,
                     (int)bridge_schedule_set(1, s, sizeof s));
            ESP_LOGI(TAG, "value %d", (int)bridge_kvs_set(KVS_DOMAIN, KVS_KEY, "kept", 4, now_ms));
            break;
        }
        case 5: {
            uint32_t                   ticket = bridge_pairing_request(true, 60);
            enum bridge_pairing_result rc;
            uint32_t                   secs;
            ESP_LOGI(TAG,
                     "pairing refused %d",
                     (int)(ticket && bridge_pairing_result_take(ticket, &rc, &secs)
                           && rc == BRIDGE_PAIRING_NO_RADIO));
            ESP_LOGI(TAG, "all is set");
            break;
        }
        default:
            step = 6; /* stay here */
            if (!saved && bridge_is_saved()) {
                saved = true;
                ESP_LOGI(TAG, "all is saved");
            }
            break;
    }
}

bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    struct coap_msg m;
    (void)udp_port;
    if (coap_parse(coap, len, &m)) {
        ESP_LOGI(TAG,
                 "sent to slot %u: code %u.%02u, %u bytes",
                 (unsigned)iid[7],
                 m.code >> 5,
                 m.code & 31u,
                 (unsigned)m.payload_len);
    }
    return true;
}
bool board_uplink_peek(struct board_uplink *out) {
    if (msg_len == 0) {
        return false;
    }
    *out =
        (struct board_uplink){.ipv6 = {0xFE, 0x80}, .udp_port = PORT, .coap = msg, .len = msg_len};
    memcpy(out->ipv6 + 8, valve, 8);
    return true;
}
void board_uplink_pop(void) {
    msg_len = 0;
}

bool board_devices_is_ready(void) {
    return true;
}
bool board_network_is_active(void) {
    return true;
}
bool board_device_get(unsigned slot, struct board_device *out) {
    if (slot != SLOT) {
        return false;
    }
    memset(out, 0, sizeof *out);
    memcpy(out->iid, valve, 8);
    memcpy(out->serial, valve_serial, 8);
    out->removed = valve_removed;
    return true;
}
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    if (slot == SLOT && memcmp(iid, valve, 8) == 0) {
        memcpy(valve_serial, serial, 8);
    }
}
bool board_device_remove(const uint8_t iid[8]) {
    valve_removed = valve_removed || memcmp(iid, valve, 8) == 0;
    return true;
}
