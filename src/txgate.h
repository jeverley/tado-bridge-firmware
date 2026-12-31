/* Transmit gate (#17): the rules every transmission has to pass, as pure
 * functions, so they can be tested on the host and enforced at the lowest
 * layer that keys the transmitter (src/txrules.h, which the radio's driver
 * asks before every frame).
 *
 * Rules (CLAUDE.md "Hard rules", docs/boards/ib01/test-bench.md):
 *   1. Transmit only on the channel of the bridge's own network, the one its
 *      network record holds. Without a network nothing is sent. No channel is
 *      special (fork owner, 2026-12-28; until then channel 26 was closed to
 *      every normal image). The driver says which channel the chip really is
 *      on, from what sets its carrier, so a changed base frequency or spacing
 *      counts as off the plan.
 *   2. A network's channel is one on which our limits on time on air hold:
 *      TXGATE_MIN_CHANNEL to TXGATE_MAX_CHANNEL, below.
 *   3. An Enhanced ACK is sent only as the exact answer to a unicast Data
 *      frame addressed to our own EUI-64.
 *   4. Every other frame carries our own EUI-64 as its source, and only the
 *      frame classes a coordinator sends are let through.
 *   5. A beacon goes out only as part of pairing, as the answer to a Beacon
 *      Request, to its sender. A Beacon Request is a broadcast: since #62
 *      (owner decision 2026-12-10, CLAUDE.md) the bridge answers any tado
 *      device's inside a pairing window the owner opened, as stock does; the
 *      window is the caller's (src/pair.h; the gate cannot see it), and so is
 *      the choice of device.
 *   6. Wake-up frames and the Enhanced Beacon carry the PAN of the bridge's
 *      network, from its record too (#43). */
#ifndef TXGATE_H
#define TXGATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The channel of a new network: the build option RADIO_NET_CHANNEL, default 26,
 * as tado's own bridge uses (fork owner, 2026-12-28; `make RADIO_NET_CHANNEL=16`
 * for tests near a network that must not notice them). It has no say in a
 * network that exists: the record holds that one's channel. */
#ifndef RADIO_NET_CHANNEL
#error "RADIO_NET_CHANNEL comes from the build: CMake option, default 26 (make RADIO_NET_CHANNEL=n)"
#endif

/* Channels a network may have. The limits on time on air (src/airtime.h, 1 %
 * or polite access, at most 25 mW) are those of 865-868 MHz and 868.0-868.6 MHz
 * (docs/polite-access-plan.md, "The rules"). Channels 10 (865.124 MHz) to 27
 * (868.524 MHz) lie inside with the whole signal; the plan's others, 0-9 and
 * 28-49, have other rules [I]. */
#define TXGATE_MIN_CHANNEL 10u
#define TXGATE_MAX_CHANNEL 27u
#define TXGATE_NO_CHANNEL  0xFFu /* none, or not certain */
#if RADIO_NET_CHANNEL < 10 || RADIO_NET_CHANNEL > 27
#error "RADIO_NET_CHANNEL must be 10-27, the channels our limits on time on air are made for"
#endif
#define TXGATE_PASTE_(a, b) a##b
#define TXGATE_U_(n)        TXGATE_PASTE_(n, u)
#define TXGATE_NEW_CHANNEL  TXGATE_U_(RADIO_NET_CHANNEL)

static inline bool txgate_channel_allowed(uint8_t channel) {
    return channel >= TXGATE_MIN_CHANNEL && channel <= TXGATE_MAX_CHANNEL;
}

/* The bridge's network, as far as the gate needs it. Without one: channel
 * TXGATE_NO_CHANNEL, PAN MAC_PAN_NONE. */
struct txgate_net {
    uint16_t pan;
    uint8_t  channel;
};

enum txgate_verdict {
    TXGATE_OK = 0,
    TXGATE_OFF_PLAN,      /* the radio is on no channel of the plan, or that is not certain */
    TXGATE_NO_NETWORK,    /* the bridge has no network */
    TXGATE_OTHER_CHANNEL, /* rule 1: not on our network's channel */
    TXGATE_NO_IDENTITY,   /* own EUI-64 not set */
    TXGATE_BAD_LENGTH,
    TXGATE_BAD_CLASS,    /* a frame class the bridge never sends */
    TXGATE_NOT_OUR_SRC,  /* source address is not ours */
    TXGATE_NO_ANSWER,    /* an ACK or beacon without the frame it answers */
    TXGATE_NOT_FOR_US,   /* the answered frame is not addressed to us */
    TXGATE_WRONG_ANSWER, /* the ACK or beacon does not match the answered frame */
    TXGATE_MALFORMED,
    TXGATE_NOT_PAIRING, /* rule 5: a beacon outside pairing */
    TXGATE_BAD_PAN,     /* rule 6: a wake-up frame or beacon not for our network's PAN */
};

/* For log lines. */
const char *txgate_reason(enum txgate_verdict v);

/* Rules 1 and 2 for the channel the radio is on. Checked for every frame, and
 * for an Enhanced ACK again when it goes out (there as a plain comparison,
 * src/txrules.h txrules_channel_holds()). */
enum txgate_verdict txgate_check_channel(const struct txgate_net *net, uint8_t channel);

/* The frame is part of pairing (rule 5). The caller sets it for frames sent
 * under the pairing key; the gate cannot see the key. */
#define TXGATE_PAIRING 0x01u

/* All rules for one frame (without the radio's CRC). channel is the one the
 * radio is on. answered is the first 16 bytes of the received frame that an
 * Enhanced ACK or an Enhanced Beacon answers, NULL for every other frame. own
 * is our wire EUI-64. */
enum txgate_verdict txgate_check_frame(const struct txgate_net *net,
                                       uint8_t                  channel,
                                       const uint8_t            own[8],
                                       const uint8_t           *frame,
                                       size_t                   len,
                                       const uint8_t           *answered,
                                       unsigned                 flags);

#endif
