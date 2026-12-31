/* What this bridge gives the core of the bridge framework, which every image
 * has (bridge/include/board_interface.h): its identity, the update task and the
 * board itself. The devices are in devices.c. */
#include "board_interface.h"

#include "board.h"
#include "build_id.h"
#include "fault_led.h"
#include "fwupd_task.h"
#include "heap_borrow.h"
#include "identity.h"
#include "image_desc.h"
#include "image_report.h"
#include "log.h"
#include "server_mode.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

static uint32_t now_ms(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* --- Identity ---------------------------------------------------------------- */
/* No identity record (#21): the power LED shows FAULT_IDENTITY, short
 * flashes and a pause every 2.5 s (src/fault_led.h), as fault_flash_ms() in
 * src/net.c does for the entropy code (docs/boards/ib01/hardware.md, "LED roles"), but
 * without blocking: this task keeps its watchdog check-in and the Ethernet
 * side. The net task drives the power LED only after the entropy check
 * passed, so the two codes never mix. At the tick counter's wrap one cycle
 * is cut short. */
_Static_assert(FAULT_IDENTITY <= FAULT_LED_CODE_MAX, "the flashes fit the cycle");

enum bridge_identity_state board_identity_get(const struct store_id **out) {
    *out = NULL;
    switch (identity_state()) {
        case IDENTITY_PENDING:
            return BRIDGE_IDENTITY_PENDING;
        case IDENTITY_NONE:
            board_led(LED_POWER, fault_led_on(FAULT_IDENTITY, now_ms()));
            return BRIDGE_IDENTITY_NONE;
        default:
            *out = identity();
            return BRIDGE_IDENTITY_READY;
    }
}

/* --- Updates ------------------------------------------------------------------------- */
bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    return fwupd_task_submit(num, more, data, len, signed_in);
}

bool board_update_is_busy(void) {
    return fwupd_task_busy();
}

/* The same outcomes, under the names that every caller has. */
#define SAME(x) _Static_assert((int)BRIDGE_UPDATE_##x == (int)FWUPD_##x, #x)
SAME(CONTINUE);
SAME(DONE);
SAME(BAD);
SAME(REFUSED);
SAME(INCOMPLETE);
SAME(TOO_LARGE);
SAME(FAILED);
_Static_assert(BRIDGE_UPDATE_BLOCK == FWUPD_BLOCK, "one block");

bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    enum fwupd_rc r;
    if (!fwupd_task_result(&r, why, cap)) {
        return false;
    }
    *rc = (enum bridge_update_result)r;
    return true;
}

void board_update_cancel(void) {
    fwupd_task_abort();
}

size_t board_update_status_get(char *out, size_t cap) {
    return fwupd_status_text(out, cap);
}

/* fwupd_info() copies the update task's status in a short critical section
 * (src/fwupd_task.c). */
void board_info_get(struct bridge_info *out) {
    struct fwupd_info in;
    fwupd_info(&in);
    image_report_from(out, &in, build_id, watchdog_stock_reset_code(watchdog_reset_csr()));
    out->run_ver = image_desc.fw_version; /* also before the update task has looked */
    /* Their number too, as the tick count starts again after 49 days. */
    TimeOut_t t;
    vTaskSetTimeOutState(&t);
    out->up_s = (uint32_t)((((uint64_t)(uint32_t)t.xOverflowCount << 32) + t.xTimeOnEntering)
                           * portTICK_PERIOD_MS / 1000u);
    out->takes_updates = true;
    out->on_trial      = in.testing;
    out->server        = SERVER_MODE_NONE   ? "with no server"
                         : SERVER_MODE_TADO ? "beside tado's cloud"
                                            : "beside its own server";
    const struct store_id *id;
    if (board_identity_get(&id) == BRIDGE_IDENTITY_READY && id) {
        strncpy(out->serial, id->serial, sizeof out->serial - 1u); /* cleared above */
    }
}
_Static_assert(BRIDGE_INFO_SERIAL_MAX == STORE_ID_SERIAL_MAX + 1u, "the identity's");

/* --- Bridge ---------------------------------------------------------------------------- */
void board_restart(void) {
    fwupd_task_restart();
}

void board_light_set(bool on) {
    board_led(LED_CLOUD, on);
}

void board_log_write(const char *line) {
    log_line(line);
}

void *board_memory_borrow(size_t n) {
    return heap_borrow(n);
}

void board_memory_give_back(void *p) {
    heap_give_back(p);
}
