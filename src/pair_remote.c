/* The server's remote pairing trigger (#40). See pair_remote.h. */
#include "pair_remote.h"

#include "pair.h"

#include <string.h>

uint32_t pair_remote_window_ms(uint32_t dur_s) {
    return dur_s < PAIR_WINDOW_MS / 1000u ? dur_s * 1000u : PAIR_WINDOW_MS;
}

static const char *const texts[PAIR_REMOTE_RC_COUNT] = {
    [PAIR_REMOTE_FORWARD]     = "for the radio task",
    [PAIR_REMOTE_OPENED]      = "window opened",
    [PAIR_REMOTE_WAS_OPEN]    = "window already open, left as it is",
    [PAIR_REMOTE_CLOSED]      = "window closed",
    [PAIR_REMOTE_WAS_CLOSED]  = "no window was open",
    [PAIR_REMOTE_NOT_OURS]    = "the path names another bridge's serial",
    [PAIR_REMOTE_METHOD]      = "not a POST",
    [PAIR_REMOTE_MALFORMED]   = "malformed payload (one TLV 0x01 of 4 bytes, the duration, needed)",
    [PAIR_REMOTE_RX_ONLY]     = "receive-only image (RADIO_TX_ALLOWED 0)",
    [PAIR_REMOTE_SELF_TARGET] = "PAIR_TARGET_EUI64 (channel-26 build) is the bridge's own EUI-64",
    [PAIR_REMOTE_NO_FLASH]    = "flash not ready at boot",
    [PAIR_REMOTE_NO_IDENTITY] = "no identity",
    [PAIR_REMOTE_RADIO]       = "radio not ready to transmit (no PLL lock or interrupts off)",
    [PAIR_REMOTE_QUEUED]  = "frames of the last window still queued; try again in a few seconds",
    [PAIR_REMOTE_NETWORK] = "a network record exists but is not in use, no new network over it",
    [PAIR_REMOTE_OPEN_FAILED] = "window not opened (key not read back, no random numbers, or "
                                "bad name)",
    [PAIR_REMOTE_NO_RADIO]    = "the radio task did not take it in time",
};

const char *pair_remote_text(enum pair_remote_rc rc) {
    return (unsigned)rc < PAIR_REMOTE_RC_COUNT ? texts[rc] : "?";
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

bool pair_remote_result(enum pair_remote_rc *rc, uint32_t *secs) {
    if (state() != DONE) {
        return false;
    }
    *rc   = (enum pair_remote_rc)res_rc;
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

void pair_remote_finish(enum pair_remote_rc rc, uint32_t secs) {
    if (state() != CLAIMED) {
        return;
    }
    res_rc   = (uint8_t)rc;
    res_secs = secs;
    __atomic_store_n(&slot, (uint32_t)DONE, __ATOMIC_RELEASE);
}
