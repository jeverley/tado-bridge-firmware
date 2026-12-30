/* Updates of the board (update.h). The bridge's task does all of it, so a block's outcome is there
 * at once. It holds that task up for the erase of 4 KB at most, and at the end for two checks of
 * the whole image. */
#include "update.h"

#include "board_interface.h"
#include "network.h"
#include "settings.h"

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

#include <stdio.h>
#include <string.h>

#define TAG "update"

/* Every image says which board it is for (board_id.cmake), at a fixed place behind ESP-IDF's own
 * description. */
struct board_desc {
    char magic[8];
    char board[24];
};
#define BOARD_MAGIC "BRIDGE1"
#define DESC_AT     (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))
#define BOARD_AT    (DESC_AT + sizeof(esp_app_desc_t))
_Static_assert(BOARD_AT + sizeof(struct board_desc) <= BRIDGE_UPDATE_BLOCK, "in the first block");
_Static_assert(sizeof BOARD_ID <= sizeof((struct board_desc *)0)->board, "it fits");
extern const struct board_desc                                          update_board_desc;
const __attribute__((section(".rodata_custom_desc"))) struct board_desc update_board_desc = {
    .magic = BOARD_MAGIC, .board = BOARD_ID};

static struct {
    esp_ota_handle_t       h;
    const esp_partition_t *to;
    bool                   active, done;
    uint32_t               next; /* the block expected */
} up;
static struct {
    bool                      waits; /* to be collected */
    enum bridge_update_result rc;
    const char               *why;
} out;
static bool on_trial;

/* --- A new image ------------------------------------------------------------------- */
static enum bridge_update_result answer(enum bridge_update_result rc, const char *why) {
    out.why = why;
    return rc;
}

static void drop(void) {
    if (up.active) {
        (void)esp_ota_abort(up.h);
    }
    up.active = false;
}

static enum bridge_update_result failed(enum bridge_update_result rc, const char *why) {
    drop();
    return answer(rc, why);
}

/* The first block: nothing is written unless it begins an image for this board. */
static enum bridge_update_result start(const uint8_t *b, size_t len, bool more) {
    struct board_desc d;
    uint32_t          magic;
    drop();
    if (len != BRIDGE_UPDATE_BLOCK || !more || b[0] != ESP_IMAGE_HEADER_MAGIC) {
        return answer(BRIDGE_UPDATE_BAD, "this is not an update file for this bridge");
    }
    memcpy(&magic, b + DESC_AT, sizeof magic);
    memcpy(&d, b + BOARD_AT, sizeof d);
    if (magic != ESP_APP_DESC_MAGIC_WORD || memcmp(d.magic, BOARD_MAGIC, sizeof d.magic) != 0) {
        return answer(BRIDGE_UPDATE_BAD, "this is not an update file for this bridge");
    }
    if (memcmp(d.board, update_board_desc.board, sizeof d.board) != 0) {
        return answer(BRIDGE_UPDATE_BAD, "this update file is for another board");
    }
    if (on_trial) {
        return answer(BRIDGE_UPDATE_REFUSED,
                      "the running firmware has not confirmed itself yet, try again in a minute");
    }
    up.to = esp_ota_get_next_update_partition(NULL);
    if (up.to == NULL || esp_ota_begin(up.to, OTA_WITH_SEQUENTIAL_WRITES, &up.h) != ESP_OK) {
        return answer(BRIDGE_UPDATE_FAILED, "no place in the flash for the new image");
    }
    up.active = true;
    up.next   = 0;
    return BRIDGE_UPDATE_CONTINUE;
}

static enum bridge_update_result finish(void) {
    up.active         = false; /* the handle goes, whatever follows */
    const esp_err_t e = esp_ota_end(up.h);
    if (e != ESP_OK) {
        return answer(e == ESP_ERR_OTA_VALIDATE_FAILED ? BRIDGE_UPDATE_BAD : BRIDGE_UPDATE_FAILED,
                      "the image was damaged on the way");
    }
    if (esp_ota_set_boot_partition(up.to) != ESP_OK) {
        return answer(BRIDGE_UPDATE_FAILED, "the new image could not be selected");
    }
    up.done = true;
    return answer(BRIDGE_UPDATE_DONE, "the image is whole: restarting");
}

static enum bridge_update_result
take(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    const bool again = num + 1u == up.next; /* the last answer was lost */
    if (!signed_in) {
        return answer(BRIDGE_UPDATE_REFUSED, "not signed in");
    }
    if (up.done) {
        return again && !more ? answer(BRIDGE_UPDATE_DONE, "the image is whole: restarting")
                              : answer(BRIDGE_UPDATE_REFUSED, "restarting into an update");
    }
    if (num == 0) {
        const enum bridge_update_result rc = start(data, len, more);
        if (rc != BRIDGE_UPDATE_CONTINUE) {
            return rc;
        }
    } else if (up.active && again && more) {
        return answer(BRIDGE_UPDATE_CONTINUE, "stored");
    }
    if (!up.active || num != up.next) {
        return answer(BRIDGE_UPDATE_INCOMPLETE, "a part of the file is missing, start again");
    }
    if (len == 0 || len > BRIDGE_UPDATE_BLOCK || (more && len != BRIDGE_UPDATE_BLOCK)) {
        return failed(BRIDGE_UPDATE_BAD, "a block of the wrong length");
    }
    if (num >= up.to->size / BRIDGE_UPDATE_BLOCK) {
        return failed(BRIDGE_UPDATE_TOO_LARGE, "the image is too large");
    }
    if (esp_ota_write(up.h, data, len) != ESP_OK) {
        return failed(BRIDGE_UPDATE_FAILED, "the flash could not be written");
    }
    up.next++;
    return more ? answer(BRIDGE_UPDATE_CONTINUE, "stored") : finish();
}

bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    if (out.waits) {
        return false;
    }
    out.rc    = take(num, more, data, len, signed_in);
    out.waits = true;
    if (num == 0 || out.rc != BRIDGE_UPDATE_CONTINUE) {
        ESP_LOGI(TAG, "block %u: %s", (unsigned)num, out.why);
    }
    return true;
}
bool board_update_is_busy(void) {
    return out.waits;
}
bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    if (!out.waits) {
        return false;
    }
    out.waits = false;
    *rc       = out.rc;
    if (cap > 0) {
        snprintf(why, cap, "%s", out.why);
    }
    return true;
}
void board_update_cancel(void) {
    drop();
}
size_t board_update_status_get(char *text, size_t cap) {
    if (cap == 0) {
        return 0;
    }
    const int n = snprintf(text,
                           cap,
                           "%s",
                           up.done    ? "restarting"
                           : on_trial ? "on trial"
                                      : "ready");
    return (size_t)n < cap ? (size_t)n : cap - 1u;
}

/* --- The running image ---------------------------------------------------------------- */
void update_start(void) {
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t   st;
    on_trial = esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
    ESP_LOGI(TAG, "%s runs from %s%s", BOARD_ID, run->label, on_trial ? ", on trial" : "");
}

bool board_image_is_confirmed(void) {
    return !on_trial;
}

static void trial_poll(uint32_t now_ms) {
    static uint32_t well_ms, tried_ms;
    static bool     well, tried;
    char            address[NETWORK_ADDRESS_MAX];
    network_address_get(address);
    if (address[0] == '\0' || network_setup_is_on()) {
        well = false;
    } else if (!well) {
        well    = true;
        well_ms = now_ms;
    }
    if (well && now_ms - well_ms >= UPDATE_CONFIRM_MS
        && (!tried || now_ms - tried_ms >= UPDATE_RETRY_MS)) {
        tried    = true;
        tried_ms = now_ms;
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            on_trial = false;
            ESP_LOGI(TAG, "the new image is kept");
            return;
        }
        ESP_LOGE(TAG, "the new image could not be confirmed, trying again");
    }
    if (now_ms >= UPDATE_TRIAL_MS) { /* since the start */
        static bool said;
        if (!said) {
            said = true;
            ESP_LOGE(TAG, "no home network with the new image: going back to the old one");
        }
        settings_restart(now_ms, UPDATE_TRIAL_MS); /* any restart goes back */
    }
}

void update_poll(uint32_t now_ms) {
    static bool     seen;
    static uint32_t done_ms;
    if (on_trial) {
        trial_poll(now_ms);
    }
    if (!up.done) {
        return;
    }
    if (!seen) {
        seen    = true;
        done_ms = now_ms;
    } else if (now_ms - done_ms >= UPDATE_RESTART_MS) {
        settings_restart(now_ms, done_ms + UPDATE_RESTART_MS); /* once all is saved */
    }
}
