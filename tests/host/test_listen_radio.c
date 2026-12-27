/* The listener's receiver (boards/esp32s3/listener/listen_radio.c) with the real driver and set-up,
 * on the simulated chip. Its loop never ends, so a test leaves it from vTaskDelay(). */
#include "cc110l_chip.h"
#include "log.h"
#include "radio_internal.h"
#include "spi1.h"
#include "test.h"

#include <setjmp.h>
#include <stdlib.h>

#include "../../boards/esp32s3/listener/listen_radio.c"

static jmp_buf  out;
static uint64_t end_us, tx_from, tx_longest;
static unsigned panics, frames_in;
static struct listen_frame got;

/* The time that the chip sends, by the model's clock. */
static void look(void) {
    static bool was;
    const bool  is = chip.st == M_TX || chip.st == M_UNDERFLOW;
    if (is && !was) {
        tx_from = model_now_us;
    }
    if (is && model_now_us - tx_from > tx_longest) {
        tx_longest = model_now_us - tx_from;
    }
    was = is;
}

/* One wrong bit: the header `flip` arrives as "send", once, from flip_us on. */
static uint8_t  flip;
static uint64_t flip_us;
static bool     flipped;
uint8_t         spi1_xfer(uint8_t o) {
    if (flip != 0 && !flipped && model_now_us > flip_us && !chip.in_data && o == flip) {
        flipped = true;
        o       = 0x35;
    }
    return model_xfer(o);
}
void spi1_read(uint8_t *d, size_t n) {
    while (n--) {
        *d++ = spi1_xfer(0);
    }
}
void spi1_lock(void) {
}
void spi1_unlock(void) {
}
void spi1_select(enum spi1_dev d) {
    model_select();
}
void spi1_deselect(enum spi1_dev d) {
    model_deselect();
    look();
}
bool spi1_select_from_isr(enum spi1_dev d) {
    return false;
}
void spi1_deselect_from_isr(enum spi1_dev d) {
}
bool spi1_miso_high(void) {
    return model_miso_high();
}

uint32_t timebase_us(void) {
    return (uint32_t)++model_now_us;
}
uint64_t now64(void) {
    return model_now_us;
}
void delay_us(uint32_t us) {
    model_now_us += us;
}
int64_t esp_timer_get_time(void) {
    return (int64_t)model_now_us;
}
int esp_task_wdt_add(void *t) {
    return 0;
}
int esp_task_wdt_reset(void) {
    return 0;
}
void log_printf(const char *f, ...) {
}
void fw_panic(const char *what, const char *file, int line) {
    look();
    panics++;
    longjmp(out, 1);
}

/* The rest of the radio's code that its set-up knows, and none of it is used. */
struct counters  radio_minute, radio_total;
struct radio_rx  radio_rx;
struct fe_sample fe_sample;
volatile bool    gdo_irq_on;
void             gdo_irq_enable(bool on) {
}
void gdo_irq_setup(void) {
}
bool rx_flush_and_arm(void) {
    return true;
}

/* What happens to the chip while the task sleeps. */
static void (*happens)(void);
static bool pin;
bool        radio_gdo0_is_high(void) {
    return pin;
}
void vTaskDelay(TickType_t t) {
    look();
    model_now_us += 1000u * t;
    if (happens != NULL) {
        happens();
    }
    if (model_now_us > end_us) {
        longjmp(out, 1);
    }
}
BaseType_t xTaskCreatePinnedToCore(void (*f)(void *), const char *n, uint32_t s, void *a, unsigned p, void *h, int c) {
    return pdPASS;
}
RingbufHandle_t xRingbufferCreate(size_t n, int type) {
    return &got;
}
BaseType_t xRingbufferSend(RingbufHandle_t h, const void *p, size_t n, TickType_t wait) {
    CHECK(n <= sizeof got);
    memcpy(&got, p, n);
    frames_in++;
    return pdTRUE;
}
void *xRingbufferReceive(RingbufHandle_t h, size_t *n, TickType_t wait) {
    return NULL;
}
void vRingbufferReturnItem(RingbufHandle_t h, void *p) {
}

static unsigned cal_fails;
static void     go(unsigned ms, void (*what)(void)) {
    const uint64_t t = model_now_us;
    model_init();
    chip.cal_fail_left = cal_fails;
    memset(&in, 0, sizeof in);
    model_now_us = t;
    model_now_us += 3600u * 1000000ull;
    end_us     = model_now_us + 1000ull * ms;
    happens    = what;
    tx_longest = 0;
    panics = frames_in = 0;
    pin = flipped = false;
    atomic_store(&lost, 0u);
    atomic_store(&receiving, false);
    if (setjmp(out) == 0) {
        run(NULL);
    }
}
static bool after(uint32_t ms, uint32_t of) { /* since the start of a run that lasts `of` */
    return model_now_us + 1000ull * of >= end_us + 1000ull * ms;
}

/* --- Tests -------------------------------------------------------------------- */
static void listens(void) {
    CHECK(atomic_load(&receiving));
    CHECK_EQ(chip.reg[CC_CHANNR], 26);
    CHECK_EQ(chip.patable, 0x03); /* the least power, though nothing is sent */
    CHECK_EQ(chip.st, M_RX);
    CHECK_EQ(panics, 0);
    CHECK_EQ(chip.stx_count, 0);
    CHECK_EQ(chip.tx_fifo_writes, 0);
    CHECK_EQ(chip.misuse + chip.forbidden, 0);
}

static void test_quiet(void) {
    go(700000, NULL); /* with checks and two calibrations */
    listens();
    CHECK(chip.scal_count >= 3u);
    CHECK_EQ(atomic_load(&lost), 0);
}

/* Any header that the task uses, at every moment it is used at: found at once. */
static void bad_length(void) {
    static uint64_t last;
    if (model_now_us - last > 500000u && chip.st == M_RX) { /* so that it flushes as well */
        last = model_now_us;
        memcpy(chip.rxf, "\0\1", 2);
        chip.rxn = 2;
    }
}
static void test_wrong_bit(void) {
    unsigned tried = 0;
    for (unsigned h = 1; h < 256u; h++) {
        flip = (uint8_t)h;
        for (unsigned ms = 0; ms < 12000u; ms += ms < 100u ? 7u : 1931u) {
            flip_us = model_now_us + 3600u * 1000000ull + 1000ull * ms;
            go(ms + 11000u, bad_length);
            if (!flipped) {
                break; /* it uses no such header */
            }
            tried++;
            CHECK(tx_longest < 10000u); /* a calibration alone waits 6 ms */
            CHECK(chip.st != M_TX && chip.st != M_UNDERFLOW);
        }
    }
    flip = 0;
    CHECK(tried > 100u);
}

/* A frame, 6 bytes each ms, as the air brings them. */
static uint8_t  air[131];
static unsigned air_n, air_at;
static void     arrives(void) {
    if (chip.st != M_RX || !after(100, 1000)) {
        return;
    }
    /* Never emptied while a frame arrives: the last byte could come twice then. */
    CHECK(air_at == 0 || air_at == air_n || chip.rxn > 0);
    for (unsigned i = 0; i < 6u && air_at < air_n && chip.rxn < sizeof chip.rxf; i++) {
        chip.rxf[chip.rxn++] = air[air_at++];
    }
    pin = air_at < air_n;
}
static void test_frames(void) {
    for (unsigned len = 1; len <= 128u; len++) {
        air[0] = (uint8_t)len;
        for (unsigned i = 1; i < 131u; i++) {
            air[i] = (uint8_t)(i * 7u);
        }
        air[len + 2u] = (uint8_t)((len & 1u) << 7);
        air_n         = len + 3u;
        air_at        = 0;
        go(1000, arrives);
        listens();
        CHECK_EQ(frames_in, 1);
        CHECK(got.crc_ok == ((len & 1u) != 0));
        CHECK_EQ(got.len, len);
        CHECK(memcmp(got.b, air + 1, len) == 0);
    }
    /* One that stops half way is given up and counted. */
    air[0] = 120;
    air_n  = 60;
    air_at = 0;
    go(1000, arrives);
    listens();
    CHECK_EQ(frames_in, 0);
    CHECK_EQ(atomic_load(&lost), 1);
}

/* The chip starts again by itself, also with a pin that then stays high. */
static bool did_reset;
static void resets(void) {
    if (!did_reset && after(2000, 30000)) {
        did_reset = true;
        model_chip_reset();
    }
    pin = did_reset;
}
static void test_reset(void) {
    did_reset = false;
    go(30000, resets);
    listens();
}

/* A chip that does not lock at first is tried again. */
static void no_lock(void) {
    CHECK(!atomic_load(&receiving) || chip.cal_fail_left == 0);
}
static void test_no_lock(void) {
    cal_fails = 40;
    go(60000, no_lock);
    cal_fails = 0;
    listens();
}

int main(void) {
    listen_radio_start();
    test_quiet();
    test_frames();
    test_reset();
    test_no_lock();
    test_wrong_bit();
    return TEST_REPORT("test_listen_radio");
}
