/* The devices' side with a radio that only listens (docs/boards/esp32s3/sx1262.md, step 2). The
 * rest of the board interface is that of a board without a radio (no_radio.c, no_pairing.c). */
#include "devices.h"

#include "listener.h"
#include "spi1.h"
#include "support.h"
#include "sx1262.h"

#include "esp_log.h"

void devices_start(void) {
    support_start();
    sx1262_board_reset(true); /* until it is set up, and for good when nothing listens */
    spi1_init();
    if (!listener_start()) {
        ESP_LOGI("radio", "off, as the listener is");
    }
}

void devices_poll(uint32_t now_ms) {
    listener_poll(now_ms);
}
