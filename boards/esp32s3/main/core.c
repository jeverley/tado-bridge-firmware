/* What the framework's core needs of the board, but for the devices and the
 * identity (devices/). Updates are in update.c. There is no light yet. */
#include "board_interface.h"
#include "devices.h"

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- The board itself --------------------------------------------------------------- */
void board_info_get(struct bridge_info *out) {
    const esp_app_desc_t *app = esp_app_get_description();
    memset(out, 0, sizeof *out);
    out->server        = "with no server";
    out->up_s          = (uint32_t)(esp_timer_get_time() / 1000000);
    out->takes_updates = true;
    out->on_trial      = !board_image_is_confirmed();
    out->run_st        = BRIDGE_IMAGE_PRESENT | BRIDGE_IMAGE_ACTIVE;
    memcpy(out->run_id, app->app_elf_sha256, sizeof out->run_id);
    memcpy(out->build, app->version, sizeof out->build);
    devices_serial_get(out->serial, sizeof out->serial);
}
/* The framework's task writes the flash itself, so nothing is cut short. */
void board_restart(void) {
    esp_restart();
}
void board_light_set(bool on) {
    (void)on;
}
void board_log_write(const char *line) {
    ESP_LOGI("bridge", "%s", line);
}

#define MEMORY_KEEP 32768u /* for the board itself */
void *board_memory_borrow(size_t n) {
    return heap_caps_get_free_size(MALLOC_CAP_8BIT) >= n + MEMORY_KEEP ? malloc(n) : NULL;
}
void board_memory_give_back(void *p) {
    free(p);
}
