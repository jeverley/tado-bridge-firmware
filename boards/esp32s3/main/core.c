/* What the framework's core needs of the board, but for the devices
 * (no_radio.c). There is no identity yet, no light and no update: each says so,
 * as board_interface.h has it. */
#include "board_interface.h"

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- Updates: not yet ------------------------------------------------------------ */
static bool refused; /* a block's outcome waits to be collected */

bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    (void)num, (void)more, (void)data, (void)len, (void)signed_in;
    if (refused) {
        return false;
    }
    refused = true;
    return true;
}
bool board_update_is_busy(void) {
    return refused;
}
bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    if (!refused) {
        return false;
    }
    refused = false;
    *rc     = BRIDGE_UPDATE_REFUSED;
    if (cap > 0) {
        snprintf(why, cap, "this board takes no update over the network yet");
    }
    return true;
}
void   board_update_cancel(void) {}
size_t board_update_status_get(char *out, size_t cap) {
    if (cap == 0) {
        return 0;
    }
    const int n = snprintf(out, cap, "no updates over the network yet");
    return (size_t)n < cap ? (size_t)n : cap - 1u;
}

/* --- The board itself --------------------------------------------------------------- */
void board_info_get(struct bridge_info *out) {
    const esp_app_desc_t *app = esp_app_get_description();
    memset(out, 0, sizeof *out);
    out->server = "with no server";
    out->up_s   = (uint32_t)(esp_timer_get_time() / 1000000);
    out->run_st = BRIDGE_IMAGE_PRESENT | BRIDGE_IMAGE_ACTIVE;
    memcpy(out->run_id, app->app_elf_sha256, sizeof out->run_id);
    memcpy(out->build, app->version, sizeof out->build);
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

/* --- Identity -------------------------------------------------------------------------- */
enum bridge_identity_state board_identity_get(const struct store_id **out) {
    *out = NULL;
    return BRIDGE_IDENTITY_NONE;
}
bool board_network_key_get(uint8_t out[BRIDGE_KEY_LEN]) {
    (void)out;
    return false;
}
