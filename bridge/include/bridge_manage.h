#ifndef BRIDGE_MANAGE_H
#define BRIDGE_MANAGE_H

/* Managing the bridge: the pairing window, updates, the images on it and a
 * restart. For whoever asks: a server today, a local protocol later
 * (docs/bridge-interfaces.md). Each caller turns the outcomes into its own
 * protocol's answers, and lets only those through who may ask.
 *
 * One caller at a time so far: a second one could take the first one's outcome.
 * Step 4 of the plan changes that. The framework's task alone. None of these
 * waits: what takes time is asked for with one function and collected with
 * another. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Pairing window ---------------------------------------------------------------- */
enum bridge_pairing_result {
    BRIDGE_PAIRING_OPENED,      /* a window opened */
    BRIDGE_PAIRING_WAS_OPEN,    /* a window was open already; left as it is */
    BRIDGE_PAIRING_CLOSED,      /* the open window closed */
    BRIDGE_PAIRING_WAS_CLOSED,  /* no window was open */
    BRIDGE_PAIRING_RX_ONLY,     /* this image only receives (RADIO_TX_ALLOWED 0) */
    BRIDGE_PAIRING_SELF_TARGET, /* a channel-26 build's named device is the bridge itself */
    BRIDGE_PAIRING_NO_FLASH,    /* flash not ready at boot */
    BRIDGE_PAIRING_NO_IDENTITY,
    BRIDGE_PAIRING_RADIO,       /* radio not ready to transmit */
    BRIDGE_PAIRING_QUEUED,      /* frames of the last window still queued */
    BRIDGE_PAIRING_NETWORK,     /* a network record exists but is not in use */
    BRIDGE_PAIRING_OPEN_FAILED, /* key, random numbers or target refused */
    BRIDGE_PAIRING_NO_RADIO,    /* the radio did not take it in time */
    BRIDGE_PAIRING_RESULT_COUNT,
};
/* Opens the window for secs, or for as long as the bridge allows, or closes
 * it. False if a request is in work. A request that the radio has taken always
 * ends with a result. */
bool bridge_pairing_request(bool open, uint32_t secs);
/* True if the radio had not taken it: it then never happens. */
bool bridge_pairing_withdraw(void);
/* Once per request. secs: how long the window stays open. */
bool bridge_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs);
bool bridge_pairing_is_open(void);

/* --- Updating the bridge -------------------------------------------------------------- */
/* An image comes in blocks of this many bytes; the last may be shorter. */
#define BRIDGE_UPDATE_BLOCK 1024u

enum bridge_update_result {
    BRIDGE_UPDATE_CONTINUE,   /* the block is stored: send the next one */
    BRIDGE_UPDATE_DONE,       /* the image is whole and checked; the bridge restarts into it */
    BRIDGE_UPDATE_BAD,        /* malformed block or image */
    BRIDGE_UPDATE_REFUSED,    /* not now, or not this image */
    BRIDGE_UPDATE_INCOMPLETE, /* not the block expected next */
    BRIDGE_UPDATE_TOO_LARGE,
    BRIDGE_UPDATE_FAILED, /* the flash failed */
};
/* The next block, copied. signed_in: the caller's own connection is good. */
bool bridge_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in);
bool bridge_update_is_busy(void);
bool bridge_update_result_take(enum bridge_update_result *rc, char *why, size_t cap);
/* The sender has gone: what was received is dropped. */
void bridge_update_cancel(void);
/* A line of text for whoever sends an image. */
size_t bridge_update_status_get(char *out, size_t cap);

/* --- The bridge itself ------------------------------------------------------------------ */
/* What is known of an image, as bits. */
#define BRIDGE_IMAGE_PENDING   (1u << 0) /* installed at the next start */
#define BRIDGE_IMAGE_PRESENT   (1u << 1)
#define BRIDGE_IMAGE_ACTIVE    (1u << 2) /* it runs */
#define BRIDGE_IMAGE_CONFIRMED (1u << 3) /* it ran well, and is not under test */
#define BRIDGE_BUILD_LEN       7u
struct bridge_images {
    bool     known;                       /* the two in flash have been read */
    uint32_t run_ver, cand_ver, prev_ver; /* the running one, the one to install, the one before;
                                           * 0 with no state */
    uint8_t run_st, cand_st, prev_st;
    char    build[BRIDGE_BUILD_LEN]; /* the commit it is built from, no end mark */
    uint8_t reset;                   /* why it last started, in tado's codes */
};
void bridge_images_get(struct bridge_images *out);
/* At the radio's next quiet moment, so that no flash write is cut short. */
void bridge_restart(void);

#endif
