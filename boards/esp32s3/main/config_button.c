/* The button and the light of the config page (bridge/include/config_page.h): a pin
 * each, or none (Kconfig.projbuild). */
#include "config_page.h"
#include "network.h"
#include "screen.h"
#include "settings.h"

#include "../../../src/button.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

#define BUTTON CONFIG_BRIDGE_CONFIG_BUTTON
#define LIGHT  CONFIG_BRIDGE_CONFIG_LIGHT

#define POLL_MS  10u
#define HOLD_MS  1000u /* a longer press is none, as on the IB01 */
#define SETUP_MS 5000u /* this long opens the Wi-Fi setup */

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

#if CONFIG_BRIDGE_NETWORK_EMULATOR
/* The emulator has no button. */
static void press_when_asked(uint32_t now_ms) {
    static bool     asked;
    static uint32_t since;
    if (!asked && config_page_light_is_on(now_ms)) {
        asked = true;
        since = now_ms;
    } else if (asked && now_ms - since >= 3000u) {
        asked = false;
        config_page_press();
    }
}
#endif

void config_button_poll(uint32_t now_ms) {
#if CONFIG_BRIDGE_NETWORK_EMULATOR
    press_when_asked(now_ms);
#endif
#if BUTTON >= 0
    static bool     held;
    static uint32_t last_ms, down_ms;
    static bool     was_down, restarts;
    static uint32_t restart_from_ms;
    if (restarts) {
        settings_restart(now_ms, restart_from_ms);
        return;
    }
    if (now_ms - last_ms >= POLL_MS) {
        last_ms             = now_ms;
        const bool     down = gpio_get_level(BUTTON) == 0;
        const unsigned ev   = button_poll(&button, down, HOLD_MS / POLL_MS);
        /* Once it is let go, as the BOOT button held at a start can start the loader instead. */
        if (was_down && !down && now_ms - down_ms >= SETUP_MS) {
            settings_setup_ask();
            restarts        = true;
            restart_from_ms = now_ms;
        }
        down_ms  = was_down ? down_ms : now_ms;
        was_down = down;
        if (button_is_short(ev, &held)) {
            config_page_press();
            screen_wake();
        }
    }
#endif
#if LIGHT >= 0
    (void)gpio_set_level(LIGHT, config_page_light_is_on(now_ms));
#endif
}
