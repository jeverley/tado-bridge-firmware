/* Transmit gate (#17). Rules and their sources: src/txgate.h. */
#include "txgate.h"

#include "mac.h"
#include "phy.h"

#include <string.h>

_Static_assert(TXGATE_MAX_CHANNEL <= PHY_MAX_CHANNEL, "a network's channel is one of the plan");

enum txgate_verdict txgate_check_channel(const struct txgate_net *net, uint8_t channel) {
    if (!txgate_channel_allowed(net->channel)) {
        return TXGATE_NO_NETWORK;
    }
    if (channel > PHY_MAX_CHANNEL) {
        return TXGATE_OFF_PLAN;
    }
    return channel == net->channel ? TXGATE_OK : TXGATE_OTHER_CHANNEL;
}

/* Byte offsets in the frames checked below, after FCF(2) and seq (layouts:
 * src/mac.h; the beacon and its request at MAC_BEACON below). */
#define OFF_DST          3   /* Data, broadcast: destination (8; ff ff for a broadcast) */
#define DATA_OFF_SRC     11  /* Data: source, its first DATA_SRC_LEN bytes */
#define DATA_SRC_LEN     5   /* the rest is mac_eui_suffix */
#define BCAST_OFF_SRC    5   /* broadcast: source (8) */
#define ACK_OFF_PHASE    21  /* Enhanced ACK: CSL phase (2 LE) */
#define BEACON_LEN       32u /* PAIR_BEACON_LEN (src/pair.h) */
#define BEACON_OFF_PAN   3
#define BEACON_OFF_DST   5
#define BEACON_OFF_SRC   13 /* source, its first BEACON_SRC_CLEAR bytes */
#define BEACON_SRC_CLEAR 3
#define BREQ_OFF_DST     3 /* Beacon Request: destination PAN and address, ff ff ff ff */
#define BREQ_OFF_SRC     7 /* Beacon Request: source (8) */

static bool eui_set(const uint8_t own[8]) {
    static const uint8_t zero[8];
    return own && memcmp(own, zero, 8) != 0 && memcmp(own + 5, mac_eui_suffix, 3) == 0;
}

enum txgate_verdict txgate_check_frame(const struct txgate_net *net,
                                       uint8_t                  channel,
                                       const uint8_t            own[8],
                                       const uint8_t           *f,
                                       size_t                   len,
                                       const uint8_t           *answered,
                                       unsigned                 flags) {
    enum txgate_verdict v = txgate_check_channel(net, channel);
    if (v != TXGATE_OK) {
        return v;
    }
    if (!eui_set(own)) {
        return TXGATE_NO_IDENTITY;
    }
    if (!f || len < 2 || len > MAC_FRAME_MAX) {
        return TXGATE_BAD_LENGTH;
    }

    switch (mac_classify(f, len)) {
        case MAC_WAKEUP: {
            struct mac_wakeup w;
            uint8_t           again[MAC_WAKE_LEN];
            if (len != MAC_WAKE_LEN || !mac_parse_wakeup(f, len, &w)) {
                return TXGATE_BAD_LENGTH;
            }
            mac_build_wakeup(again, w.pan, w.seq, w.dst_short, w.rendezvous);
            if (memcmp(again, f, MAC_WAKE_LEN) != 0) {
                return TXGATE_MALFORMED;
            }
            if (!mac_pan_usable(net->pan) || w.pan != net->pan) {
                return TXGATE_BAD_PAN; /* rule 6 */
            }
            return TXGATE_OK;
        }

        case MAC_DATA:
        case MAC_DATA_PENDING:
            if (len < MAC_HDR_LEN + MAC_SHIM_LEN + MAC_FCS_LEN + MAC_MIC_LEN) {
                return TXGATE_BAD_LENGTH;
            }
            if (memcmp(f + DATA_OFF_SRC, own, DATA_SRC_LEN) != 0) {
                return TXGATE_NOT_OUR_SRC;
            }
            if (memcmp(f + OFF_DST, own, MAC_EUI_LEN) == 0) {
                return TXGATE_MALFORMED; /* a frame to ourselves */
            }
            return TXGATE_OK;

        case MAC_BROADCAST:
            if (len < MAC_HDR_LEN + 2u + MAC_FCS_LEN + MAC_MIC_LEN) {
                return TXGATE_BAD_LENGTH;
            }
            if (f[OFF_DST] != 0xFF || f[OFF_DST + 1] != 0xFF) {
                return TXGATE_MALFORMED;
            }
            return memcmp(f + BCAST_OFF_SRC, own, MAC_EUI_LEN) == 0 ? TXGATE_OK
                                                                    : TXGATE_NOT_OUR_SRC;

        case MAC_ENH_ACK: {
            uint8_t want[MAC_ACK_LEN];
            if (len != MAC_ACK_LEN) {
                return TXGATE_BAD_LENGTH;
            }
            if (!answered) {
                return TXGATE_NO_ANSWER;
            }
            /* Rebuilt from the answered frame: refused unless that frame is
             * a unicast Data frame addressed to us, and the ACK is its
             * answer byte for byte (only the CSL phase is the caller's). */
            if (!mac_ack_for_data(want,
                                  answered,
                                  own,
                                  (uint16_t)(f[ACK_OFF_PHASE] | f[ACK_OFF_PHASE + 1] << 8))) {
                return TXGATE_NOT_FOR_US;
            }
            return memcmp(want, f, MAC_ACK_LEN) == 0 ? TXGATE_OK : TXGATE_WRONG_ANSWER;
        }

        case MAC_BEACON: {
            /* 18 ec seq | pan | dst(8) | src[0:3] || sealed: src[3:8] | 04 |
             * counter(4) | FCS || MIC, answering 0b e8 seq | ff ff | ff ff |
             * src(8) | 04 || ... (freedo tado/beacon.go:17-23). Only the first
             * three bytes of our address are in the clear; the rest is
             * sealed with the frame counter. Pairing only; the caller
             * checks that a window is open and takes this joiner now
             * (src/pair.c: any tado device since #62, one exchange at a
             * time). */
            static const uint8_t bcast[4] = {0xFF, 0xFF, 0xFF, 0xFF};
            if (len != BEACON_LEN) {
                return TXGATE_BAD_LENGTH;
            }
            if (!(flags & TXGATE_PAIRING)) {
                return TXGATE_NOT_PAIRING;
            }
            if (!answered) {
                return TXGATE_NO_ANSWER;
            }
            if (mac_classify(answered, MAC_HDR_LEN) != MAC_BEACON_REQUEST
                || memcmp(answered + BREQ_OFF_DST, bcast, sizeof bcast) != 0) {
                return TXGATE_WRONG_ANSWER;
            }
            if (!mac_pan_usable(net->pan)
                || (f[BEACON_OFF_PAN] | f[BEACON_OFF_PAN + 1] << 8) != net->pan) {
                return TXGATE_BAD_PAN; /* rule 6 */
            }
            if (memcmp(f + BEACON_OFF_SRC, own, BEACON_SRC_CLEAR) != 0) {
                return TXGATE_NOT_OUR_SRC;
            }
            if (memcmp(f + BEACON_OFF_DST, answered + BREQ_OFF_SRC, MAC_EUI_LEN) != 0
                || memcmp(answered + BREQ_OFF_SRC, own, MAC_EUI_LEN) == 0) {
                return TXGATE_WRONG_ANSWER;
            }
            return TXGATE_OK;
        }

        default:
            return TXGATE_BAD_CLASS;
    }
}

const char *txgate_reason(enum txgate_verdict v) {
    static const char *const s[] = {
        [TXGATE_OK]            = "ok",
        [TXGATE_OFF_PLAN]      = "the radio is on no channel of the plan",
        [TXGATE_NO_NETWORK]    = "no network",
        [TXGATE_OTHER_CHANNEL] = "not on our network's channel",
        [TXGATE_NO_IDENTITY]   = "own EUI-64 not set",
        [TXGATE_BAD_LENGTH]    = "bad frame length",
        [TXGATE_BAD_CLASS]     = "frame class the bridge does not send",
        [TXGATE_NOT_OUR_SRC]   = "source address is not ours",
        [TXGATE_NO_ANSWER]     = "answer without the frame it answers",
        [TXGATE_NOT_FOR_US]    = "answered frame is not addressed to us",
        [TXGATE_WRONG_ANSWER]  = "does not match the answered frame",
        [TXGATE_MALFORMED]     = "malformed frame",
        [TXGATE_NOT_PAIRING]   = "a beacon outside pairing",
        [TXGATE_BAD_PAN]       = "PAN is not our network's",
    };
    return (unsigned)v < sizeof s / sizeof s[0] && s[v] ? s[v] : "?";
}
