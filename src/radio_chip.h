/* Between the radio task and the radio chip it runs on. The task's shared
 * files (src/radio.c, src/radio_rx.c, src/radio_csl.c, src/radio_pair.c) know
 * frames, times and signal strengths, but no register, buffer or pin of a chip
 * (tests/host/check_layers.sh). Each chip has its own part, and a build takes
 * one. The CC110L's, which is also the CC1101's: src/radio_bringup.c,
 * src/radio_cc110l_rx.c and src/radio_cc110l_tx.c over the driver
 * src/cc110l.c, with src/radio_cc110l.h between them.
 *
 * Not here yet: the transmit functions with their guard, which the shared
 * files still call by the driver's own names (cc110l_tx_start() and the like,
 * src/cc110l.h; docs/sx1262.md "The shared code").
 *
 * Everything here is called in the radio task; the interrupts write the
 * variables marked volatile. Included through
 * src/radio_internal.h. */
#ifndef RADIO_CHIP_H
#define RADIO_CHIP_H

#include <stdbool.h>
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

/* Reset, load and verify the configuration, calibrate, receive. */
bool radio_configure(void);
/* The same at run time: first checks that the chip does not transmit and stops it. */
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

/* --- Send --------------------------------------------------------------------------- */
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
