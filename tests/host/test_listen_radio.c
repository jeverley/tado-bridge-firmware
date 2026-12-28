/* The listener's receiver (boards/esp32s3/listener/listen_radio.c) with the real driver and set-up,
 * on the simulated chip. Its loop never ends, so a test leaves it from vTaskDelay(). */
#include "cc110l_chip.h"
#include "log.h"
#include "radio_cc110l.h"
#include "radio_internal.h"
#include "spi1.h"
#include "test.h"

#include <setjmp.h>
#include <stdlib.h>

#include "../../boards/esp32s3/listener/listen_queue.c"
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

/* The flash is written, once, from pause_at on: the task stands still wherever it is, and the
 * chip and the air go on. */
static uint64_t pause_at, pause_us;
static void (*air_goes_on)(void);
static void time_goes_on(void) {
    if (pause_us != 0 && model_now_us >= pause_at) {
        model_now_us += pause_us;
        pause_us = 0;
    }
    if (air_goes_on != NULL) {
        air_goes_on();
    }
}

uint8_t spi1_xfer(uint8_t o) {
    time_goes_on();
    if (flip != 0 && !flipped && model_now_us > flip_us && !chip.in_data && o == flip) {
        flipped  = true;
        o        = 0x35;
        pause_at = model_now_us; /* the worst moment, if there is a pause */
    }
    const uint8_t back = model_xfer(o);
    if (air_goes_on != NULL) {
        air_goes_on(); /* before the next byte of the air, it sees that the chip left RX */
    }
    return back;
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
static bool set_up_again; /* the log says so */
void        log_printf(const char *f, ...) {
    set_up_again = set_up_again || strstr(f, "lost its settings") != NULL;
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
    time_goes_on();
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
static void (*frame_came)(void);
BaseType_t  xRingbufferSend(RingbufHandle_t h, const void *p, size_t n, TickType_t wait) {
    CHECK(n <= sizeof got);
    memcpy(&got, p, n);
    frames_in++;
    if (frame_came != NULL) {
        frame_came();
    }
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
        listen_radio_run(NULL);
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
static void test_wrong_bit(unsigned pause_ms) {
    unsigned tried = 0;
    for (unsigned h = 1; h < 256u; h++) {
        flip = (uint8_t)h;
        for (unsigned ms = 0; ms < 12000u; ms += ms < 100u ? 7u : 1931u) {
            flip_us = model_now_us + 3600u * 1000000ull + 1000ull * ms;
            pause_at = UINT64_MAX; /* until the wrong bit */
            pause_us = 1000ull * pause_ms;
            go(ms + 11000u, bad_length);
            if (!flipped) {
                break; /* it uses no such header */
            }
            tried++;
            CHECK(tx_longest < 10000u + 1000u * pause_ms); /* a calibration alone waits 6 ms */
            CHECK(chip.st != M_TX && chip.st != M_UNDERFLOW);
        }
    }
    flip     = 0;
    pause_us = 0;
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

/* Frames of all lengths, one after the other at the speed of the air, while the flash is written.
 * What was on its way then may be lost, and is counted, or the log has that the chip was set up
 * again: so if the pause comes just before the look at its settings. What is handed over is whole
 * and comes once, and soon all is received again. */
#define BYTE_US 160u /* 50 kbit/s */
#define GAP     30u  /* bytes' time between two frames */
static struct {
    uint64_t next_us, due_from_us;
    unsigned seq, at, len, last; /* last: the newest that was handed over */
    bool     heard, is_due, due[512];
    unsigned due_n, due_came;
} s;
static uint8_t stream_byte(unsigned seq, unsigned at) {
    return at == 1u ? (uint8_t)(seq >> 8) : at == 2u ? (uint8_t)seq : (uint8_t)(seq * 31u + at);
}
static unsigned stream_len(unsigned seq) {
    return 8u + seq * 37u % 120u;
}
static void stream(void) {
    if (chip.st != M_RX) {
        s.heard = false; /* the rest of this one passes by */
    }
    for (; s.next_us <= model_now_us; s.next_us += BYTE_US) {
        if (s.at == 0) {
            s.len    = stream_len(s.seq);
            s.heard  = chip.st == M_RX && chip.rx_over == 0;
            s.is_due = s.next_us > s.due_from_us && s.next_us + 60000u < end_us;
            CHECK(s.seq < 512u);
            s.due[s.seq % 512u] = s.is_due;
            s.due_n += s.is_due;
        }
        if (s.heard && s.at < s.len + 3u) {
            model_rx(s.at == 0            ? (uint8_t)s.len
                     : s.at == s.len + 2u ? 0x80u
                                          : stream_byte(s.seq, s.at));
            s.heard = chip.st == M_RX;
        }
        if (++s.at == s.len + 3u + GAP) {
            s.at = 0;
            s.seq++;
        }
    }
    pin = (s.heard && s.at != 0 && s.at < s.len + 3u) || (chip.st == M_RX && chip.rx_over != 0);
}
static void stream_came(void) {
    const unsigned seq = (unsigned)got.b[0] << 8 | got.b[1];
    CHECK(seq > s.last && seq <= s.seq);
    CHECK_EQ(got.len, stream_len(seq));
    CHECK(got.crc_ok);
    for (unsigned i = 1; i <= got.len; i++) {
        CHECK_EQ(got.b[i - 1u], stream_byte(seq, i));
    }
    s.last = seq;
    s.due_came += s.due[seq % 512u];
}
static void test_flash_pause(void) {
    static const unsigned pauses_ms[] = {1, 5, 9, 11, 21, 39, 41, 100, 400};
    /* Also around the look at the chip's settings, each 10 s. */
    static const unsigned from_ms[] = {200, CHECK_MS - 5u};
    unsigned              overflows = 0, no_overflow = 0;
    frame_came = stream_came;
    for (unsigned p = 0; p < sizeof pauses_ms / sizeof *pauses_ms; p++) {
        for (unsigned f = 0; f < 2u; f++) {
            for (unsigned i = 0; i < 100u; i++) {
                const uint64_t start = model_now_us + 3600u * 1000000ull;
                memset(&s, 0, sizeof s);
                set_up_again  = false;
                pause_at      = start + 1000ull * from_ms[f] + 977ull * i;
                pause_us      = 1000ull * pauses_ms[p];
                s.due_from_us = pause_at + pause_us + 100000u;
                s.next_us     = pause_at - 150000u;
                s.seq         = 1u + i;
                air_goes_on   = stream;
                go(from_ms[f] + 1500u, NULL);
                air_goes_on = NULL;
                CHECK(atomic_load(&receiving));
                CHECK_EQ(panics + chip.stx_count + chip.misuse + chip.forbidden, 0);
                CHECK(s.due_n > 10u);
                CHECK_EQ(s.due_came, s.due_n);
                CHECK(chip.rx_overflows == 0 || atomic_load(&lost) != 0 || set_up_again);
                overflows += chip.rx_overflows;
                no_overflow += chip.rx_overflows == 0;
            }
        }
    }
    frame_came = NULL;
    CHECK(overflows > 500u);
    CHECK(no_overflow > 500u);
}

/* A frame of each length around the size of the chip's buffer, all of it during one pause, and some
 * of them make the chip hang: the frames after it are received again. */
static void test_full_buffer(void) {
    frame_came = stream_came;
    for (unsigned total = 60; total <= 72u; total++) {
        memset(&s, 0, sizeof s);
        s.seq = 1;
        while (stream_len(s.seq) + 3u != total) {
            s.seq++;
        }
        s.next_us = pause_at = model_now_us + 3600u * 1000000ull + 200000u;
        pause_us             = (total + 2u) * BYTE_US;
        s.due_from_us        = pause_at + 60000u;
        air_goes_on          = stream;
        go(1500, NULL);
        air_goes_on = NULL;
        listens();
        CHECK(s.due_n > 10u);
        CHECK_EQ(s.due_came, s.due_n);
        CHECK_EQ(atomic_load(&lost), total > 64u);
    }
    frame_came = NULL;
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
    test_flash_pause();
    test_full_buffer();
    test_wrong_bit(0);
    test_wrong_bit(100);
    return TEST_REPORT("test_listen_radio");
}
