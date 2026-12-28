/* Between the radio task and the radio chip it runs on. The task's shared
 * files (src/radio.c, src/radio_rx.c, src/radio_csl.c, src/radio_pair.c) know
 * frames, times and signal strengths, but no register, buffer or pin of a chip
 * (tests/host/check_layers.sh). Each chip has its own part, and a build takes
 * one. The CC110L's, which is also the CC1101's: src/radio_bringup.c,
 * src/radio_cc110l_rx.c and src/radio_cc110l_tx.c over the driver
 * src/cc110l.c, with src/radio_cc110l.h between them.
 *
 * What may be sent and when is the same for every chip: src/txrules.h. The
 * chip's part asks there before it sends, and adds what only it can know.
 *
 * Everything here is called in the radio task; the interrupts write the
 * variables marked volatile. Included through
 * src/radio_internal.h. */
#ifndef RADIO_CHIP_H
#define RADIO_CHIP_H

#include "mac.h"
#include "txrules.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* === What the chip's part offers =============================================== */

/* --- Interrupts ------------------------------------------------------------------
 * Storm guard: more than STORM_MAX_EDGES interrupts of the chip within
 * STORM_WINDOW_US turn them off and set NOTE_STORM. */
#define STORM_WINDOW_US 1000u
#define STORM_MAX_EDGES 32u

/* The chip's interrupts are on, so it is configured too; cleared by the storm
 * guard in the interrupt. */
extern volatile bool gdo_irq_on;
/* Enhanced ACK attempts of the interrupt that failed after the chip had been
 * stopped for them. */
extern volatile uint32_t acks_failed;
/* PSA builds: Enhanced ACKs the interrupt did not send after its listen (busy,
 * or past the deadline). */
extern volatile uint32_t acks_cca_busy, acks_cca_late;

/* Once, before radio_configure(). */
void gdo_irq_setup(void);

/* --- Bring-up, calibration, health ------------------------------------------------ */
/* Last calibration attempt, and last calibration with lock, on now64(). */
extern uint64_t cal_at, cal_good_at;
/* Recalibration period (#11), with its policy in src/radio_bringup.c. */
#define RECAL_PERIOD_MS 300000u
/* A calibration older than this does not count for sending. Compared on the
 * 32-bit microsecond clock, which wraps after 71 minutes: see
 * radio_cal_expire(). */
#define RADIO_CAL_MAX_AGE_US (12u * 60u * 1000000u)
_Static_assert(RADIO_CAL_MAX_AGE_US < 0x80000000u, "age compared on the 32-bit clock");

/* Reset, load and verify the configuration, calibrate, receive on this channel
 * of the plan (src/phy.h). */
bool radio_configure(uint8_t channel);
/* The same at run time, on the same channel: first checks that the chip does not transmit and stops
 * it. */
void radio_reinit(void);
/* Calibrate and go back to receiving, at a quiet moment. */
void radio_recalibrate(void);
/* The chip still holds our configuration and receives. */
void health_check(void);
/* Asks the chip for its state and acts on a transmission that is not ours
 * (src/radio.c, "TX-state watch"); false if the chip was stopped and the caller
 * must re-initialise. */
bool tx_watch(void);

/* --- Receive ----------------------------------------------------------------------- */
/* The receiver's share of a task loop pass; bits: the notifications just taken.
 * Gives each complete frame to radio_frame(). */
void rx_service(uint32_t bits);
/* A frame is being taken: rx_service() is wanted every tick. */
bool radio_rx_open(void);
/* A frame is on the air at this moment. */
bool radio_on_air(void);
/* Either of the two: nothing that disturbs the receiver may start. */
bool packet_arriving(void);
/* A count that changes whenever a frame starts or ends: the same value twice
 * means neither happened in between. */
uint32_t radio_rx_mark(void);
/* The frame that was on the air at mark still is. Within the critical section. */
bool radio_rx_same(uint32_t mark);
/* After NOTE_STORM: forget what was noted of the frame arriving. */
void radio_rx_storm(void);
/* Drop the frame being taken and any prepared ACK, and receive again. */
bool rx_flush_and_arm(void);
/* The signal on the channel now, in half dB. False if the chip did not answer:
 * *x2 then says nothing. */
bool radio_rssi_x2(int *x2);

/* --- Send ---------------------------------------------------------------------------
 * The only way to the transmitter. */

/* The transmitter may be used as far as calibration goes: locked at the last
 * one, no failure since the last bring-up, and not too old. radio_cal_expire():
 * from the task's 64-bit clock, which sees an age that the 32-bit check cannot
 * after a timer wrap (71 minutes). */
bool radio_cal_ok(void);
void radio_cal_expire(void);

/* The chip is still on the carrier, and at the power, that it was last given.
 * If not, nothing is sent until the radio is configured again. radio_tx_start()
 * does this for every frame. For an Enhanced ACK the caller does, before each
 * radio_ack_prepare(): one look covers one ACK, for a short time only. */
bool radio_tx_verify(void);

/* Sends a frame (without the radio's CRC), if the driver's checks and the rules
 * let it through (RADIO_TX_OK: it has started). Drops a prepared Enhanced ACK,
 * and what the receiver holds. The chip goes back to receiving by itself after
 * the frame. flags: TXGATE_*. radio_tx_finish() then waits for it. */
enum radio_tx_result radio_tx_start(const uint8_t *frame, size_t len, unsigned flags);

/* The same for the first frame after a listen (src/cca.h, #78): one more
 * RSSI reading after the gate's checks and before the airtime charge, the
 * listen's last sample, right before the frame (CC110L: about 50 us [I]); at
 * or above the threshold (PSA_CCA_BUSY_DBM) the frame is refused, RADIO_TX_CCA,
 * and nothing is charged. */
enum radio_tx_result radio_tx_start_cca(const uint8_t *frame, size_t len, unsigned flags);

#if RADIO_PSA && RADIO_FP_COALESCE
/* radio_tx_start_cca() for the coordinator's Frame Pending follow-up (#76,
 * src/csl.c fp_start(), the only caller through src/radio_csl.c,
 * CSL_SEND_FOLLOWUP; owner decision 2026-12-17: the dialogue reading of
 * src/psa.h PSA_TON_DLG_US extended to it). Within PSA_TOFF_US of our last
 * transmission it goes, where every other frame of the task gets
 * RADIO_TX_TOFF, only if it continues a dialogue: a unicast Data frame, not a
 * pairing one (TXGATE_PAIRING), to the device our last transmission was to, the
 * last Data frame of ours in that dialogue carried Frame Pending, and from the
 * dialogue's start to this frame's end at most PSA_TON_DLG_US. It then
 * continues that dialogue (same device, same start), so that our Enhanced ACKs
 * to the device's next frames keep the dialogue reading. Everything else as
 * radio_tx_start_cca(): gate, Ton, the listen's last sample, airtime. */
enum radio_tx_result radio_tx_followup(const uint8_t *frame, size_t len, unsigned flags);
#endif

/* The same for a frame that answers a received one, which the transmit
 * gate needs to see: the Enhanced Beacon answering a Beacon Request
 * (answered: the request's first 16 bytes; flags: TXGATE_PAIRING; #19).
 * Refused without answered. */
enum radio_tx_result radio_tx_answer(const uint8_t *frame,
                                     size_t         len,
                                     const uint8_t  answered[MAC_HDR_LEN],
                                     unsigned       flags);

/* Enhanced ACK, in two steps so that it can start well inside 1 ms after
 * the Data frame (docs/radio.md "ACK prebuild"): this prepares it while the
 * Data frame is still arriving, and the chip's interrupt sends it when that
 * frame is complete and sound. The transmit gate checks that ack is the exact
 * answer to answered (the frame's first 16 bytes), a unicast Data frame
 * addressed to us. No access to the chip and no waiting, so the caller can run
 * it with the chip's interrupts masked, in the same critical section in which
 * it checks that this frame is still the one on the air. Refused without
 * radio_tx_verify() since the last frame or ACK. radio_ack_cancel() drops a
 * prepared ACK. Each one is sent at most once. */
enum radio_tx_result radio_ack_prepare(const uint8_t ack[MAC_ACK_LEN],
                                       const uint8_t answered[MAC_HDR_LEN]);
void                 radio_ack_cancel(void);

/* After the driver has touched the chip for a frame of ours. started: its
 * transmission began. Waits until the frame is out and the chip is on its way
 * back to receiving. False if it failed: counted, stopped, and receiving again. */
bool radio_tx_finish(bool started);

/* === What the chip's part calls ================================================== */

#define RADIO_FE_NONE 0x7FFF /* no frequency error known */

/* A complete frame. */
struct radio_frame {
    const uint8_t *mac; /* without the radio's length and checksum */
    unsigned       len;
    bool           crc_ok;
    int            rssi_x2;           /* half dB */
    bool           sync_rssi_differs; /* a reading during the frame was another: sync_rssi_x2 */
    int            sync_rssi_x2;
    unsigned       lqi;     /* the CC110L's reserved status bits, only for the log */
    int            fe;      /* frequency error in units of src/freqoff.h, or RADIO_FE_NONE */
    uint32_t       end_us;  /* its end, on timebase_us() */
    bool           own_end; /* end_us is certainly this frame's, not a later one's */
    bool           acked;   /* our Enhanced ACK to it went out */
};
void radio_frame(const struct radio_frame *f);

/* The first MAC_HDR_LEN bytes of a frame are in: prepares its Enhanced ACK in
 * the driver if it gets one. arriving: the chip did not have the whole frame
 * yet; mark: radio_rx_mark() from before that was read. */
void radio_ack_consider(const uint8_t *hdr, uint32_t mark, bool arriving);

/* At the end of rx_service(): a wake-up train that is over gets its log line. */
void wake_service(void);

/* Sleep until an interrupt of the chip or the next tick, while a frame of ours
 * goes out (src/radio_csl.c). */
void tx_wait_tick(void);

#endif
