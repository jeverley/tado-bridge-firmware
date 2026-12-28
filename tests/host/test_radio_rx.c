/* Host test of the receiver, src/radio_rx.c and src/radio_cc110l_rx.c, compiled as the firmware
 * builds it, with the real driver (src/cc110l.c) on the simulated chip (cc110l_model.h). Frames
 * come in at the speed of the air, and the radio task looks each millisecond unless it is held up.
 *   - A frame of every length is taken whole.
 *   - A task that is held up while a whole frame arrives, of any length
 *     around the size of the chip's FIFO: afterwards nothing seems to arrive
 *     (packet_arriving(), which calibration, health check, sending and flash
 *     work wait for), and the next frames are taken. With 66 or 67 bytes the
 *     chip hangs without its overflow flag (TI's errata swrz037, 4.1).
 *   - What the chip's part says of a frame (src/radio_chip.h struct
 *     radio_frame): its end, whether that is surely its own, its frequency
 *     error, and whether our Enhanced ACK to it went out.
 *   - An ACK answers the frame for us that is on the air, and no other. */
#include "../../src/cc110l.c"
#include "../../src/txrules.c"

#include "cc110l_model.h"

#include "csl.h"
#include "link.h"
#include "radio_cc110l.h"
#include "radio_internal.h"
#include "radio_pins.h"
#include "zone.h"

#include "test.h"

/* --- The rest of the radio task, as far as the receiver sees it ------------------ */
TaskHandle_t    radio_self = (TaskHandle_t)&chip;
struct counters radio_minute, radio_total;
static uint32_t bits;
static bool     pin;

BaseType_t
xTaskNotifyFromISR(TaskHandle_t task, uint32_t b, eNotifyAction action, BaseType_t *woken) {
    bits |= b;
    return pdTRUE;
}
TickType_t xTaskGetTickCount(void) {
    return (TickType_t)(model_now_us / 1000u);
}
bool radio_gdo0_is_high(void) {
    return pin;
}
uint64_t now64(void) {
    return model_now_us;
}
/* As src/radio_bringup.c, less its way out on a TX state: nothing is sent here. */
bool wait_marcstate(uint8_t want, uint32_t timeout_us) {
    uint32_t start = timebase_us();
    uint8_t  m;
    do {
        if (cc110l_read_status_stable(CC_MARCSTATE, &m) && (m & 0x1F) == want) {
            return true;
        }
    } while ((uint32_t)(timebase_us() - start) < timeout_us);
    return false;
}
void radio_reinit(void) {
    CHECK(false);
}
/* What came with the last frame. link_on_frame() below calls each one a request, for its end. */
static uint32_t end_us;
static bool     end_own;
static int      freq;
void            beacon_answer(uint32_t fall_us, bool own_end) {
    end_us  = fall_us;
    end_own = own_end;
}
void radio_extui_log(void) {}
void freqoff_add(struct freqoff *f, int units) {
    freq = units;
}

/* Without the network's key no Enhanced ACK is prepared. */
static const uint8_t own[8]    = {0x11, 0x22, 0x33, 0x44, 0x55, 0xC5, 0x1B, 0x00};
static const uint8_t other[8]  = {0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xC5, 0x1B, 0x00};
static const uint8_t device[8] = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xC5, 0x1B, 0x00};
static bool          with_key;
bool                 link_ready(void) {
    return with_key;
}
const uint8_t *link_own(void) {
    return own;
}
bool link_uplink_room(void) {
    return true;
}
bool csl_may_ack(void) {
    return true;
}
bool link_rx_from_network(enum link_rx r) {
    return true;
}
const struct zone_note *link_zone_note(void) {
    return NULL;
}
void zone_note_text(const struct zone_note *n, char *out, size_t cap) {}

static uint64_t fell_us; /* when the pin fell last */
static uint8_t  got[PKTLEN_MAX];
static size_t   got_len;
static bool     got_crc_ok;
static unsigned got_n;
static bool     crc_good = true; /* of the frames on the air */
enum link_rx
link_on_frame(const uint8_t *f, size_t len, bool crc_ok, uint64_t end_us_64, uint32_t ms) {
    got_crc_ok = crc_ok;
    CHECK_EQ((uint32_t)end_us_64, (uint32_t)fell_us);
    CHECK(len <= sizeof got);
    memcpy(got, f, len);
    got_len = len;
    got_n++;
    return LINK_RX_BEACON_ANSWER;
}

/* --- The air ------------------------------------------------------------------- */
#define BYTE_US 160u
static void pin_set(bool high) {
    if (pin != high) {
        pin = high;
        if (!high) {
            fell_us = model_now_us;
        }
        RADIO_GDO0_ISR();
    }
}
static void task_looks(void) {
    uint32_t b = bits;
    bits       = 0;
    rx_service(b);
}
static const uint8_t *given; /* the frame's own bytes, or made up ones */
static uint8_t        frame_byte(unsigned len, unsigned i) {
    if (given) {
        return given[i - 1u];
    }
    return (uint8_t)(i * 7u + len);
}
/* A frame that puts len + 3 bytes into the FIFO; the task is held up while it arrives, or not. */
static void frame(unsigned len, bool held_up) {
    const bool heard = chip.st == M_RX && chip.rx_over == 0; /* one that hangs hears nothing */
    if (heard) {
        pin_set(true);
    }
    for (unsigned i = 0; i < len + 3u; i++) {
        model_now_us += BYTE_US;
        if (heard) {
            model_rx(i == 0          ? (uint8_t)len
                     : i <= len      ? frame_byte(len, i)
                     : i == len + 1u ? 0x20u
                     : crc_good      ? 0x80u
                                     : 0u);
            if (chip.st != M_RX) {
                pin_set(false); /* an overflow (cc110l.txt:2916-2918) */
            }
        }
        if (!held_up && i % 6u == 5u) {
            task_looks();
        }
    }
    if (heard && chip.rx_over == 0) {
        if (crc_good) {
            RADIO_GDO2_ISR();
        }
        pin_set(false);
    }
}
static void quiet_ms(unsigned ms) {
    while (ms--) {
        model_now_us += 1000u;
        task_looks();
        if (chip.rx_over == 0) {
            pin_set(false); /* a flush ends what the pin was high for */
        }
    }
}
static bool was_taken(unsigned len) {
    bool same = got_len == len && got_crc_ok;
    for (unsigned i = 1; same && i <= len; i++) {
        same = got[i - 1u] == frame_byte(len, i);
    }
    return same;
}

static void start(void) {
    model_init();
    chip.st = M_RX;
    pin     = false;
    bits    = 0;
    memset(&radio_rx, 0, sizeof radio_rx);
    memset(&radio_total, 0, sizeof radio_total);
    got_n    = 0;
    crc_good = true;
    given    = NULL;
}

/* --- What is said of a frame --------------------------------------------------------- */
static void test_said(void) {
    start();
    gdo_irq_enable(true);
    chip.freqest = (uint8_t)-3;
    freq         = RADIO_FE_NONE;
    frame(40, false);
    quiet_ms(5);
    CHECK_EQ(got_n, 1);
    CHECK_EQ(end_us, (uint32_t)fell_us);
    CHECK(end_own);
    CHECK_EQ(freq, -3);

    /* Taken only after it has ended: the end may be another frame's, and no frequency is known. */
    freq = RADIO_FE_NONE;
    frame(40, true);
    quiet_ms(5);
    CHECK_EQ(got_n, 2);
    CHECK(!end_own);
    CHECK_EQ(freq, RADIO_FE_NONE);

    /* Its length was read in time, but the next frame has begun by when it is taken. */
    pin_set(true);
    for (unsigned i = 0; i < 43u; i++) {
        model_now_us += BYTE_US;
        model_rx(i == 0 ? 40u : i <= 40u ? frame_byte(40, i) : i == 41u ? 0x20u : 0x80u);
        if (i == 2u) {
            task_looks();
        }
    }
    pin_set(false);
    model_now_us += 1000u;
    pin_set(true);
    task_looks();
    CHECK_EQ(got_n, 3);
    CHECK(!end_own);
    pin_set(false);
    quiet_ms(100);
    freq = RADIO_FE_NONE;

    /* A frame the chip drops leaves its frequency behind: not the next one's. */
    pin_set(true);
    task_looks();
    pin_set(false);
    frame(40, true);
    quiet_ms(5);
    CHECK_EQ(got_n, 4);
    CHECK_EQ(radio_total.fe_stale, 1);
    CHECK_EQ(freq, RADIO_FE_NONE);

    /* A bad checksum is passed on as such, and its frequency does not count. */
    crc_good = false;
    frame(40, false);
    quiet_ms(5);
    CHECK_EQ(got_n, 5);
    CHECK(!got_crc_ok);
    CHECK_EQ(radio_total.crc_bad, 1);
    CHECK_EQ(freq, RADIO_FE_NONE);
    CHECK_EQ(radio_total.ack_sent, 0);
}

/* --- Enhanced ACKs ------------------------------------------------------------------- */
/* As the bring-up leaves the chip, on our network's channel, long after we last sent. */
static void start_answering(void) {
    static uint8_t table[CC_NUM_CONFIG_REGS];
    uint8_t        fs[3];
    unsigned       tries;
    start();
    model_now_us += 1000000u;
    table[CC_FREQ2]    = 0x21;
    table[CC_FREQ1]    = 0x32;
    table[CC_FREQ0]    = 0x76;
    table[CC_CHANNR]   = TXGATE_NEW_CHANNEL;
    table[CC_MDMCFG1]  = 0x22;
    table[CC_MDMCFG0]  = 0xF8;
    table[CC_MCSM1]    = 0x3F;
    table[CC_PKTCTRL0] = 0x05;
    CHECK(cc110l_reset());
    CHECK(cc110l_write_burst(0x00, table, sizeof table));
    CHECK(cc110l_set_pa(RADIO_PA_LEVEL));
    CHECK_EQ(cc110l_calibrate(fs, &tries), CC_CAL_LOCKED);
    CHECK(cc110l_strobe(CC_SRX, NULL));
    txrules_set_identity(own);
    txrules_set_net(TXGATE_NEW_CHANNEL, MAC_PAN_TADO);
    gdo_irq_enable(true);
    with_key = true;
}
/* A device's Data frame to dst; only its header matters here. */
static unsigned data(uint8_t *f, const uint8_t *dst) {
    static const uint8_t body[10];
    struct ccm_key       key;
    static const uint8_t bytes[CCM_KEY_LEN] = {1};
    ccm_set_key(&key, bytes);
    size_t n = mac_build_data(&key, f, MAC_FRAME_MAX, false, 9, dst, device, 1, body, sizeof body);
    CHECK(n > MAC_HDR_LEN);
    return (unsigned)n;
}
/* Whether n frames of ours have gone out so far, each counted as an ACK. */
static void sent(unsigned n) {
    model_air(300);
    CHECK_EQ(chip.stx_count, n);
    CHECK_EQ(radio_total.ack_sent, n);
    CHECK_EQ(chip.misuse + chip.forbidden, 0);
    CHECK_EQ(chip.st, M_RX);
}

static void test_answers(void) {
    uint8_t        to_us[MAC_FRAME_MAX], to_other[MAC_FRAME_MAX];
    const unsigned n = data(to_us, own);
    CHECK_EQ(data(to_other, other), n);

    /* To us: answered, once, and the next frame is not called answered as well. */
    start_answering();
    given = to_us;
    frame(n, false);
    quiet_ms(5);
    CHECK_EQ(got_n, 1);
    sent(1);
    CHECK_EQ(chip.stx[0].air[0], MAC_ACK_LEN);
    quiet_ms(1000);
    given = to_other;
    frame(n, false);
    quiet_ms(5);
    CHECK_EQ(got_n, 2);
    sent(1);

    /* Read only after it has ended: no answer. */
    start_answering();
    given = to_us;
    frame(n, true);
    quiet_ms(5);
    CHECK_EQ(got_n, 1);
    sent(0);

    /* A bad checksum: no answer, and the one that was ready does not go to the next frame,
     * whether that begins before the task has looked or after. */
    for (unsigned looked = 0; looked < 2u; looked++) {
        start_answering();
        given    = to_us;
        crc_good = false;
        frame(n, false);
        CHECK_EQ(radio_total.ack_prepared, 1);
        if (looked) {
            quiet_ms(5);
            CHECK_EQ(radio_total.crc_bad, 1);
            RADIO_GDO2_ISR(); /* even without the edge that begins a frame */
            sent(0);
        }
        crc_good = true;
        given    = to_other;
        frame(n, true);
        quiet_ms(5);
        sent(0);
    }

    /* All of it is in the chip, whose pin is about to fall: too late to call it arriving. */
    start_answering();
    given = to_us;
    pin_set(true);
    for (unsigned i = 0; i < n + 3u; i++) {
        model_rx(i == 0 ? (uint8_t)n : i <= n ? frame_byte(n, i) : i == n + 1u ? 0x20u : 0x80u);
    }
    task_looks();
    CHECK_EQ(got_n, 1);
    CHECK_EQ(radio_total.ack_prepared + radio_total.ack_late, 0);
    pin_set(false);

    /* Not without the network's key, nor while the interrupts are off. */
    for (unsigned i = 0; i < 3u; i++) {
        start_answering();
        with_key = i != 0;
        gdo_irq_enable(i != 1u);
        pin_set(true);
        radio_ack_consider(to_us, radio_rx_mark(), true);
        CHECK_EQ(radio_total.ack_prepared, i == 2u);
        radio_ack_cancel();
    }

    /* Only while the frame is the one that was on the air at the mark. */
    start_answering();
    pin_set(true);
    uint32_t mark = radio_rx_mark();
    radio_ack_consider(to_us, mark, true);
    CHECK_EQ(radio_total.ack_prepared, 1);
    radio_ack_consider(to_us, mark, false);
    CHECK_EQ(radio_total.ack_prepared, 1);
    pin_set(false); /* it ends */
    radio_ack_consider(to_us, mark, true);
    CHECK_EQ(radio_total.ack_late, 1);
    radio_ack_consider(to_us, radio_rx_mark(), true);
    CHECK_EQ(radio_total.ack_late, 2);
    pin_set(true); /* and another begins */
    radio_ack_consider(to_us, mark, true);
    CHECK_EQ(radio_total.ack_late, 3);
    CHECK_EQ(radio_total.ack_prepared, 1);
    RADIO_GDO2_ISR();
    sent(0);
    with_key = false;
}

int main(void) {
    for (unsigned len = 2; len <= PKTLEN_MAX; len++) {
        start();
        frame(len, false);
        quiet_ms(5);
        CHECK_EQ(got_n, 1);
        CHECK(was_taken(len));
        CHECK_EQ(radio_total.overflow, 0);
        CHECK(!packet_arriving());
    }
    for (unsigned len = 2; len <= PKTLEN_MAX; len++) {
        const bool fits = len + 3u <= CC_FIFO_SIZE;
        start();
        frame(len, true);
        quiet_ms(100);
        CHECK_EQ(got_n, fits);
        CHECK(!fits || was_taken(len));
        CHECK_EQ(radio_total.overflow, !fits);
        CHECK(!packet_arriving());
        CHECK_EQ(chip.st, M_RX);
        for (unsigned i = 0; i < 3u; i++) {
            frame(40, false);
            quiet_ms(5);
            CHECK_EQ(got_n, fits + i + 1u);
            CHECK(was_taken(40));
        }
        CHECK_EQ(chip.misuse + chip.forbidden + chip.stx_count, 0);
    }
    test_said();
    test_answers();
    return TEST_REPORT("test_radio_rx");
}
