/* What the bridge may send and when (src/txrules.h). Knows no radio chip. */
#include "txrules.h"

#include "airtime.h"

#include <string.h>

/* --- Who we are and the gate's verdict ---------------------------------------- */
static uint8_t  own_eui[MAC_EUI_LEN];
static bool     own_set;
static uint16_t net_pan = MAC_PAN_NONE; /* #43 */

static enum txgate_verdict last_verdict = TXGATE_NO_IDENTITY;

void txrules_set_identity(const uint8_t own[8]) {
    memcpy(own_eui, own, MAC_EUI_LEN);
    own_set = true;
}

void txrules_set_pan(uint16_t pan) {
    net_pan = pan;
}

enum txgate_verdict txrules_verdict(void) {
    return last_verdict;
}

void txrules_refuse(enum txgate_verdict v) {
    last_verdict = v;
}

/* The gate's verdict on a frame, for the carrier r (NULL: not certain). */
static bool judge(const struct txgate_radio *r,
                  const uint8_t             *frame,
                  size_t                     len,
                  const uint8_t             *answered,
                  unsigned                   flags) {
    last_verdict =
        r ? txgate_check_frame(r, own_set ? own_eui : NULL, net_pan, frame, len, answered, flags)
          : TXGATE_OFF_PLAN;
    return last_verdict == TXGATE_OK;
}

/* Airtime charged in the last hour. Radio task only: txrules_charge() and
 * txrules_ack() charge it, the interrupt only sends an ACK that was charged
 * when it was prepared. An ACK prepared and then not sent stays charged. */
static struct airtime air;

uint32_t txrules_airtime_used_us(void) {
    return airtime_used_us(&air, timebase_us());
}

/* --- On the air ----------------------------------------------------------------- */
struct txrules_ack tx_ack;
volatile bool      tx_active;
volatile uint32_t  tx_start_us, tx_len_us;

bool txrules_on_air(void) {
    bool may_clear = !tx_ack.prepared; /* read before tx_active, see above */
    if (!tx_active) {
        return false;
    }
    if ((uint32_t)(timebase_us() - tx_start_us) < tx_len_us) {
        return true;
    }
    if (may_clear) {
        tx_active = false;
    }
    return false;
}

/* --- Our transmissions and the gaps between them (src/psa.h, #80-#82) ------
 * The frame of ours on the air last is the one txrules_starts() stamped:
 * tx_start_us and tx_len_us, written by the task and by the interrupt (an
 * Enhanced ACK). It ends at most AIRTIME_FRAME_US(n)
 * after its stamp, which comes just before the start: the charge rounds the
 * byte time and the IDLE-to-TX ramp up (src/airtime.h). n follows from
 * tx_len_us, which holds it exactly (txrules_starts()).
 * sent_recent: such a frame exists and may have ended less than
 * PSA_TOFF_US ago. Set by the task when it starts a frame or prepares an
 * ACK (the only way the interrupt sends one), cleared by the task once
 * PSA_TOFF_US has passed (txrules_toff_left_us(), every loop pass), only
 * while no ACK is prepared, as for tx_active above.
 * task_start_us: the stamp of the last frame the task started, to tell an
 * ACK of the interrupt from it; trans_start_us: the stamp of the first
 * frame of the transmission that frame belongs to (PSA, Ton). */
static bool     sent_recent;
static uint32_t task_start_us, trans_start_us;
static uint32_t close_starts;

struct emission {
    uint32_t start_us, end_us;
};

/* The last frame on the air. Two reads of the stamp around the length's:
 * the interrupt writes the length first, then the stamp, and runs at most
 * once between two task instructions, so equal stamps mean a consistent
 * pair. */
static struct emission last_emission(void) {
    uint32_t s1, l;
    do {
        s1 = tx_start_us;
        l  = tx_len_us;
    } while (s1 != tx_start_us);
    uint32_t        base = PHY_IDLE_TO_TX_US + TX_MARGIN_US + PHY_FRAME_EXTRA_BYTES * PHY_BYTE_US;
    uint32_t        n    = l > base ? (l - base) / PHY_BYTE_US : 0u;
    struct emission e    = {.start_us = s1, .end_us = s1 + (uint32_t)AIRTIME_FRAME_US(n)};
    return e;
}

/* From the end of e to now, 0 while e may still be on the air (its end is
 * an upper bound, and the end the chip reports can come before it, by at most the
 * charge's rounding). Signed, so an end more than 35.8 minutes back would
 * read as ahead; sent_recent is cleared long before that (every loop pass
 * of the radio task, at most 100 ms apart), and an end that reads as more
 * than PSA_TOFF_US ahead, which no frame of ours can have, counts as long
 * past. */
static int32_t since_end(const struct emission *e, uint32_t now) {
    int32_t d = (int32_t)(now - e->end_us);
    return d < -(int32_t)PSA_TOFF_US ? INT32_MAX : d;
}

static uint32_t gap_since(const struct emission *e, uint32_t now) {
    int32_t d = since_end(e, now);
    return d < 0 ? 0u : (uint32_t)d;
}

uint32_t txrules_toff_left_us(void) {
    bool may_clear = !tx_ack.prepared; /* read first, see tx_active */
    if (!sent_recent) {
        return 0;
    }
    struct emission e   = last_emission();
    uint32_t        now = timebase_us();
    int32_t         d   = since_end(&e, now);
    if (d < 0) {
        return PSA_TOFF_US + (uint32_t)-d; /* its charged end is still ahead */
    }
    if ((uint32_t)d < PSA_TOFF_US) {
        return PSA_TOFF_US - (uint32_t)d;
    }
    if (may_clear) {
        sent_recent = false;
    }
    return 0;
}

uint32_t txrules_close_starts(void) {
    return close_starts;
}

#if RADIO_PSA
/* The dialogue our last transmission belongs to (src/psa.h PSA_TON_DLG_US,
 * owner decision 2026-12-16). Task context only: written by
 * txrules_sent() and by txrules_ack(); the interrupt never reads it.
 *   dlg_valid: our last transmission was to one device, dlg_peer: our
 *     unicast Data frame (the last frame of a train) or an Enhanced ACK,
 *     both with that device's EUI-64 at bytes 3-10 (src/mac.h). A
 *     broadcast, a wake-up frame without its Data frame, or a beacon
 *     belong to no dialogue.
 *   dlg_start_us: a time no later than the start of the dialogue's first
 *     frame, ours (its stamp, just before its start) or the device's.
 * Holds for the last emission whenever that ended less than PSA_TOFF_US
 * ago, the only time it is read: every frame the task sends rewrites it;
 * an ACK prepared outside a dialogue rewrites it, and if that ACK is then
 * not sent, the last emission is one that ended PSA_TOFF_US or more ago,
 * so nothing reads it until the next emission rewrites it again.
 * ack_toff_why: what Toff did to the last radio_ack_prepare(). */
static bool                  dlg_valid;
static uint8_t               dlg_peer[MAC_EUI_LEN];
static uint32_t              dlg_start_us;
static enum txrules_ack_toff ack_toff_why;

enum txrules_ack_toff txrules_ack_toff(void) {
    return ack_toff_why;
}
#endif

#if RADIO_PSA && RADIO_FP_COALESCE
/* The Frame Pending follow-up in a dialogue (src/radio_chip.h
 * radio_tx_followup(), owner decision 2026-12-17, #76). Task context.
 *   dlg_fp: the last Data frame of ours in the dialogue (dlg_valid) carried
 *     Frame Pending; written with dlg_valid by txrules_sent(),
 *     cleared by txrules_ack() when its ACK opens a dialogue.
 *   dlg_followups: follow-ups sent within Toff under the dialogue reading. */
static bool     dlg_fp;
static uint32_t dlg_followups;
_Static_assert((TXGATE_PAIRING & TXRULES_FOLLOWUP) == 0u, "the mark is no gate flag");

/* A follow-up Data frame to dst of len bytes, keyed by at_us, continues the
 * dialogue of our last transmission: the same device, after a Data frame of
 * ours with Frame Pending, and its end (at most PSA_SETUP_US from the
 * check to the STX, then its airtime charge, ramp included) within
 * PSA_TON_DLG_US of the dialogue's start. Read only while our last
 * transmission ended less than PSA_TOFF_US ago, when dlg_valid and
 * dlg_start_us hold for it (above); at_us is then less than PSA_TON_DLG_US
 * plus PSA_TOFF_US and a lead past dlg_start_us, far from a wrap, and a
 * difference that did wrap would read as far over the bound. */
static bool followup_in_dialogue(const uint8_t dst[MAC_EUI_LEN], size_t len, uint32_t at_us) {
    return dlg_valid && dlg_fp && memcmp(dlg_peer, dst, MAC_EUI_LEN) == 0
           && (uint32_t)(at_us - dlg_start_us)
                  <= PSA_TON_DLG_US - PSA_SETUP_US - AIRTIME_FRAME_US(len);
}
_Static_assert(PSA_SETUP_US + AIRTIME_FRAME_US(255u) < PSA_TON_DLG_US, "no wrap in the bound");

uint32_t txrules_followups_in_dialogue(void) {
    return dlg_followups;
}
#endif

/* The polite access rules for a frame of len bytes about to start at now
 * (src/psa.h, G4, G5, G7): RADIO_TX_OK and *extra_us, the gap since our last
 * frame to be charged with it (a continued transmission), or why not.
 * Also counts a new transmission that starts within PSA_TOFF_US of the
 * last one's end (close_starts, both modes; PSA mode refuses it).
 * *cont: the frame continues the transmission of the frame before. */
static enum radio_tx_result
polite(const struct emission *e, uint32_t now, size_t len, uint32_t *extra_us, bool *cont) {
    *extra_us = 0;
    *cont     = false;
    if (!sent_recent) {
        return RADIO_TX_OK;
    }
    uint32_t gap = gap_since(e, now);
    /* A frame of the task less than Tdisregard after the task's own last
     * frame continues its transmission (a wake-up train). After an
     * Enhanced ACK of the interrupt (another stamp) it never does: the ACK
     * is a transmission of its own. The gap is measured now, up to
     * PSA_SETUP_US before the STX: kept that much under Tdisregard, so the
     * gap on the air is under it too. A 1 % build counts with the
     * Tdisregard it had (close_starts, data only). */
    if (gap < PSA_TDISREGARD_US - (RADIO_PSA ? PSA_SETUP_US : 0u) && e->start_us == task_start_us) {
        *cont = true;
#if RADIO_PSA
        if ((uint32_t)(now - trans_start_us) + AIRTIME_FRAME_US(len) > PSA_TON_US) {
            return RADIO_TX_TON;
        }
        *extra_us = gap + PSA_SETUP_US;
#else
        (void)len;
#endif
        return RADIO_TX_OK;
    }
    if (gap < PSA_TOFF_US) {
#if RADIO_PSA
        return RADIO_TX_TOFF;
#else
        close_starts++;
#endif
    }
    return RADIO_TX_OK;
}

/* --- Frames of the task ----------------------------------------------------------- */
enum radio_tx_result txrules_frame(const struct txgate_radio *r,
                                   const uint8_t             *frame,
                                   size_t                     len,
                                   const uint8_t             *answered,
                                   unsigned                   flags,
                                   struct txrules_pass       *pass) {
    *pass = (struct txrules_pass){0};
#if RADIO_PSA && RADIO_FP_COALESCE
    /* radio_tx_followup()'s frame (its mark off before the gate). */
    bool followup = (flags & TXRULES_FOLLOWUP) != 0u;
    flags &= ~TXRULES_FOLLOWUP;
#endif
    if (!judge(r, frame, len, answered, flags)) {
        return RADIO_TX_REFUSED;
    }
    /* A 1 % build does not look at the last frame for one that answers (the
     * Enhanced Beacon): its path to the start stays as it was before S4. */
    if (!RADIO_PSA && answered != NULL) {
        return RADIO_TX_OK;
    }
    /* Stable: the interrupt sends nothing now. */
    struct emission      last = last_emission();
    enum radio_tx_result rule = polite(&last, timebase_us(), len, &pass->extra_us, &pass->cont);
#if RADIO_PSA && RADIO_FP_COALESCE
    /* The dialogue reading for the Frame Pending follow-up (owner
     * decision 2026-12-17, src/radio_chip.h radio_tx_followup()): a frame
     * Toff refuses goes if it is radio_tx_followup()'s, a unicast
     * Data frame not for pairing, and continues the dialogue with its
     * destination (bytes 3-10, src/mac.h; the gate has just approved
     * the frame). Nothing else changes: Ton (a new transmission of one
     * frame), the listen's last sample and the charge. */
    if (rule == RADIO_TX_TOFF && followup && !(flags & TXGATE_PAIRING)) {
        enum mac_class k = mac_classify(frame, len);
        if ((k == MAC_DATA || k == MAC_DATA_PENDING)
            && followup_in_dialogue(frame + 3, len, timebase_us())) {
            pass->in_dlg = true;
            rule         = RADIO_TX_OK;
        }
    }
#endif
    return rule;
}

bool txrules_charge(size_t len, const struct txrules_pass *pass) {
    return airtime_charge(&air, timebase_us(), AIRTIME_FRAME_US(len) + pass->extra_us);
}

void txrules_sent(const uint8_t *frame, size_t len, const struct txrules_pass *pass) {
    /* The frame's stamp (txrules_starts()) and its transmission. */
    task_start_us = tx_start_us;
    if (!pass->cont) {
        trans_start_us = tx_start_us;
    }
#if RADIO_PSA
    /* The dialogue (dlg_valid): a unicast Data frame opens one with its
     * destination, from the start of its transmission (a train's first
     * wake-up). A new transmission of the task always starts PSA_TOFF_US
     * or more after our last one (polite()), so it never continues an
     * earlier dialogue; the one exception is the Frame Pending follow-up
     * that the dialogue let go (in_dlg, RADIO_FP_COALESCE builds), which
     * continues it. Anything else belongs to none. */
    enum mac_class k = mac_classify(frame, len);
    dlg_valid        = k == MAC_DATA || k == MAC_DATA_PENDING;
#if RADIO_FP_COALESCE
    dlg_fp = k == MAC_DATA_PENDING;
    if (pass->in_dlg) {
        dlg_followups++;
    }
#endif
    /* A follow-up let go by the dialogue continues it: the same device
     * (followup_in_dialogue()), the same start. */
    if (dlg_valid && !pass->in_dlg) {
        memcpy(dlg_peer, frame + 3, MAC_EUI_LEN);
        dlg_start_us = trans_start_us;
    }
#else
    (void)frame;
    (void)len;
#endif
    sent_recent = true;
}

void txrules_over(void) {
    tx_active = false;
}

#if RADIO_PSA && RADIO_FP_COALESCE
uint32_t
txrules_followup_toff_left_us(const uint8_t dst[MAC_EUI_LEN], size_t len, uint32_t lead_us) {
    uint32_t left = txrules_toff_left_us();
    if (left != 0u
        && followup_in_dialogue(dst, len, timebase_us() + lead_us + TXRULES_FOLLOWUP_SLACK_US)) {
        return 0u;
    }
    return left;
}
#endif

/* --- Enhanced ACKs ------------------------------------------------------------------ */
enum radio_tx_result txrules_ack(const struct txgate_radio *r,
                                 const uint8_t              ack[MAC_ACK_LEN],
                                 const uint8_t              answered[MAC_HDR_LEN],
                                 uint32_t                   tail_us,
                                 uint32_t                   looked_us) {
    if (!judge(r, ack, MAC_ACK_LEN, answered, 0)) {
        return RADIO_TX_REFUSED;
    }
#if RADIO_PSA
    /* An Enhanced ACK is a transmission of its own (src/psa.h): less than
     * PSA_TOFF_US after our last one ended (G4) it goes only if it
     * continues a dialogue with the device it answers (dlg_valid, owner
     * decision 2026-12-16): our last transmission was to that device (the
     * gate has just checked that the ACK's destination, bytes 3-10, is the
     * answered frame's source), and the dialogue ends within
     * PSA_TON_DLG_US of its start, the ACK's end bounded by tail_us from
     * now. Otherwise refused, and the device sends its frame again. The
     * caller runs this with the chip's interrupts masked: the stamp is
     * stable. Nothing can be sent between here and the interrupt's start but
     * this ACK (a frame of the task cancels it), so the gap only grows. A few
     * compares and one 8-byte memcmp, task context: the interrupt's path is
     * unchanged. In 1 % mode the radio task counts such ACKs instead, before
     * its critical section (src/radio_rx.c radio_ack_consider()). */
    bool in_dlg  = false;
    ack_toff_why = ACK_TOFF_NONE;
    if (sent_recent) {
        struct emission e   = last_emission();
        uint32_t        now = timebase_us();
        if (txrules_on_air()) {
            ack_toff_why = ACK_TOFF_OTHER; /* ours on the air: no frame can be arriving */
            return RADIO_TX_TOFF;
        }
        if (gap_since(&e, now) < PSA_TOFF_US) {
            if (!dlg_valid || memcmp(dlg_peer, ack + 3, MAC_EUI_LEN) != 0) {
                ack_toff_why = ACK_TOFF_OTHER;
                return RADIO_TX_TOFF;
            }
            if (tail_us > PSA_TON_DLG_US
                || (uint32_t)(now - dlg_start_us) > PSA_TON_DLG_US - tail_us) {
                ack_toff_why = ACK_TOFF_LONG;
                return RADIO_TX_TOFF;
            }
            in_dlg = true;
        }
    }
#else
    (void)tail_us;
#endif
    if (!airtime_charge(&air, timebase_us(), AIRTIME_FRAME_US(MAC_ACK_LEN))) {
        return RADIO_TX_DUTY;
    }
#if RADIO_PSA
    /* Outside a dialogue this ACK opens one, with the device's frame: that
     * frame is still arriving (src/radio_rx.c radio_ack_consider()), so it began
     * less than a longest frame's airtime ago (the length byte is at most
     * 255). */
    if (in_dlg) {
        ack_toff_why = ACK_TOFF_DIALOGUE;
    } else {
        dlg_valid = true;
#if RADIO_FP_COALESCE
        dlg_fp = false; /* no Data frame of ours in it yet */
#endif
        memcpy(dlg_peer, ack + 3, MAC_EUI_LEN);
        dlg_start_us = timebase_us() - AIRTIME_FRAME_US(255u);
    }
#endif
    tx_ack.buf[0] = MAC_ACK_LEN;
    memcpy(tx_ack.buf + 1, ack, MAC_ACK_LEN);
    tx_ack.verified_us = looked_us;
    /* The interrupt reads buf and verified_us once it sees prepared: they
     * must be in memory before that store, not merely earlier in the source. */
    __asm volatile("" ::: "memory");
    tx_ack.prepared = true;
    sent_recent     = true; /* it may go out: from now on its end counts */
    return RADIO_TX_OK;
}
