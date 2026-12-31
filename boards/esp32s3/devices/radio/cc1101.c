/* The CC1101's two signal pins on the ESP32-S3 with their interrupt (radio_pins.h;
 * docs/boards/esp32s3/esp32-radio.md, "Parts and wiring"). Its bus is in bus.c. This file, and what
 * the interrupt calls, is in internal RAM (linker.lf). Nothing here has run on a
 * real board. */
#include "radio_pins.h"

#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "hal/gpio_ll.h"

#define PIN_GDO0 GPIO_NUM_4
#define PIN_GDO2 GPIO_NUM_5

/* --- The signal pins --------------------------------------------------------------- */
bool radio_gdo0_is_high(void) {
    return gpio_ll_get_level(&GPIO, PIN_GDO0) != 0;
}
void radio_gdo0_irq_clear(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO0));
}
void radio_gdo2_irq_clear(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO2));
}
void radio_gdo_irqs_forget(void) {
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_GDO0) | BIT(PIN_GDO2));
}
void radio_gdo_irqs_on(void) {
    gpio_ll_intr_enable_on_core(&GPIO, RADIO_CORE, PIN_GDO0);
    gpio_ll_intr_enable_on_core(&GPIO, RADIO_CORE, PIN_GDO2);
}
void radio_gdo_irqs_off(void) {
    gpio_ll_intr_disable(&GPIO, PIN_GDO0);
    gpio_ll_intr_disable(&GPIO, PIN_GDO2);
}

/* GDO0 first, as on the IB01, whose processor takes the lower number first. */
static void on_edge(void *arg) {
    (void)arg;
    uint32_t pins;
    gpio_ll_get_intr_status(&GPIO, RADIO_CORE, &pins);
    if (pins & BIT(PIN_GDO0)) {
        RADIO_GDO0_ISR();
    }
    if (pins & BIT(PIN_GDO2)) {
        RADIO_GDO2_ISR();
    }
}

/* Without PSRAM the interrupt waits while the flash is written, as what it calls can be there. A
 * frame can be lost then, and no answer is late, as such an image cannot send (start.c). */
#if CONFIG_SPIRAM_XIP_FROM_PSRAM
#define DURING_FLASH ESP_INTR_FLAG_IRAM
#else
#define DURING_FLASH 0
#endif

/* Called by the radio task, so that the interrupt is on its core. Level 3, the
 * highest that may wake a task. */
void radio_gdo_irqs_setup(void) {
    configASSERT(xPortGetCoreID() == RADIO_CORE);
    const gpio_config_t in = {.pin_bit_mask = BIT64(PIN_GDO0) | BIT64(PIN_GDO2),
                              .mode         = GPIO_MODE_INPUT,
                              .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&in));
    ESP_ERROR_CHECK(gpio_set_intr_type(PIN_GDO0, GPIO_INTR_ANYEDGE));
    ESP_ERROR_CHECK(gpio_set_intr_type(PIN_GDO2, GPIO_INTR_POSEDGE));
    gpio_isr_handle_t h;
    ESP_ERROR_CHECK(gpio_isr_register(on_edge, NULL, ESP_INTR_FLAG_LEVEL3 | DURING_FLASH, &h));
    configASSERT(esp_intr_get_cpu(h) == RADIO_CORE);
}
