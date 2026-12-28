/* What the bridge may send and when, whatever the radio chip. The chip's
 * driver keys the transmitter, and only after it has asked here:
 *   - the transmit gate (src/txgate.h) approves the frame, from our own
 *     address, on our network's channel and PAN;
 *   - the frame's airtime fits in the rolling hour's budget (src/airtime.h);
 *   - in a RADIO_PSA build: the pause after our last transmission, the longest
 *     transmission, and the one exception to the pause, a dialogue (src/psa.h).
 * The driver adds what only it can know: that the chip really holds the
 * registers it was given, its calibration, its power, and the last look at the
 * channel (src/cc110l.c, "TRANSMIT GUARD").
 *
 * Task context, except what is marked for the interrupt. The sending functions
 * themselves are the chip's: src/radio_chip.h. */
#ifndef TXRULES_H
#define TXRULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mac.h"
#include "phy.h"
#include "psa.h"
#include "timebase.h"
#include "txgate.h"

/* Master switch for the transmitter, set by the build, never here: the
 * CMake option RADIO_TX_ALLOWED (cmake/CMakeLists.txt, default ON; owner
 * decision 2026-11-17, docs/README.md "Project decisions"), passed as a
 * compile definition. Without it the build stops, so no file can pick up a
 * default of its own.
 *   1: the chip's transmit functions may key the transmitter, and only for
 *      a frame that these rules and the driver's own checks let through.
 *   0: a receive-only image (`make RADIO_TX_ALLOWED=0`): the transmit
 *      functions refuse, and the driver's guard panics on every access that
 *      could send. */
#ifndef RADIO_TX_ALLOWED
#error "RADIO_TX_ALLOWED comes from the build: CMake option, default ON, 0 for receive-only"
#elif RADIO_TX_ALLOWED != 0 && RADIO_TX_ALLOWED != 1
#error "RADIO_TX_ALLOWED must be 0 or 1"
#endif

/* What became of a frame handed to the chip's transmit functions. */
enum radio_tx_result {
    RADIO_TX_OK,
    RADIO_TX_DISABLED, /* RADIO_TX_ALLOWED is 0: a receive-only build */
    RADIO_TX_REFUSED,  /* by the transmit gate: txrules_verdict() says why */
    RADIO_TX_BUSY,     /* another frame of ours is still on the air; nothing was touched */
    RADIO_TX_NO_LOCK,  /* no valid calibration with PLL lock (radio_cal_ok()); not touched */
    RADIO_TX_DUTY,     /* the hour's airtime budget is spent (src/airtime.h); not touched */
    RADIO_TX_NO_PA,    /* no output power set and read back since the last reset; not touched */
    RADIO_TX_STATE,    /* the chip was found in a transmit state; abort and re-arm */
    RADIO_TX_SPI,      /* the chip did not answer; abort and re-arm */
    /* Polite access (src/psa.h; RADIO_PSA builds only, never returned in
     * 1 % mode); the chip was not touched: */
    RADIO_TX_TOFF, /* less than PSA_TOFF_US after our last transmission ended (G4) */
    RADIO_TX_TON,  /* the transmission would pass PSA_TON_US (G5) */
    /* radio_tx_start_cca() only, both modes: the channel's RSSI was at or
     * above the listen threshold at the last sample before the frame (G1,
     * G9). The chip was not touched. */
    RADIO_TX_CCA,
};

/* === For the radio task ===================================================== */

/* Our wire EUI-64, for the transmit gate. Without it nothing is sent. */
void txrules_set_identity(const uint8_t own[8]);
/* Our network's channel and PAN, from its record, for the transmit gate: its
 * channel is the only one anything goes out on (rule 1), and wake-up frames and
 * the beacon carry its PAN (#43, rule 6). Until txrules_set_net(), and after
 * txrules_no_net(), there is no network and nothing is sent. */
void txrules_set_net(uint8_t channel, uint16_t pan);
void txrules_no_net(void);

/* The transmit gate's last verdict. */
enum txgate_verdict txrules_verdict(void);

/* Airtime charged in the last hour, at most AIRTIME_BUDGET_US. */
uint32_t txrules_airtime_used_us(void);

/* True from a transmission's start until the driver has reported its end, or
 * until its airtime plus a 2 ms margin has passed: a transmit state reported
 * by the chip is then ours. Safe from any context. */
bool txrules_on_air(void);

/* Our transmissions and the gaps between them (src/psa.h, #80-#82). A
 * transmission is a frame, or frames of ours less than PSA_TDISREGARD_US
 * apart (a wake-up train with its frame); an Enhanced ACK is one of its
 * own.
 *   txrules_toff_left_us(): how long until PSA_TOFF_US has passed since the
 *     end of our last transmission (0: it has, or nothing was sent). Ends
 *     are taken as the frame's start plus its airtime charge
 *     (AIRTIME_FRAME_US), an upper bound. Called by the radio task on
 *     every loop pass, so that a 32-bit clock wrap (71.6 minutes without a
 *     frame) never shows an old end as recent.
 *   txrules_close_starts(): since boot, frames that started a new
 *     transmission less than PSA_TOFF_US after the end of the one before
 *     (G4 data, 1 % mode; a PSA build refuses them, RADIO_TX_TOFF). In a PSA
 *     build radio_ack_prepare() also refuses an ACK then (RADIO_TX_TOFF),
 *     unless it continues a dialogue (src/psa.h PSA_TON_DLG_US).
 *   txrules_ack_toff() (PSA builds): what Toff did to the last
 *     radio_ack_prepare(); ACK_TOFF_DIALOGUE only with RADIO_TX_OK, LONG
 *     and OTHER only with RADIO_TX_TOFF. */
uint32_t txrules_toff_left_us(void);
uint32_t txrules_close_starts(void);
#if RADIO_PSA
enum txrules_ack_toff {
    ACK_TOFF_NONE,     /* not within PSA_TOFF_US of our last transmission's end */
    ACK_TOFF_DIALOGUE, /* within it, continues a dialogue with the device: allowed */
    ACK_TOFF_LONG,     /* within it, the dialogue would pass PSA_TON_DLG_US: refused */
    ACK_TOFF_OTHER,    /* within it, our last transmission was not to this device
                        * (another device, a broadcast, a beacon, a train cut before
                        * its Data frame), or is still on the air: refused */
};
enum txrules_ack_toff txrules_ack_toff(void);
#endif

#if RADIO_PSA && RADIO_FP_COALESCE
/* The Frame Pending follow-up in a dialogue (radio_tx_followup(),
 * src/radio_chip.h).
 *   txrules_followup_toff_left_us(): txrules_toff_left_us() for such a frame
 *     to dst of len bytes keyed within lead_us (plus
 *     TXRULES_FOLLOWUP_SLACK_US) from now: 0 if the dialogue would let it
 *     go then, else the Toff left.
 *   txrules_followups_in_dialogue(): follow-ups sent within Toff under the
 *     dialogue reading since boot. */
#define TXRULES_FOLLOWUP_SLACK_US 10000u
uint32_t
txrules_followup_toff_left_us(const uint8_t dst[MAC_EUI_LEN], size_t len, uint32_t lead_us);
uint32_t txrules_followups_in_dialogue(void);
#endif

/* === For the chip's driver ================================================== */

/* A mark on the flags of radio_tx_followup()'s frame, for txrules_frame(),
 * which takes it off before the transmit gate sees them. */
#define TXRULES_FOLLOWUP 0x8000u

/* A frame the rules let through, from txrules_frame() to txrules_sent(). */
struct txrules_pass {
    uint32_t extra_us; /* charged besides the frame: the gap it continues over */
    bool     cont;     /* it continues the transmission of the frame before */
    bool     in_dlg;   /* a follow-up that Toff let go as part of a dialogue */
};

/* May this frame start now? The driver has made sure that no prepared ACK can
 * go out any more and that no frame of ours is on the air. channel: the one the
 * chip is on, TXGATE_NO_CHANNEL if that is not certain. answered, flags: as
 * radio_tx_answer(). */
enum radio_tx_result txrules_frame(uint8_t              channel,
                                   const uint8_t       *frame,
                                   size_t               len,
                                   const uint8_t       *answered,
                                   unsigned             flags,
                                   struct txrules_pass *pass);
/* The last thing before the chip is touched: charges the frame's airtime.
 * False: the hour's budget is spent. */
bool txrules_charge(size_t len, const struct txrules_pass *pass);
/* The frame has started (txrules_starts() just before). */
void txrules_sent(const uint8_t *frame, size_t len, const struct txrules_pass *pass);
/* The frame is over, or never started. */
void txrules_over(void);
/* For the next txrules_verdict(), if the driver itself refuses a frame. */
void txrules_refuse(enum txgate_verdict v);

/* The prepared Enhanced ACK: length byte, frame. prepared is the hand-over to
 * the interrupt that sends it: the task writes buf only while it is false, and
 * only the task sets it. */
struct txrules_ack {
    uint8_t       buf[1u + MAC_ACK_LEN];
    uint32_t      verified_us; /* the driver's read-back of the carrier it was prepared on */
    volatile bool prepared;
};
extern struct txrules_ack tx_ack;

/* The network that txrules_set_net() gave. Written by the task alone. */
extern struct txgate_net tx_net;
/* Rule 1 once more, when a prepared ACK goes out: the chip is on our network's
 * channel. For the interrupt, so inlined and without a call. */
static inline __attribute__((always_inline)) bool txrules_channel_holds(uint8_t channel) {
    return channel == tx_net.channel && channel <= TXGATE_MAX_CHANNEL;
}

/* May this Enhanced ACK go out? Then it is charged and in tx_ack, and the
 * interrupt may send it. tail_us: from now to the ACK's end, at most.
 * looked_us: when the driver last read the carrier back. */
enum radio_tx_result txrules_ack(uint8_t       channel,
                                 const uint8_t ack[MAC_ACK_LEN],
                                 const uint8_t answered[MAC_HDR_LEN],
                                 uint32_t      tail_us,
                                 uint32_t      looked_us);

/* A transmission of our own is on the air from its start (tx_start_us) for
 * tx_len_us. Written by the task (a frame) and by the interrupt (an Enhanced
 * ACK).
 *
 * The time is kept as a start and a length, and compared as an unsigned
 * elapsed time: an end time compared as a signed difference reads "still
 * on the air" from 35.8 to 71.6 minutes after the frame if nobody looked in
 * between, which in a quiet network nobody does, and the TX-state watch
 * would then take a stray TX state for ours. The elapsed time can still
 * wrap after 71.6 minutes; tx_active is cleared once the frame is over, so
 * that needs no call for 71.6 minutes, and the radio task calls
 * txrules_on_air() on every loop pass.
 *
 * Who may clear tx_active: the interrupt, which nothing preempts here, and
 * the task only while no ACK is prepared. Only a prepared ACK can make the
 * interrupt start a transmission, and only the task prepares one, so the
 * interrupt cannot set tx_active between the task's check and its store.
 * tx_ack.prepared is read first for that reason. */
extern volatile bool     tx_active;
extern volatile uint32_t tx_start_us, tx_len_us;

/* Time on air of a frame of n bytes, nominal (src/phy.h: the bytes around
 * the frame, 160 us per byte, IDLE to TX), plus a margin for the interrupt
 * and task that watch for it. Why this differs from the airtime charge:
 * src/phy.h, "Two estimates". */
#define TX_MARGIN_US 2000u
/* Just before the chip is told to send n bytes, in the task or in the
 * interrupt. Always inlined, as it was before stage S4 had more callers: the
 * interrupt's path to the ACK's start must not gain a call. */
static inline __attribute__((always_inline)) void txrules_starts(size_t n) {
    tx_len_us =
        (uint32_t)(PHY_FRAME_EXTRA_BYTES + n) * PHY_BYTE_US + PHY_IDLE_TO_TX_US + TX_MARGIN_US;
    tx_start_us = timebase_us();
    tx_active   = true;
}

#endif
