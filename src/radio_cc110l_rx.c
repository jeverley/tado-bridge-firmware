/* The CC110L's part of the radio task, receive (src/radio_chip.h): the GDO
 * interrupts (the Enhanced ACK leaves from the GDO2 interrupt), the RX FIFO
 * pump, which gives complete frames to src/radio_rx.c, and the in-packet
 * FREQEST sample. How it works and its deadlines: the top of src/radio.c. */
#include "radio_internal.h"

#include "radio_cc110l.h"

#include "cc110l.h"
#include "timebase.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>
#include <stdint.h>

#include "radio_pins.h"

/* RSSI_dBm = RSSI_dec(signed) / 2 - RSSI_offset, offset 74 dB at 868 MHz
 * (cc110l.txt:2130-2144). Kept in half dB. */
#define RSSI_OFFSET_DB 74

int rssi_x2(uint8_t raw) {
    return (int)(int8_t)raw - 2 * RSSI_OFFSET_DB;
}

/* --- Interrupts -------------------------------------------------------------- */
/* Notification bits: src/radio_internal.h. */

static void notify_from_isr(uint32_t bits) {
    BaseType_t woken = pdFALSE;
    if (radio_self) {
        xTaskNotifyFromISR(radio_self, bits, eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

/* Interrupt storm guard. If the radio browns out or resets, IOCFG0 returns to
 * its reset value 0x3F, CLK_XOSC/192 = 135 kHz on GDO0 (cc110l.txt:2894-2896,
 * 3522-3528), and its interrupt would fire every 3.7 us (both edges) and starve every
 * lower task. Real edges are far rarer: GDO0 rises and falls once per packet,
 * and the shortest packet (4 preamble + 2 sync + length + 1 + 2 CRC bytes at
 * 160 us per byte) takes 1.6 ms; GDO2 rises at most once per packet. So
 * more than STORM_MAX_EDGES edges of either pin within STORM_WINDOW_US means
 * the pins are not doing what the table says: both interrupts go off at once
 * and the radio task re-initialises, which enables them again only after the
 * table is loaded and verified. Both ISRs run at the same priority, so they never
 * preempt each other and share the counter safely. STORM_WINDOW_US and
 * STORM_MAX_EDGES: src/radio_chip.h. */
static uint32_t storm_win_start, storm_edges;
volatile bool   gdo_irq_on;

static void gdo_edge_from_isr(uint32_t note) {
    uint32_t now = timebase_us();
    if ((uint32_t)(now - storm_win_start) >= STORM_WINDOW_US) {
        storm_win_start = now;
        storm_edges     = 0;
    }
    if (++storm_edges > STORM_MAX_EDGES) {
        radio_gdo_irqs_off();
        gdo_irq_on = false;
        note |= NOTE_STORM;
    }
    notify_from_isr(note);
}

/* Every GDO0 edge, both directions. sample_in_packet() compares it before and
 * after its reads: unchanged means no packet started or ended in between. */
volatile uint32_t gdo0_edges;

/* The pin level after the edge tells the direction: high = sync word, low =
 * end of packet, discard or overflow. GDO0 stays high from sync to end of
 * packet, (len + 3) bytes at 160 us: at least 640 us for len = 1. A packet
 * dropped by the length filter (cc110l.txt:2917) de-asserts once its length
 * byte is in, about 160 us after sync. Either way far longer than the
 * interrupt latency of a few microseconds; a low level is not held long
 * enough to be misread either, since the next sync needs a preamble first. */
/* Time of the last falling GDO0 edge: the end of the last packet. */
static volatile uint32_t gdo0_fall_us;
/* Enhanced ACKs sent by the interrupt below, and attempts that failed after
 * the chip had been made IDLE. */
static volatile uint32_t acks_fired;
volatile uint32_t        acks_failed;
volatile uint32_t        acks_cca_busy, acks_cca_late; /* PSA builds (#83) */

void RADIO_GDO0_ISR(void) {
    radio_gdo0_irq_clear();
    gdo0_edges++;
    if (radio_gdo0_is_high()) {
        /* A new packet: an ACK still prepared answers an earlier one, which
         * ended without a good CRC. It must not go out after this one. */
        cc110l_ack_cancel();
        gdo_edge_from_isr(NOTE_SYNC);
    } else {
        /* Late by the GDO2 interrupt's run if GDO2 rose first (src/cc110l.c
         * "Listen before the Enhanced ACK": up to about 0.56 ms in a PSA
         * build, for a frame we ACK). */
        gdo0_fall_us = timebase_us();
        gdo_edge_from_isr(NOTE_GDO0);
    }
}

/* A packet has arrived with a good CRC. If the task prepared the Enhanced
 * ACK for it, send it now: this is the ACK path, so no logging and nothing
 * that can block here. */
void RADIO_GDO2_ISR(void) {
    radio_gdo2_irq_clear();
    uint32_t note = NOTE_CRCOK;
    switch (cc110l_ack_fire_from_isr()) {
        case CC_ACK_SENT:
            acks_fired++;
            break;
        case CC_ACK_FAILED:
            acks_failed++;
            note |= NOTE_ACK_CHECK;
            break;
        case CC_ACK_REARM:
            acks_failed++;
            note |= NOTE_ACK_REARM;
            break;
        case CC_ACK_NONE:
            break;
#if RADIO_PSA
        case CC_ACK_BUSY: /* the listen before it: nothing strobed, still receiving */
            acks_cca_busy++;
            break;
        case CC_ACK_LATE:
            acks_cca_busy++;
            acks_cca_late++;
            break;
#endif
    }
    gdo_edge_from_isr(note);
}

void gdo_irq_enable(bool on) {
    /* The storm guard in the interrupt switches them too: hold it off. */
    radio_critical_enter();
    if (on) {
        radio_gdo_irqs_forget();
        storm_edges = 0;
        gdo_irq_on  = true;
        radio_gdo_irqs_on();
    } else {
        /* After SRES GDO0 outputs a 135 kHz clock (cc110l.txt:2894-2896,
         * freedo .ino:143-146): keep the interrupt off until configured. */
        radio_gdo_irqs_off();
        gdo_irq_on = false;
    }
    radio_critical_exit();
}

void gdo_irq_setup(void) {
    radio_gdo_irqs_setup();
}

/* --- Receive ----------------------------------------------------------------- */
#define RX_STALE_US 60000u /* longest frame 131 B x 160 us = 21 ms; freedo uses 60 ms */

struct radio_rx radio_rx; /* struct radio_rx: src/radio_cc110l.h */

bool packet_arriving(void) {
    return radio_rx.assembling || radio_rx.in_packet || radio_gdo0_is_high();
}

bool radio_rx_open(void) {
    return radio_rx.assembling || radio_rx.in_packet;
}

bool radio_on_air(void) {
    return radio_gdo0_is_high();
}

uint32_t radio_rx_mark(void) {
    return gdo0_edges;
}

bool radio_rx_same(uint32_t mark) {
    return gdo0_edges == mark && radio_gdo0_is_high();
}

/* FREQEST and RSSI sampled while a packet is on the air (#11).
 *
 * Why: the P2 bench run read FREQEST after the last byte was in the FIFO and
 * got 0 or -1 on 452 of 453 frames from senders the SDR saw 5.1 kHz (about 3
 * units) apart. On the bench (2026-11-12, 300 s, 1706 frames [V]) the
 * in-packet sample differed by sender while a read after the packet, on the
 * same frames, still gave only 0 or -1. By then the packet has ended and,
 * with MCSM1.RXOFF_MODE = 11, the chip has gone through RX_END and RX_RST
 * back to RX (MARCSTATE 14, 15, 13: cc110l.txt:4481-4482). That restart
 * re-arms the demodulator: RSSI is frozen at sync "until the next time the
 * chip enters the RX state" (cc110l.txt:2113-2115) and needs its response
 * time again after a packet "even if the radio has never exited RX mode"
 * (cc110l.txt:2485-2489). The datasheet says nothing about when FREQEST is
 * held (cc110l.txt:1695-1698, 4429-4434); that the frequency offset loop
 * restarts there too is our inference [I] from the bench numbers.
 *
 * So the task samples on the GDO0 rising edge (sync word found, IOCFG0 0x06,
 * cc110l.txt:2916): the offset loop has run over the preamble with
 * FOC_PRE_K and keeps tracking at FOC_POST_K after sync (cc110l.txt:1687-
 * 1689; FOCCFG = 0x16: 3K before sync, K/2 after, limit BW/4 = +-33.9 kHz,
 * cc110l.txt:4013-4050). The sample counts only if GDO0 was high before and
 * after the reads and no GDO0 edge came in between, so it was taken inside
 * one packet. rx_pump() runs first in the same pass, so every packet that
 * ended earlier is already out of the FIFO and the sample belongs to the next
 * frame that completes. A flush drops it; the next sync replaces it.
 *
 * A packet the chip drops itself (length filter, cc110l.txt:2917) leaves its
 * sample behind, and if the task only runs after the next packet has ended,
 * the pump would complete that next frame before its own sync is handled. So
 * the sample keeps the GDO0 edge count it was taken at, and frame_done() uses
 * it only if at most 2 edges have come since: this packet's end, and at most
 * the next packet's sync. A frame completes once its status bytes are in the
 * FIFO, at its own end edge, so a sample from an earlier packet is at least 3
 * edges old (that packet's end, this packet's sync and end). This assumes
 * GDO0 falls no later than the chip writes the last status byte [I]; if it
 * fell a few cycles after, a pump pass landing exactly in that gap would see
 * only 2. A backlog of a whole further packet also gives 3 or more and drops
 * a good sample: conservative, counted as "stale".
 *
 * RSSI is read too: frozen at sync, it should equal the RSSI status byte the
 * chip appends to this packet (cc110l.txt:1744-1750). The datasheet does not
 * say the two are the same value [I], so a mismatch is only counted and
 * logged, not used to reject the sample. */
#define FE_SAMPLE_MAX_EDGES 2u

struct fe_sample fe_sample; /* struct fe_sample: src/radio_cc110l.h */

/* Status registers the radio updates by itself can read corrupt once in a
 * while (cc110l.txt:1436-1441): stable reads. At most 2 x 5 short SPI
 * transfers at the start of the packet; the pump already reads the FIFO
 * during packets, and the datasheet warns only against high-rate polling
 * (cc110l.txt:1993-1994). */
static void sample_in_packet(void) {
    fe_sample.valid = false;
    if (!gdo_irq_on) {
        return; /* no edge accounting without the interrupt */
    }
    uint32_t edges = gdo0_edges;
    if (!radio_gdo0_is_high()) {
        return; /* packet already over: the pump will report it without a sample */
    }
    uint8_t fe, rssi;
    if (!cc110l_read_status_stable(CC_FREQEST, &fe) || !cc110l_read_status_stable(CC_RSSI, &rssi)) {
        COUNT(spi_err);
        return;
    }
    if (!radio_gdo0_is_high() || gdo0_edges != edges) {
        return;
    }
    fe_sample.fe    = fe;
    fe_sample.rssi  = rssi;
    fe_sample.edges = edges;
    fe_sample.valid = true;
}

void radio_rx_storm(void) {
    fe_sample.valid = false;
}

/* SIDLE, then SFRX once IDLE is reached (SFRX only in IDLE or overflow,
 * cc110l.txt:3252-3253, 1501; SIDLE drops strobes sent before IDLE,
 * cc110l.txt:1449-1451), then SRX. RX to IDLE takes ~0.1 us, IDLE to RX
 * without calibration 75 us (cc110l.txt:2538-2549). */
bool rx_flush_and_arm(void) {
    cc110l_ack_cancel();
    radio_rx.assembling = false;
    radio_rx.in_packet  = false;
    fe_sample.valid     = false;
    bool ok             = cc110l_strobe(CC_SIDLE, NULL) && wait_marcstate(CC_MARC_IDLE, 1000)
              && cc110l_strobe(CC_SFRX, NULL) && cc110l_strobe(CC_SRX, NULL);
    if (!ok) {
        COUNT(spi_err);
    }
    return ok;
}

/* A complete frame is in radio_rx.buf: what the chip knows of it, then to
 * radio_frame(). By now the GDO2 interrupt has sent the Enhanced ACK if one
 * was prepared. */
static void frame_done(void) {
    static uint32_t acks_seen;
    /* The frame's end edge, taken together with the edge count (#19). */
    radio_critical_enter();
    uint32_t fall_us = gdo0_fall_us;
    bool     own_end = (uint32_t)(gdo0_edges - radio_rx.edges_at_len) == 1u;
    radio_critical_exit();
    unsigned len      = radio_rx.buf[0];
    uint8_t  rssi_raw = radio_rx.buf[1 + len];
    /* Bit 7 CRC_OK, bits 6:0 reserved (cc110l.txt:1747-1757). */
    uint8_t            st2 = radio_rx.buf[2 + len];
    struct radio_frame f   = {
          .mac     = &radio_rx.buf[1],
          .len     = len,
          .crc_ok  = (st2 & 0x80) != 0,
          .rssi_x2 = rssi_x2(rssi_raw),
          .lqi     = st2 & 0x7F,
          .fe      = RADIO_FE_NONE,
          .end_us  = fall_us,
          .own_end = own_end,
    };

    /* An ACK prepared for this frame and not sent (bad CRC, or prepared too
     * late) must not answer a later frame. */
    cc110l_ack_cancel();
    uint32_t fired     = acks_fired;
    f.acked            = fired != acks_seen;
    acks_seen          = fired;
    radio_rx.in_packet = false;

    if (fe_sample.valid && (uint32_t)(gdo0_edges - fe_sample.edges) > FE_SAMPLE_MAX_EDGES) {
        fe_sample.valid = false; /* from an earlier packet, see fe_sample */
        COUNT(fe_stale);
    }
    if (fe_sample.valid) {
        f.fe                = (int8_t)fe_sample.fe;
        f.sync_rssi_x2      = rssi_x2(fe_sample.rssi);
        f.sync_rssi_differs = fe_sample.rssi != rssi_raw;
        COUNT(fe_pkt);
        if (f.sync_rssi_differs) {
            COUNT(fe_rssi_diff);
        }
    } else {
        COUNT(fe_none);
    }
    fe_sample.valid = false;

    radio_frame(&f);
}

/* Drain the RX FIFO (radio-runtime.md "Receive", freedo .ino:772-816). Never
 * empties the FIFO while a packet is still arriving: a read of the last byte
 * as a new one is written duplicates it (cc110l.txt:2593-2597), so one byte
 * stays until the rest of the packet is in. */
static void rx_pump(void) {
    if (radio_rx.assembling && (uint32_t)(timebase_us() - radio_rx.start_us) > RX_STALE_US) {
        COUNT(stale);
        rx_flush_and_arm();
        return;
    }
    if (radio_rx.in_packet && (uint32_t)(timebase_us() - radio_rx.sync_us) > RX_STALE_US) {
        radio_rx.in_packet =
            false; /* a sync edge without a frame (length-filtered, or our own TX) */
    }
    for (int guard = 0; guard < 16; guard++) {
        uint32_t edges = gdo0_edges; /* before RXBYTES: see radio_ack_consider() */
        uint8_t  rb;
        if (!cc110l_read_status_stable(CC_RXBYTES, &rb)) {
            COUNT(spi_err);
            return;
        }
        /* More than 64 is a full FIFO too: after a frame of 66 or 67 bytes the chip hangs in RX
         * with 65, without the flag and with GDO0 high, until it is flushed (TI's errata swrz037,
         * 4.1; docs/radio-runtime.md "Errata"). */
        unsigned n = rb & CC_RXBYTES_NUM;
        if ((rb & CC_RXBYTES_OVERFLOW) || n > CC_FIFO_SIZE) {
            COUNT(overflow);
            rx_flush_and_arm();
            return;
        }
        if (!radio_rx.assembling) {
            if (n < 2) {
                return;
            }
            if (!cc110l_read_rxfifo(radio_rx.buf, 1)) {
                COUNT(spi_err);
                return;
            }
            unsigned len = radio_rx.buf[0];
            if (len == 0 || len > PKTLEN_MAX) {
                COUNT(bad_len);
                rx_flush_and_arm();
                return;
            }
            radio_rx.got            = 1;
            radio_rx.total          = 1 + len + 2;
            radio_rx.assembling     = true;
            radio_rx.ack_considered = false;
            radio_rx.edges_at_len   = edges;
            radio_rx.start_us       = timebase_us();
            continue;
        }
        unsigned remaining = radio_rx.total - radio_rx.got;
        unsigned to_read   = 0;
        if (n >= remaining) {
            to_read = remaining;
        } else if (n > 1) {
            to_read = n - 1;
        }
        if (to_read == 0) {
            return;
        }
        if (!cc110l_read_rxfifo(radio_rx.buf + radio_rx.got, to_read)) {
            COUNT(spi_err);
            return;
        }
        radio_rx.got += to_read;
        if (!radio_rx.ack_considered && radio_rx.got >= 1u + MAC_HDR_LEN) {
            /* The header is in. n < remaining: when RXBYTES was read just
             * now, the chip had not received the whole frame yet, so the
             * packet on the air is this one. */
            radio_rx.ack_considered = true;
            radio_ack_consider(radio_rx.buf + 1, edges, n < remaining);
        }
        if (radio_rx.got >= radio_rx.total) {
            radio_rx.assembling = false;
            frame_done(); /* FREQEST comes from the in-packet sample (#11) */
        }
    }
}

/* --- The receiver's share of a task loop pass -------------------------------
 * Run by the task loop, and from inside flash work (#22, src/radio_flash.c). bits: the
 * notifications just taken. */
void rx_service(uint32_t bits) {
    /* The ACK interrupt failed after it had made the chip IDLE: back to
     * RX now, not at the next health check. CHECK: the interrupt strobed
     * SRX and kept the RX FIFO, so the frame can still be read if the
     * chip is receiving; otherwise, and on REARM, abort (SIDLE, SFTX)
     * and flush and re-arm (SIDLE, SFRX, SRX), which drops the frame;
     * its device sends it again. */
    if (bits & (NOTE_ACK_CHECK | NOTE_ACK_REARM)) {
        if ((bits & NOTE_ACK_REARM) || !wait_marcstate(CC_MARC_RX, 1000)) {
            COUNT(ack_rearm);
            cc110l_tx_abort();
            if (!rx_flush_and_arm() || !wait_marcstate(CC_MARC_RX, 2000)) {
                radio_reinit();
            }
        }
    }

    if (bits & NOTE_SYNC) {
        radio_rx.in_packet = true;
        radio_rx.sync_us   = timebase_us();
    }
    rx_pump();
    if (bits & NOTE_SYNC) {
        sample_in_packet(); /* after the pump: see fe_sample */
    }
    wake_service();
}
