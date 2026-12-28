/* The CC110L's part of the radio task, sending (src/radio_chip.h): waiting
 * for a frame of ours to leave the chip, and the channel's RSSI. */
#include "radio_internal.h"

#include "radio_cc110l.h"

#include "cc110l.h"
#include "timebase.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "radio_pins.h"

bool radio_rssi_x2(int *x2) {
    uint8_t raw = 0;
    bool    ok  = cc110l_read_status_stable(CC_RSSI, &raw);
    *x2         = rssi_x2(raw);
    return ok;
}

#define TX_TIMEOUT_US 100000u /* freedo TX_TMO_MS; the longest frame is 22 ms on the air */

/* A transmission failed part way: stop it, empty both FIFOs, receive again. */
static bool tx_failed(void) {
    COUNT(tx_fail);
    cc110l_tx_abort();
    rx_flush_and_arm();
    return false;
}

bool radio_tx_finish(bool started) {
    /* cc110l_tx_start() emptied the RX FIFO. */
    radio_rx.assembling = false;
    radio_rx.in_packet  = false;
    fe_sample.valid     = false;
    if (!started) {
        return tx_failed();
    }
    /* Feed a frame longer than the FIFO, then wait for the packet to leave
     * the chip: out of TX and TX_END with an empty TX FIFO. MCSM1 returns
     * the chip to RX, so it never shows IDLE (freedo .ino:608-625). */
    uint32_t t0 = timebase_us();
    for (;;) {
        size_t left = 0;
        if (!cc110l_tx_feed(&left)) {
            return tx_failed();
        }
        if (left == 0) {
            uint8_t m = 0, tb = 0xFF;
            if (cc110l_read_status_stable(CC_MARCSTATE, &m)
                && cc110l_read_status_stable(CC_TXBYTES, &tb)) {
                m &= 0x1F;
                if (m == CC_MARC_TXFIFO_UNF || m == CC_MARC_IDLE) {
                    return tx_failed(); /* IDLE: the chip lost its configuration */
                }
                if (m != CC_MARC_TX && m != CC_MARC_TX_END && (tb & 0x7Fu) == 0) {
                    break;
                }
            }
        }
        if ((uint32_t)(timebase_us() - t0) > TX_TIMEOUT_US) {
            return tx_failed();
        }
        tx_wait_tick();
    }
    /* The frame is out and the chip is on its way back to RX. Without this
     * the next frame of a train would wait out the margin of this one, and
     * its rendezvous count would be 2 ms old when it goes out. */
    cc110l_tx_done();
    if (radio_gdo0_is_high()) {
        /* A sync word already: its edge went to tx_wait_tick(), which
         * drops the edges of our own frame. Pump every tick as for any
         * other packet. */
        radio_rx.in_packet = true;
        radio_rx.sync_us   = timebase_us();
    }
    return true;
}
