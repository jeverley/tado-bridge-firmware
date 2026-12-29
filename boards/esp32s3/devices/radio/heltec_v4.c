/* The SX1262's pins beside its bus, and its amplifier, on Heltec's WiFi LoRa 32 V4 (docs/sx1262.md,
 * "Hardware"). In internal RAM (linker.lf). Nothing here has run on a real board. */
#include "log.h"
#include "radio_pins.h"
#include "sx1262.h"
#include "timebase.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_intr_alloc.h"
#include "hal/gpio_ll.h"

#define PIN_RESET GPIO_NUM_12
#define PIN_BUSY  GPIO_NUM_13
#define PIN_DIO1  GPIO_NUM_14
/* The amplifier between the chip and the antenna, for both ways: a GC1109 on version 4.2 and a
 * KCT8103L on 4.3. The first two pins switch it on. The other two stay low, and with them low
 * neither amplifies a transmission: GAIN is the GC1109's alone, WAY the KCT8103L's, which only
 * receives while it is low. The same levels do for both, so one image fits both boards. */
#define PIN_AMP_POWER GPIO_NUM_7
#define PIN_AMP_ON    GPIO_NUM_2
#define PIN_AMP_GAIN  GPIO_NUM_46
#define PIN_AMP_WAY   GPIO_NUM_5
#define AMP_START_US  2000u

static TaskHandle_t      task;
static volatile uint32_t edge_us;

static void pins_start(void) {
    /* In reset and the amplifier without power, then the pins are switched on. */
    gpio_ll_set_level(&GPIO, PIN_RESET, 0);
    gpio_ll_set_level(&GPIO, PIN_AMP_GAIN, 0);
    gpio_ll_set_level(&GPIO, PIN_AMP_WAY, 0);
    gpio_ll_set_level(&GPIO, PIN_AMP_POWER, 0);
    gpio_ll_set_level(&GPIO, PIN_AMP_ON, 0);
    const gpio_config_t out = {.pin_bit_mask = BIT64(PIN_RESET) | BIT64(PIN_AMP_GAIN)
                                               | BIT64(PIN_AMP_WAY) | BIT64(PIN_AMP_POWER),
                               .mode = GPIO_MODE_OUTPUT};
    gpio_config_t       amp = {.pin_bit_mask = BIT64(PIN_AMP_ON), .mode = GPIO_MODE_INPUT};
    ESP_ERROR_CHECK(gpio_config(&out));
    ESP_ERROR_CHECK(gpio_config(&amp));
    /* The software that the board came with may have locked these for its sleep, and a restart
     * alone may not free them. */
    ESP_ERROR_CHECK(rtc_gpio_hold_dis(PIN_AMP_WAY));
    ESP_ERROR_CHECK(rtc_gpio_hold_dis(PIN_AMP_ON));
    ESP_ERROR_CHECK(rtc_gpio_hold_dis(PIN_AMP_POWER));
    /* Its power stays on from here. Which it is, for the log alone: by itself the GC1109 holds the
     * pin low, and the KCT8103L high, which receives meanwhile. */
    gpio_ll_set_level(&GPIO, PIN_AMP_POWER, 1);
    delay_us(AMP_START_US);
    LOG("board: amplifier %s",
        gpio_ll_get_level(&GPIO, PIN_AMP_ON) != 0 ? "KCT8103L, version 4.3"
                                                  : "GC1109, version 4.2, or none");
    amp.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&amp));
    /* With no chip there it reads "busy". */
    const gpio_config_t busy = {
        .pin_bit_mask = BIT64(PIN_BUSY), .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    const gpio_config_t dio1 = {.pin_bit_mask = BIT64(PIN_DIO1),
                                .mode         = GPIO_MODE_INPUT,
                                .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&busy));
    ESP_ERROR_CHECK(gpio_config(&dio1));
}

/* The amplifier is on while the chip is out of reset. */
void sx1262_board_reset(bool on) {
    static bool ready;
    if (!ready) {
        ready = true;
        pins_start();
    }
    gpio_ll_set_level(&GPIO, PIN_RESET, on ? 0 : 1);
    gpio_ll_set_level(&GPIO, PIN_AMP_ON, on ? 0 : 1);
}

bool sx1262_board_is_busy(void) {
    return gpio_ll_get_level(&GPIO, PIN_BUSY) != 0;
}
bool sx1262_board_dio1_is_high(void) {
    return gpio_ll_get_level(&GPIO, PIN_DIO1) != 0;
}
uint32_t sx1262_board_edge_us(void) {
    return edge_us;
}

static void on_edge(void *arg) {
    (void)arg;
    const uint32_t now        = timebase_us();
    BaseType_t     switch_now = pdFALSE;
    gpio_ll_clear_intr_status(&GPIO, BIT(PIN_DIO1));
    edge_us = now;
    vTaskNotifyGiveFromISR(task, &switch_now);
    portYIELD_FROM_ISR(switch_now);
}

/* Without PSRAM the interrupt waits while the flash is written (cc1101.c). */
#if CONFIG_SPIRAM_XIP_FROM_PSRAM
#define DURING_FLASH ESP_INTR_FLAG_IRAM
#else
#define DURING_FLASH 0
#endif

/* Level 3, the highest that may wake a task, on the core of the task that calls. */
void sx1262_board_edges_start(void) {
    configASSERT(xPortGetCoreID() == RADIO_CORE);
    task = xTaskGetCurrentTaskHandle();
    ESP_ERROR_CHECK(gpio_set_intr_type(PIN_DIO1, GPIO_INTR_POSEDGE));
    gpio_isr_handle_t h;
    ESP_ERROR_CHECK(gpio_isr_register(on_edge, NULL, ESP_INTR_FLAG_LEVEL3 | DURING_FLASH, &h));
    configASSERT(esp_intr_get_cpu(h) == RADIO_CORE);
    ESP_ERROR_CHECK(gpio_intr_enable(PIN_DIO1));
}
