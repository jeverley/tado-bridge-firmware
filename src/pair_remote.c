/* The server's remote pairing trigger (#40). See pair_remote.h. */
#include "pair_remote.h"

#include "pair.h"

#include <string.h>

uint32_t pair_remote_window_ms(uint32_t dur_s) {
    return dur_s < PAIR_WINDOW_MS / 1000u ? dur_s * 1000u : PAIR_WINDOW_MS;
}

static const char *const texts[BRIDGE_PAIRING_RESULT_COUNT] = {
    [BRIDGE_PAIRING_OPENED]     = "window opened",
    [BRIDGE_PAIRING_WAS_OPEN]   = "window already open, left as it is",
    [BRIDGE_PAIRING_CLOSED]     = "window closed",
    [BRIDGE_PAIRING_WAS_CLOSED] = "no window was open",
    [BRIDGE_PAIRING_RX_ONLY]    = "receive-only image (RADIO_TX_ALLOWED 0)",
    [BRIDGE_PAIRING_SELF_TARGET] =
        "PAIR_TARGET_EUI64 (channel-26 build) is the bridge's own EUI-64",
    [BRIDGE_PAIRING_NO_FLASH]    = "flash not ready at boot",
    [BRIDGE_PAIRING_NO_IDENTITY] = "no identity",
    [BRIDGE_PAIRING_RADIO]       = "radio not ready to transmit (no PLL lock or interrupts off)",
    [BRIDGE_PAIRING_QUEUED]  = "frames of the last window still queued; try again in a few seconds",
    [BRIDGE_PAIRING_NETWORK] = "a network record exists but is not in use, no new network over it",
    [BRIDGE_PAIRING_OPEN_FAILED] = "window not opened (key not read back, no random numbers, or "
                                   "bad name)",
    [BRIDGE_PAIRING_NO_RADIO]    = "the radio task did not take it in time",
};

const char *pair_remote_text(enum bridge_pairing_result rc) {
    return (unsigned)rc < BRIDGE_PAIRING_RESULT_COUNT ? texts[rc] : "?";
}

/* --- Hand-over ------------------------------------------------------------------ */
/* LDREX/STREX on the Cortex-M4 (see src/handoff.c); the same builtins on
 * the host. The request and the outcome are plain fields: each is written
 * only by the side that owns the slot in that state, before the release
 * that passes the slot on. */
enum { EMPTY, POSTED, CLAIMED, DONE };

static uint32_t slot;
static bool     req_open;
static uint32_t req_window_ms;
static uint8_t  res_rc;
static uint32_t res_secs;

static bool cas(uint32_t want, uint32_t to) {
    return __atomic_compare_exchange_n(&slot, &want, to, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static uint32_t state(void) {
    return __atomic_load_n(&slot, __ATOMIC_ACQUIRE);
}

bool pair_remote_post(bool open, uint32_t window_ms) {
    if (state() != EMPTY) {
        return false;
    }
    req_open      = open;
    req_window_ms = window_ms;
    __atomic_store_n(&slot, (uint32_t)POSTED, __ATOMIC_RELEASE);
    return true;
}

bool pair_remote_withdraw(void) {
    return cas(POSTED, EMPTY);
}

bool pair_remote_result(enum bridge_pairing_result *rc, uint32_t *secs) {
    if (state() != DONE) {
        return false;
    }
    *rc   = (enum bridge_pairing_result)res_rc;
    *secs = res_secs;
    __atomic_store_n(&slot, (uint32_t)EMPTY, __ATOMIC_RELEASE);
    return true;
}

bool pair_remote_pending(void) {
    return state() == POSTED;
}

bool pair_remote_claim(bool *open, uint32_t *window_ms) {
    if (!cas(POSTED, CLAIMED)) {
        return false;
    }
    *open      = req_open;
    *window_ms = req_window_ms;
    return true;
}

void pair_remote_finish(enum bridge_pairing_result rc, uint32_t secs) {
    if (state() != CLAIMED) {
        return;
    }
    res_rc   = (uint8_t)rc;
    res_secs = secs;
    __atomic_store_n(&slot, (uint32_t)DONE, __ATOMIC_RELEASE);
}
