/* Radio task, receive, the part that is the same for every radio chip:
 * whether a frame gets an Enhanced ACK (radio_ack_consider()), complete
 * frames (radio_frame(), which hands a Beacon Request of the pairing target
 * to the beacon answer) and the wake-up train summary. The chip's part calls
 * the first two (src/radio_chip.h; the CC110L's is src/radio_cc110l_rx.c).
 * How it works and its deadlines: the top of src/radio.c. Part of the radio
 * task; the state it shares, src/radio_internal.h. */
#include "radio.h"

#include "radio_internal.h"

#include "cc110l.h"
#include "csl.h"
#include "freqoff.h"
#include "link.h"
#include "log.h"
#include "mac.h"
#include "timebase.h"
#include "zone.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "radio_pins.h"

/* FREQEST resolution fXOSC / 2^14 = 1586.9 Hz = 203125 / 128 Hz
 * (cc110l.txt:4429-4434). */
#define FREQEST_HZ(fe) ((int32_t)(int8_t)(fe) * 203125 / 128)

/* A recent 32-bit timestamp on that clock. */
static uint64_t stamp64(uint32_t stamp) {
    uint64_t n = now64();
    return n - (uint32_t)((uint32_t)n - stamp);
}

/* --- Formatting helpers ------------------------------------------------------- */
const char *half_db(char *b, size_t sz, int x2) {
    unsigned a = (unsigned)(x2 < 0 ? -x2 : x2);
    snprintf(b, sz, "%s%u.%u", x2 < 0 ? "-" : "", a / 2, (a & 1) ? 5u : 0u);
    return b;
}

/* --- Wake-up train summary ----------------------------------------------------
 * Wake-up frames (802.15.4 multipurpose, frame type 5 in FCF bits 2:0,
 * docs/radio.md "Frames") come in trains of up to 254 frames 4 ms apart
 * (docs/radio.md "Coordinator behaviour"). One log line per train instead of
 * one per frame keeps the RTT log readable. */
#define WAKE_GAP_US 30000u

static struct {
    bool     active;
    uint8_t  seq;
    uint16_t n, n_ok, n_fe;
    int      rssi_min, rssi_max; /* half dB */
    int32_t  fe_sum;
    int      fe_min, fe_max;
    uint32_t last_us;
} wake;

/* Mean of sum / n in tenths, rounded half away from zero. */
static int32_t mean_x10(int32_t sum, unsigned n) {
    return (sum * 20 + (sum < 0 ? -(int32_t)n : (int32_t)n)) / (2 * (int32_t)n);
}

const char *tenths(char *b, size_t sz, int32_t x10) {
    unsigned a = (unsigned)(x10 < 0 ? -x10 : x10);
    snprintf(b, sz, "%s%u.%u", x10 < 0 ? "-" : "", a / 10, a % 10);
    return b;
}

void wake_flush(void) {
    if (!wake.active) {
        return;
    }
    char a[12], b[12], c[12];
    if (wake.n_fe) {
        int32_t fe_x10 = mean_x10(wake.fe_sum, wake.n_fe); /* |x10| <= 1280: no overflow below */
        LOG("rx: wake train seq %02x: %u frames (%u crc ok), rssi %s..%s dBm, freqest %u in pkt "
            "avg %s "
            "(%ld Hz) %d..%d",
            wake.seq,
            wake.n,
            wake.n_ok,
            half_db(a, sizeof a, wake.rssi_min),
            half_db(b, sizeof b, wake.rssi_max),
            wake.n_fe,
            tenths(c, sizeof c, fe_x10),
            (long)(fe_x10 * 203125 / 1280),
            wake.fe_min,
            wake.fe_max);
    } else {
        LOG("rx: wake train seq %02x: %u frames (%u crc ok), rssi %s..%s dBm, freqest none in pkt",
            wake.seq,
            wake.n,
            wake.n_ok,
            half_db(a, sizeof a, wake.rssi_min),
            half_db(b, sizeof b, wake.rssi_max));
    }
    wake.active = false;
}

static void wake_add(uint8_t seq, bool crc_ok, int rssi, int fe) {
    if (wake.active && seq != wake.seq) {
        wake_flush();
    }
    if (!wake.active) {
        wake.active   = true;
        wake.seq      = seq;
        wake.n        = 0;
        wake.n_ok     = 0;
        wake.n_fe     = 0;
        wake.rssi_min = rssi;
        wake.rssi_max = rssi;
        wake.fe_sum   = 0;
        wake.fe_min   = INT8_MAX;
        wake.fe_max   = INT8_MIN;
    }
    wake.n++;
    wake.n_ok += crc_ok;
    wake.rssi_min = rssi < wake.rssi_min ? rssi : wake.rssi_min;
    wake.rssi_max = rssi > wake.rssi_max ? rssi : wake.rssi_max;
    if (fe != RADIO_FE_NONE) {
        wake.n_fe++;
        wake.fe_sum += fe;
        wake.fe_min = fe < wake.fe_min ? fe : wake.fe_min;
        wake.fe_max = fe > wake.fe_max ? fe : wake.fe_max;
    }
    wake.last_us = timebase_us();
}

/* --- Enhanced ACK, task side ---------------------------------------------------
 * Runs as soon as the first 16 bytes of a frame are out of the FIFO, while
 * the rest still arrives. No logging here (ACK path). The ACK is prepared
 * only if all of this holds:
 *   - the link has its identity and key, and the transmitter is enabled;
 *   - the frame is a unicast Data frame addressed to our EUI-64
 *     (mac_ack_for_data; the driver's transmit gate checks it again);
 *   - the coordinator is not waiting for a device's ACK or sending a train
 *     (ours would cover it, freedo README.md:110-117);
 *   - the uplink queue has room: an uplink that cannot be stored gets no
 *     ACK, so the device sends it again (freedo .ino:1235-1248);
 *   - the chip's frequency registers still read back as written;
 *   - the GDO interrupts are on (the storm guard has not tripped);
 *   - this frame is still the packet on the air, so the next CRC-OK edge is
 *     this frame's and no other's.
 * The last point is what keeps an ACK from answering a frame that is not
 * addressed to us, so it does not rest on how fast this task runs:
 *   - arriving: the RXBYTES read that brought the header in showed the frame
 *     not complete in the chip, so at that moment it was on the air;
 *   - mark: the GDO0 edge count taken before that read. With the GDO
 *     interrupts masked, the ACK is handed to the driver only if no edge
 *     has come since and GDO0 is still high. Then the frame has not ended,
 *     and the only edges that can follow are its own end, with the CRC-OK
 *     edge that sends the ACK, or without one; in that case the next sync
 *     edge (RADIO_GDO0_ISR) or the frame's own end drops the ACK.
 * A frame that ends inside the critical section (about 10 us [I]) is
 * answered that much later. One that ended before it gets no ACK; the
 * device sends it again.
 * The CSL phase is 0, freedo's default: "safe while our receiver listens
 * continuously" (freedo internal/daemon/daemon.go:4258). */
#define ACK_CSL_PHASE 0u

#if RADIO_PSA
/* The ACK prepared for the frame being read continues a dialogue (src/psa.h
 * PSA_TON_DLG_US): radio_frame() counts it as sent inside a dialogue if the
 * interrupt sent it. Radio task only. */
static bool ack_dialogue;
#endif

void radio_ack_consider(const uint8_t *hdr, uint32_t mark, bool arriving) {
    uint8_t        ack[MAC_ACK_LEN];
    const uint8_t *own = link_own();
#if RADIO_PSA
    ack_dialogue = false;
#endif
    if (!RADIO_TX_ALLOWED || !arriving || !gdo_irq_on || !cc110l_cal_ok() || !own || !link_ready()
        || !csl_may_ack() || !link_uplink_room() || !mac_ack_for_data(ack, hdr, own, ACK_CSL_PHASE)
        || !cc110l_tx_verify_channel()) {
        return;
    }
#if !RADIO_PSA
    /* G4 data (src/psa.h): an ACK less than PSA_TOFF_US after our last
     * transmission, which a PSA build would refuse. Counted here, outside
     * the critical section below, so that the ACK's path is unchanged. */
    if (cc110l_toff_left_us() > 0u) {
        COUNT(ack_toff);
    }
#endif
    radio_critical_enter();
    bool                  same = radio_rx_same(mark);
    enum cc110l_tx_result r    = same ? cc110l_ack_prepare(ack, hdr) : CC_TX_REFUSED;
    radio_critical_exit();
    if (r == CC_TX_OK) {
        COUNT(ack_prepared);
    } else if (!same) {
        COUNT(ack_late);
    } else if (r == CC_TX_DUTY) {
        COUNT(ack_duty); /* no ACK: the device sends the frame again */
    } else if (r == CC_TX_TOFF) {
        COUNT(ack_toff); /* PSA: within Toff of our last transmission (G4) */
    }
#if RADIO_PSA
    /* Why Toff let it go or not (src/cc110l.h cc110l_ack_toff()), after the
     * critical section: the ACK's own path is not lengthened. */
    enum cc110l_ack_toff why = same ? cc110l_ack_toff() : CC_ACK_TOFF_NONE;
    ack_dialogue             = r == CC_TX_OK && why == CC_ACK_TOFF_DIALOGUE;
    if (r == CC_TX_TOFF && why == CC_ACK_TOFF_LONG) {
        COUNT(ack_dlg_long);
    } else if (r == CC_TX_TOFF && why == CC_ACK_TOFF_OTHER) {
        COUNT(ack_toff_other);
    }
#endif
}

static const char *const link_rx_name[LINK_RX_COUNT] = {
    [LINK_RX_BAD_CRC]       = "bad crc",
    [LINK_RX_ACK_TAKEN]     = "ack for our frame",
    [LINK_RX_ACK_OTHER]     = "ack, not ours",
    [LINK_RX_FORWARDED]     = "to server",
    [LINK_RX_HELD]          = "fragment held",
    [LINK_RX_DUPLICATE]     = "duplicate",
    [LINK_RX_NOT_RELAYED]   = "not relayed",
    [LINK_RX_DROPPED]       = "DROPPED, queue full",
    [LINK_RX_NOT_FOR_US]    = "not for us",
    [LINK_RX_NO_KEY]        = "no key",
    [LINK_RX_MIC_FAIL]      = "mic fail",
    [LINK_RX_BROADCAST]     = "broadcast",
    [LINK_RX_BEACON_REQ]    = "beacon request",
    [LINK_RX_BEACON_ANSWER] = "beacon request of the pairing target",
    [LINK_RX_PAIRING]       = "pairing target, pairing key",
    [LINK_RX_PAIRED]        = "PAIRED: the target took the network key",
    [LINK_RX_EXTUI]         = "answer to our z/extui request (not relayed)",
    [LINK_RX_OTHER]         = "other",
};
_Static_assert(LINK_RX_OTHER + 1 == LINK_RX_COUNT, "a name for every link_rx");

/* FREQEST of our own network's frames and the drift warning (#11,
 * src/freqoff.h): fed by radio_frame() after the frame is handled, reported
 * by log_minute(). Radio task only. */
struct freqoff radio_fo;

/* A complete frame, from the chip's part (src/radio_chip.h). By now the
 * Enhanced ACK has gone out if one was prepared, so this may take its time
 * and log. */
void radio_frame(const struct radio_frame *f) {
    const uint8_t *mac = f->mac;
    const unsigned len = f->len;

    COUNT(frames);
    if (f->crc_ok) {
        /* The cloud LED shows the server connection since P4 (src/server/session.c). */
        COUNT(crc_ok);
    } else {
        COUNT(crc_bad);
    }
    if (f->acked) {
        COUNT(ack_sent);
    }
#if RADIO_PSA
    if (f->acked && ack_dialogue) {
        COUNT(ack_dlg);
    }
    ack_dialogue = false;
#endif

    /* If the task is behind and a later packet has ended since, the stamp is
     * too late; the coordinator bounds what it accepts (csl_anchor_store). */
    enum link_rx what =
        link_on_frame(mac, len, f->crc_ok, stamp64(f->end_us), (uint32_t)xTaskGetTickCount());
    if (what == LINK_RX_BEACON_ANSWER) {
        beacon_answer(f->end_us, f->own_end); /* before anything logs: it has a deadline */
    }
    /* After the ACK (sent before this runs) and the beacon (answered just
     * above): no deadline left for this frame (#11). */
    if (f->fe != RADIO_FE_NONE && f->crc_ok && link_rx_from_network(what)) {
        freqoff_add(&radio_fo, f->fe);
    }

    if ((mac[0] & 0x07) == 5 && len >= 2) { /* wake-up: 25 <seq> CD AB ... */
        COUNT(wake);
        /* A bad-CRC frame's seq byte may be corrupt: count it in the open train. */
        wake_add((f->crc_ok || !wake.active) ? mac[1] : wake.seq, f->crc_ok, f->rssi_x2, f->fe);
        return;
    }
    wake_flush();

    /* Header only: frame control and sequence number. No addresses or
     * payload (they identify the owner's devices). */
    char r[12], fe[24], rs[20] = "";
    if (f->fe != RADIO_FE_NONE) {
        snprintf(fe, sizeof fe, "%d (%ld Hz)", f->fe, (long)FREQEST_HZ(f->fe));
    } else {
        snprintf(fe, sizeof fe, "none");
    }
    if (f->sync_rssi_differs) {
        char x[12];
        snprintf(rs, sizeof rs, " (sync rssi %s)", half_db(x, sizeof x, f->sync_rssi_x2));
    }
    LOG("rx: t %lu len %u crc %s rssi %s dBm%s lqi(rsvd) %u freqest %s hdr %02x %02x %02x: %s%s",
        (unsigned long)xTaskGetTickCount(),
        len,
        f->crc_ok ? "ok" : "BAD",
        half_db(r, sizeof r, f->rssi_x2),
        rs,
        f->lqi,
        fe,
        mac[0],
        len > 1 ? mac[1] : 0,
        len > 2 ? mac[2] : 0,
        link_rx_name[what],
        f->acked ? ", acked" : "");
    /* A datagram not relayed (#65): what it was and whether it was answered.
     * No address, payload, token or key (src/zone.h). */
    const struct zone_note *zn = link_zone_note();
    if (zn) {
        static char zt[ZONE_TEXT_MAX]; /* radio task only; off its stack */
        zone_note_text(zn, zt, sizeof zt);
        LOG("rx: dgram not relayed: %s", zt);
    }
    radio_extui_log(); /* an answer to our z/extui request just taken (#65) */
}

/* From rx_service(): a train that has ended gets its line. */
void wake_service(void) {
    if (wake.active && (uint32_t)(timebase_us() - wake.last_us) > WAKE_GAP_US) {
        wake_flush();
    }
}
