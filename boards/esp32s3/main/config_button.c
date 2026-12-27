/* The button and the light of the config page (bridge/include/config_page.h): a pin
 * each, or none (Kconfig.projbuild). */
#include "config_page.h"
#include "network.h"

#include "../../../src/button.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

#define BUTTON CONFIG_BRIDGE_CONFIG_BUTTON
#define LIGHT  CONFIG_BRIDGE_CONFIG_LIGHT

#define POLL_MS 10u
#define HOLD_MS 1000u /* a longer press is none, as on the IB01 */

static struct button button;

void config_button_start(void) {
    button_init(&button, true);
#if BUTTON >= 0
    const gpio_config_t in = {
        .pin_bit_mask = BIT64(BUTTON), .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&in));
#endif
#if LIGHT >= 0
    const gpio_config_t out = {.pin_bit_mask = BIT64(LIGHT), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&out));
#endif
}

void config_button_poll(uint32_t now_ms) {
#if BUTTON >= 0
    static bool     held;
    static uint32_t last_ms;
    if (now_ms - last_ms >= POLL_MS) {
        last_ms           = now_ms;
        const unsigned ev = button_poll(&button, gpio_get_level(BUTTON) == 0, HOLD_MS / POLL_MS);
        if (button_is_short(ev, &held)) {
            config_page_press();
        }
    }
#endif
#if LIGHT >= 0
    (void)gpio_set_level(LIGHT, config_page_light_is_on(now_ms));
#endif
}
