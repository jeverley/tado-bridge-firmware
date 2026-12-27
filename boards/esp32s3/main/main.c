/* The bridge on an ESP32-S3: one task calls all of the framework
 * (bridge/include/bridge_network.h), its flash part included. An erase then holds
 * up that task alone. The radio has a task of its own, on the other core
 * (devices/). */
#include "board_interface.h"
#include "bridge_network.h"
#include "config_page.h"
#include "devices.h"
#include "network.h"
#include "settings.h"

#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PASS_MS   10u
#define MINUTE_MS 60000u

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void app_main(void) {
    /* Without Wi-Fi or Bluetooth running, the random numbers are good only with
     * this noise source on. network_wifi.c turns it off before Wi-Fi starts. */
    bootloader_random_enable();
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    settings_start();
    bridge_flash_boot(true);
    bridge_boot();
    devices_start();
    network_start();
    config_button_start();
    ESP_LOGI("bridge", "started");

    uint32_t minute = now_ms();
    for (;;) {
        uint32_t now = now_ms();
        devices_poll(now);
        network_poll(now);
        config_page_poll(now);
        config_button_poll(now);
        bridge_uplink_poll(now);
        if (board_devices_is_ready()) {
            bridge_poll(now);
        }
        if (bridge_flash_is_due(now)) {
            bridge_flash_run(now);
        }
        if (now - minute >= MINUTE_MS) {
            minute += MINUTE_MS;
            bridge_minute_log();
            ESP_LOGI("bridge",
                     "memory: %u bytes free, the task's stack never had less than %u left",
                     (unsigned)esp_get_free_heap_size(),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        vTaskDelay(pdMS_TO_TICKS(PASS_MS));
    }
}
