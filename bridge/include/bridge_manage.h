#ifndef BRIDGE_MANAGE_H
#define BRIDGE_MANAGE_H

/* Managing the bridge: the pairing window, updates, what the bridge is and a
 * restart. For whoever asks: a server's connection, the config page,
 * a local protocol (docs/bridge-interfaces.md). Each caller turns the outcomes
 * into its own protocol's answers, and lets only those through who may ask.
 *
 * What takes time is asked for with one function and collected with another;
 * none of them waits. Asking gives a ticket, never 0, and only that ticket
 * collects the outcome or takes the request back: so two callers never get
 * each other's. The framework's task alone. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Pairing window ---------------------------------------------------------------- */
enum bridge_pairing_result {
    BRIDGE_PAIRING_OPENED,     /* a window opened */
    BRIDGE_PAIRING_WAS_OPEN,   /* a window was open already; left as it is */
    BRIDGE_PAIRING_CLOSED,     /* the open window closed */
    BRIDGE_PAIRING_WAS_CLOSED, /* no window was open */
    BRIDGE_PAIRING_RX_ONLY,    /* this image only receives (RADIO_TX_ALLOWED 0) */
    BRIDGE_PAIRING_NO_FLASH,   /* flash not ready at boot */
    BRIDGE_PAIRING_NO_IDENTITY,
    BRIDGE_PAIRING_RADIO,       /* radio not ready to transmit */
    BRIDGE_PAIRING_QUEUED,      /* frames of the last window still queued */
    BRIDGE_PAIRING_NETWORK,     /* a network record exists but is not in use */
    BRIDGE_PAIRING_OPEN_FAILED, /* key or random numbers refused */
    BRIDGE_PAIRING_NO_RADIO,    /* the radio did not take it in time */
    BRIDGE_PAIRING_RESULT_COUNT,
};
/* Opens the window for secs, at most as long as the bridge allows, or closes
 * it. 0 if the radio still has a request: ask again. Also 0 to open it for no
 * time. One that the radio has
 * taken always ends with a result. */
uint32_t bridge_pairing_request(bool open, uint32_t secs);
/* False once the outcome was collected, the request withdrawn, or the outcome
 * dropped, as two later requests were made: there is nothing to wait for. */
bool bridge_pairing_is_known(uint32_t ticket);
/* True if the radio had not taken it: it then never happens. */
bool bridge_pairing_withdraw(uint32_t ticket);
/* Once per request. secs: how long the window stays open. A result that is not
 * collected holds nobody up. It is kept until two later requests were made. */
bool bridge_pairing_result_take(uint32_t ticket, enum bridge_pairing_result *rc, uint32_t *secs);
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
/* One sender at a time. A ticket for all blocks of an image, 0 while another
 * sender has the turn. The turn ends when the image is whole, when it is
 * cancelled, or when another sender asks after BRIDGE_UPDATE_SILENT_MS without
 * a block: what was received is then dropped. */
#define BRIDGE_UPDATE_SILENT_MS 120000u
uint32_t bridge_update_begin(uint32_t now_ms);
/* The ticket still has the turn. If not, no outcome comes for its block. */
bool bridge_update_is_held(uint32_t ticket);
/* The next block, copied. signed_in: the caller's own connection is good.
 * False without the turn, or while the block before is in work. */
bool bridge_update_block(uint32_t       ticket,
                         uint32_t       now_ms,
                         uint32_t       num,
                         bool           more,
                         const uint8_t *data,
                         size_t         len,
                         bool           signed_in);
/* A block is in work, maybe of a sender that is gone. */
bool bridge_update_is_busy(void);
/* Once per block. */
bool bridge_update_result_take(uint32_t                   ticket,
                               enum bridge_update_result *rc,
                               char                      *why,
                               size_t                     cap);
/* The sender has gone: what was received is dropped. Not if the last block is
 * already being stored: the image is then whole and checked, and the bridge
 * restarts into it. */
void bridge_update_cancel(uint32_t ticket);
/* A line of text for whoever sends an image. */
size_t bridge_update_status_get(char *out, size_t cap);

/* --- The bridge itself ------------------------------------------------------------------ */
/* What is known of an image, as bits. */
#define BRIDGE_IMAGE_PENDING   (1u << 0) /* installed at the next start */
#define BRIDGE_IMAGE_PRESENT   (1u << 1)
#define BRIDGE_IMAGE_ACTIVE    (1u << 2) /* it runs */
#define BRIDGE_IMAGE_CONFIRMED (1u << 3) /* it ran well, and is not under test */
#define BRIDGE_BUILD_LEN       7u
#define BRIDGE_INFO_SERIAL_MAX 17u /* with its NUL */
#define BRIDGE_IMAGE_ID_LEN    16u
struct bridge_info {
    char        serial[BRIDGE_INFO_SERIAL_MAX]; /* "" if the bridge has no identity */
    const char *server;                         /* for people: "with no server" */
    uint32_t    up_s;                           /* since it last started */
    uint8_t     reset;                          /* why it did, in tado's codes */
    bool        takes_updates;                  /* this board has bridge_update_begin() */
    bool        on_trial; /* the running image is new, and a restart may bring the old one back */
    /* The images: the running one, the one to install, the one before. */
    bool     known;                       /* the two in flash have been read */
    uint32_t run_ver, cand_ver, prev_ver; /* 0 with no state */
    uint8_t  run_st, cand_st, prev_st;
    uint8_t  run_id[BRIDGE_IMAGE_ID_LEN]; /* the first bytes of its SHA-256 */
    char     build[BRIDGE_BUILD_LEN];     /* the commit it is built from, no end mark */
};
void bridge_info_get(struct bridge_info *out);
/* At the radio's next quiet moment, so that no flash write is cut short. */
void bridge_restart(void);

#endif
