/* Shared by the CC110L's parts of the radio task only (src/radio_bringup.c,
 * src/radio_cc110l_rx.c, src/radio_cc110l_tx.c), the IB01's flash work and the
 * listener. The other files use src/radio_chip.h. */
#ifndef RADIO_CC110L_H
#define RADIO_CC110L_H

#include <stdbool.h>
#include <stdint.h>

/* An RSSI register or status byte in half dB. */
int rssi_x2(uint8_t raw);

/* Every GDO0 edge, both directions, counted by the interrupt. */
extern volatile uint32_t gdo0_edges;

void gdo_irq_enable(bool on);

#define PKTLEN_MAX 0x80u /* variable length: max length byte (cc110l.txt:3607-3612) */
#define RX_BUF_MAX (1u + PKTLEN_MAX + 2u) /* length byte, payload, RSSI, CRC_OK */

/* The frame being read out of the RX FIFO. */
struct radio_rx {
    uint8_t  buf[RX_BUF_MAX];
    unsigned got, total;
    bool     assembling;
    uint32_t start_us;
    /* A sync edge was seen and its frame is not complete yet: pump every
     * tick (see the top of src/radio.c). Given up after RX_STALE_US. */
    bool     in_packet;
    uint32_t sync_us;
    bool     ack_considered; /* radio_ack_consider() has run for this frame */
    /* gdo0_edges before the RXBYTES read that brought this frame's length
     * byte: at frame_done() exactly one more edge (the frame's end) means
     * gdo0_fall_us is this frame's end (#19, beacon_answer()). */
    uint32_t edges_at_len;
};
extern struct radio_rx radio_rx;

/* FREQEST and RSSI sampled while a packet is on the air (#11; why and how:
 * above sample_in_packet()). */
struct fe_sample {
    bool     valid;
    uint8_t  fe, rssi;
    uint32_t edges; /* gdo0_edges when sampled (after this packet's sync) */
};
extern struct fe_sample fe_sample;

/* Wait for MARCSTATE want; false on a timeout, or at once on a TX state. */
bool wait_marcstate(uint8_t want, uint32_t timeout_us);

#endif
