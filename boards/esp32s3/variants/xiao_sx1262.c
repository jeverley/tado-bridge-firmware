/* The antenna switch of Seeed's XIAO ESP32S3 with the Wio-SX1262 (sx1262_board.h). Nothing here has
 * run on a real board. */
#include "sx1262_board.h"

#include "driver/gpio.h"
#include "hal/gpio_ll.h"

#define PIN_RECEIVE GPIO_NUM_38 /* high joins the antenna to the receiver */

void board_antenna_start(void) {
    gpio_ll_set_level(&GPIO, PIN_RECEIVE, 0);
    const gpio_config_t out = {.pin_bit_mask = BIT64(PIN_RECEIVE), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&out));
}

void board_antenna_receives(bool on) {
    gpio_ll_set_level(&GPIO, PIN_RECEIVE, on ? 1 : 0);
}
