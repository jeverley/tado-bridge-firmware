/* The SX1262's pins beside its bus and its interrupt, on an ESP32-S3: the functions of
 * src/sx1262.h. Which pins, says the board (../../variants/). In internal RAM (linker.lf). Nothing
 * here has run on a real board. */
#include "log.h"
#include "radio_pins.h"
#include "sx1262.h"
#include "sx1262_board.h"
#include "timebase.h"

#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "hal/gpio_ll.h"

#define PIN_RESET ((gpio_num_t)BOARD_RESET)
#define PIN_BUSY  ((gpio_num_t)BOARD_BUSY)
#define PIN_DIO1  ((gpio_num_t)BOARD_DIO1)

static TaskHandle_t      task;
static volatile uint32_t edge_us;

static void pins_start(void) {
    LOG("board: this image is for %s", BOARD_NAME);
    /* In reset, then the pin is switched on. */
    gpio_ll_set_level(&GPIO, PIN_RESET, 0);
    const gpio_config_t out = {.pin_bit_mask = BIT64(PIN_RESET), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&out));
    board_antenna_start();
    /* With no chip there it reads "busy". */
    const gpio_config_t busy = {
        .pin_bit_mask = BIT64(PIN_BUSY), .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    const gpio_config_t dio1 = {.pin_bit_mask = BIT64(PIN_DIO1),
                                .mode         = GPIO_MODE_INPUT,
                                .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&busy));
    ESP_ERROR_CHECK(gpio_config(&dio1));
}

void sx1262_board_reset(bool on) {
    static bool ready;
    if (!ready) {
        ready = true;
        pins_start();
    }
    gpio_ll_set_level(&GPIO, PIN_RESET, on ? 0 : 1);
    board_antenna_receives(!on);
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
    if (BOARD_DIO1 < 32) {
        gpio_ll_clear_intr_status(&GPIO, BIT(BOARD_DIO1 % 32));
    } else {
        gpio_ll_clear_intr_status_high(&GPIO, BIT(BOARD_DIO1 % 32));
    }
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
