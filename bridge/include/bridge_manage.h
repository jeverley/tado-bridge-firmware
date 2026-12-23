#ifndef BRIDGE_MANAGE_H
#define BRIDGE_MANAGE_H

/* What a pairing request and an update can end in, for whoever asks: a
 * server, or later a local protocol (docs/bridge-interfaces.md, step 4, which adds
 * the functions). Each caller turns these into its own protocol's answers. */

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

#endif
