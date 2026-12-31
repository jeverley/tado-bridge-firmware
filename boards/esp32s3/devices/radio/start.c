/* The radio's task, and the bridge's task's side of it that is not shared with
 * the IB01 (src/board/devices.c). */
#include "board_interface.h"
#include "bridge_network.h"
#include "devices.h"

#include "devlist.h"
#include "identity.h"
#include "link.h"
#include "listener.h"
#include "radio.h"
#include "radio_pins.h"
#include "spi1.h"
#include "support.h"
#if CONFIG_BRIDGE_DEVICES_PRETEND_CHIP
#include "pretend_chip.h"
#endif

#include "esp_task_wdt.h"

#include <stdio.h>

#if RADIO_TX_ALLOWED
#error "this board only listens until its transmitting has had a safety review"
#endif

#if RADIO_TX_ALLOWED && CONFIG_BRIDGE_DEVICES_CC1101 && !CONFIG_SPIRAM_XIP_FROM_PSRAM
#error \
    "to answer in time the program has to run from PSRAM (docs/boards/esp32s3/esp32-radio.md, Flash)"
#endif

#define STACK_BYTES 8192u
/* Above all else on its core but ESP-IDF's own, which run for flash work. */
#define PRIORITY (configMAX_PRIORITIES - 3)

static void radio_task(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    radio_task_run();
}

void devices_start(void) {
    support_start();
    spi1_init();
    if (listener_start()) {
        return; /* never both: only the radio's own task can send */
    }
    BaseType_t ok =
        xTaskCreatePinnedToCore(radio_task, "radio", STACK_BYTES, NULL, PRIORITY, NULL, RADIO_CORE);
    configASSERT(ok == pdPASS);
}

void devices_poll(uint32_t now_ms) {
    static uint8_t b[LINK_PUSH_MAX];
    size_t         n;
    listener_poll(now_ms);
#if CONFIG_BRIDGE_DEVICES_PRETEND_CHIP
    pretend_chip_poll();
#endif
    if (!board_devices_is_ready()) {
        return; /* the radio task has not set up its queues yet, or does not run */
    }
    while ((n = link_push_peek(b, sizeof b)) != 0) {
        bridge_push_receive(b, b + LINK_PUSH_HDR, n - LINK_PUSH_HDR, now_ms);
        link_push_pop();
    }
}

enum bridge_identity_state board_identity_get(const struct store_id **out) {
    *out = identity();
    switch (identity_state()) {
        case IDENTITY_PENDING:
            return BRIDGE_IDENTITY_PENDING;
        case IDENTITY_OK:
            return BRIDGE_IDENTITY_READY;
        default:
            return BRIDGE_IDENTITY_NONE;
    }
}

void devices_serial_get(char *out, size_t cap) {
    const struct store_id *id = identity();
    snprintf(out, cap, "%s", id != NULL ? id->serial : "");
}

void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    (void)devlist_serial(slot, iid, serial);
}

bool board_device_remove(const uint8_t iid[8]) {
    return devlist_remove_ask(iid);
}
