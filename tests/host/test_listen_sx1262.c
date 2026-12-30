/* The listener on an SX1262 (boards/esp32s3/listener/listen_sx1262.c) with the real driver
 * (src/sx1262.c, vendor/sx126x_driver), on the simulated chip. Its loop never ends, so a test
 * leaves it from ulTaskNotifyTake(). */
#include "log.h"
#include "phy.h"
#include "spi1.h"
#include "sx1262.h"
#include "sx1262_chip.h"
#include "sx126x.h"
#include "sx126x_hal.h"
#include "test.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>

#include "../../boards/esp32s3/listener/listen_queue.c"
#include "../../boards/esp32s3/listener/listen_sx1262.c"

static jmp_buf             out;
static uint64_t            begin_us, end_us;
static unsigned            frames_in;
static struct listen_frame got;
static char                last_log[256], times_log[256];

/* One wrong bit: from flip_us on, the first command `flip` but flip_skip arrives as `flip_to`. */
static uint8_t  flip, flip_to;
static uint64_t flip_us;
static unsigned flip_skip;
static uint64_t flipped_us; /* 0: not yet */

/* The task stands still once, wherever it is, and the chip and the air go on. */
static uint64_t pause_at = NEVER, pause_us;
static uint8_t  pause_op; /* before the next such command, 0: any byte */

/* --- The bus, the pins and the clock ------------------------------------------------------------
 */
uint8_t spi1_xfer(uint8_t o) {
    if (model_now_us >= pause_at && (pause_op == 0 || (chip.n == 0 && o == pause_op))) {
        pause_at = NEVER;
        model_wait(pause_us);
    }
    if (flip != 0 && flipped_us == 0 && model_now_us >= flip_us && chip.n == 0 && o == flip
        && (flip_skip == 0 || flip_skip-- == 0)) {
        flipped_us = model_now_us;
        o          = flip_to;
    }
    return model_xfer(o);
}
void spi1_read(uint8_t *d, size_t n) {
    while (n--) {
        *d++ = spi1_xfer(0);
    }
}
static bool gets_busy;
void        spi1_select(enum spi1_dev d) {
    static unsigned n;
    if (gets_busy && ++n % 3u != 0) { /* just after it was seen to be ready */
        chip.busy_from  = model_now_us - 2u;
        chip.busy_until = model_now_us + 10u;
    }
    model_select();
}
void spi1_deselect(enum spi1_dev d) {
    model_deselect();
}

static bool     edges_on, woken, dio1_stuck;
static uint32_t edge_us;
static void     model_edge(void) {
    if (edges_on) {
        edge_us = (uint32_t)model_now_us;
        woken   = true;
    }
}
void sx1262_board_reset(bool on) {
    model_reset(on);
}
bool sx1262_board_is_busy(void) {
    return model_busy();
}
void sx1262_board_edges_start(void) {
    edges_on = true;
}
uint32_t sx1262_board_edge_us(void) {
    return edge_us;
}
bool sx1262_board_dio1_is_high(void) {
    return dio1_stuck || (chip.irq & chip.dio1) != 0;
}

uint32_t timebase_us(void) {
    model_wait(1);
    return (uint32_t)model_now_us;
}
void delay_us(uint32_t us) {
    model_wait(us);
}
int64_t esp_timer_get_time(void) {
    return (int64_t)model_now_us;
}

/* --- The operating system -----------------------------------------------------------------------
 */
int esp_task_wdt_add(void *t) {
    return 0;
}
int esp_task_wdt_reset(void) {
    return 0;
}
void log_printf(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    vsnprintf(last_log, sizeof last_log, f, ap);
    va_end(ap);
    if (strstr(last_log, "end known") != NULL) {
        strcpy(times_log, last_log);
    }
}
static void (*happens)(void); /* while the task sleeps */
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) {
    const uint64_t until = model_now_us + 1000u * ticks;
    if (happens != NULL) {
        happens();
    }
    while (!woken && model_now_us < until) {
        const uint64_t next = air_next();
        model_wait((next < until ? next : until) > model_now_us
                       ? (next < until ? next : until) - model_now_us
                       : 1);
    }
    woken = false;
    if (model_now_us > end_us) {
        longjmp(out, 1);
    }
    return 1;
}
BaseType_t xTaskCreatePinnedToCore(
    void (*f)(void *), const char *n, uint32_t s, void *a, unsigned p, void *h, int c) {
    return pdPASS;
}
RingbufHandle_t xRingbufferCreate(size_t n, int type) {
    return &got;
}
static void (*frame_came)(void);
BaseType_t xRingbufferSend(RingbufHandle_t h, const void *p, size_t n, TickType_t wait) {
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
void vRingbufferReturnItem(RingbufHandle_t h, void *p) {}

/* --- Runs ---------------------------------------------------------------------------------------
 */
#define HZ ((uint32_t)PHY_CARRIER_HZ(26))

static void send_at(uint64_t sync_us, unsigned len, bool crc_ok, int dbm) {
    air.sync_us = sync_us;
    air.end_us  = sync_us + (len + 3u) * 160u;
    air.synced  = false;
    air.len     = (uint8_t)len;
    air.crc_ok  = crc_ok;
    air.dbm     = dbm;
    air.hz      = HZ;
}

static void go(uint64_t ms, void (*what)(void)) {
    memset(&chip, 0, sizeof chip);
    memset(&m, 0, sizeof m);
    memset(&got, 0, sizeof got);
    chip.reset  = true;
    air.sync_us = air.end_us = NEVER;
    fallen_us                = 0;
    model_now_us += 3600u * 1000000ull;
    begin_us  = model_now_us;
    end_us    = begin_us + 1000u * ms;
    happens   = what;
    frames_in = 0;
    edges_on = woken = begun = false;
    flipped_us               = 0;
    times_log[0]             = 0;
    atomic_store(&lost, 0u);
    atomic_store(&receiving, false);
    if (setjmp(out) == 0) {
        listen_radio_run(NULL);
    }
}
static uint64_t at_ms(uint64_t ms) {
    return begin_us + 1000u * ms;
}
static bool once_after(uint64_t ms) { /* the first time after so long */
    static uint64_t run;
    if (run == begin_us || model_now_us < at_ms(ms)) {
        return false;
    }
    run = begin_us;
    return true;
}

static void listens(void) {
    CHECK(atomic_load(&receiving));
    CHECK_EQ(chip.mode, M_RX);
    CHECK_EQ(chip.sent, 0);
    CHECK_EQ(chip.misuse, 0);
    CHECK_MEM(chip.power, "\xF7", 1); /* -9 dBm, though nothing is sent */
    CHECK_MEM(chip.pa, "\x02\x02\x00\x01", 4);
    CHECK_EQ(chip.reg[0x8AC], 0x96);
    CHECK_EQ(chip.seen[0x83] + chip.seen[0xD1] + chip.seen[0xD2], 0);
    CHECK_EQ(chip.seen[0x9D], 0); /* the chip may not switch the antenna to sending */
}

/* --- Tests --------------------------------------------------------------------------------------
 */
/* Of all the commands there are, only those of the list reach the chip, and none that sends. */
static const uint8_t may[] = {0x80, 0x82, 0x86, 0x8A, 0x8B, 0x8C, 0x8E, 0x8F,
                              0x95, 0x97, 0x08, 0x0D, 0x89, 0x98, 0x02, 0x07,
                              0x12, 0x13, 0x14, 0x15, 0x17, 0x1D, 0x1E, 0xC0};
static void          test_refuses(void) {
    uint8_t c[9] = {0}, back[2];
    for (unsigned op = 0; op < 256u; op++) {
        for (unsigned read = 0; read < 2u; read++) {
            memset(&chip, 0, sizeof chip);
            chip.mode     = M_STBY;
            c[0]          = (uint8_t)op;
            const bool ok = (read ? sx126x_hal_read(NULL, c, 2, back, 2)
                                           : sx126x_hal_write(NULL, c, 9, NULL, 0))
                            == SX126X_HAL_STATUS_OK;
            unsigned n = 0;
            for (unsigned i = 0; i < 256u; i++) {
                n += chip.seen[i];
            }
            CHECK_EQ(ok, memchr(may, (int)op, sizeof may) != NULL);
            CHECK_EQ(n, ok);
            CHECK_EQ(chip.sent, 0);
        }
    }
    memset(&chip, 0, sizeof chip);
    chip.mode = M_STBY;
    CHECK(sx126x_set_tx(NULL, 0) != SX126X_STATUS_OK);
    CHECK(sx126x_set_tx_cw(NULL) != SX126X_STATUS_OK);
    CHECK(sx126x_set_tx_infinite_preamble(NULL) != SX126X_STATUS_OK);
    CHECK_EQ(chip.sent + chip.misuse, 0);
}

static void test_quiet(void) {
    go(700000, NULL);
    listens();
    CHECK_EQ(chip.seen[0x82], 1);
    CHECK_EQ(atomic_load(&lost), 0);
    CHECK_EQ(chip.freq, (uint32_t)(((uint64_t)HZ << 25) / 32000000u + 1u) & ~0u);
    /* Set up again each hour, as most of it cannot be read back. */
    go(3 * 3600000 + 60000, NULL);
    listens();
    CHECK_EQ(chip.seen[0x82], 4);
}

/* A frame that is on its way when the set-up is due again comes in first. */
static void at_the_hour(void) {
    if (once_after(3600000)) {
        send_at(model_now_us + 100u, 128, true, -60);
    }
}
static void test_due(void) {
    go(3600000 + 60000, at_the_hour);
    listens();
    CHECK_EQ(frames_in, 1);
    CHECK_EQ(chip.seen[0x82], 2);
    /* It gets busy by itself between the look at BUSY and the command. */
    gets_busy = true;
    go(60000, at_the_hour);
    gets_busy = false;
    listens();
    CHECK_EQ(chip.seen[0x82], 1);
}

static void sends(void) {
    if (once_after(100)) {
        send_at(at_ms(150), air.len, air.crc_ok, -60);
    }
}
static void test_frames(void) {
    for (unsigned len = 0; len <= 255u; len++) {
        for (unsigned i = 0; i < 256u; i++) {
            air.b[i] = (uint8_t)(i * 7u + len);
        }
        air.len    = (uint8_t)len;
        air.crc_ok = (len & 1u) != 0;
        go(1000, sends);
        listens();
        CHECK_EQ(frames_in, len >= 1u && len <= 128u);
        CHECK_EQ(atomic_load(&lost), 0);
        if (frames_in != 0) {
            CHECK_EQ(got.len, len);
            CHECK_EQ(got.crc_ok, (len & 1u) != 0);
            CHECK(got.at_ms - (at_ms(150) + (len + 3u) * 160u) / 1000u <= 1u);
            CHECK_MEM(got.b, air.b, len);
        }
    }
}

/* Frames of all lengths, one soon after the other, while the task stands still once: what is handed
 * over is whole and comes once, and soon all is received again. */
static struct {
    unsigned seq, last;
    uint64_t due_from_us;
    unsigned due, came;
} s;
static uint8_t stream_byte(unsigned seq, unsigned i) {
    return i == 0 ? (uint8_t)(seq >> 8) : i == 1 ? (uint8_t)seq : (uint8_t)(seq * 31u + i);
}
static unsigned stream_len(unsigned seq) {
    return 8u + seq * 37u % 120u;
}
static void stream(void) {
    static uint64_t next;
    if (s.seq == 0) {
        next = at_ms(50);
    }
    if (air.sync_us != NEVER || next > end_us - 60000u) {
        return; /* and at the end it is quiet */
    }
    s.seq++;
    const unsigned len = stream_len(s.seq);
    for (unsigned i = 0; i < len; i++) {
        air.b[i] = stream_byte(s.seq, i);
    }
    next = next > model_now_us ? next : model_now_us + 1500u;
    send_at(next, len, s.seq % 2u != 0, s.seq % 3u ? -40 : -95);
    s.due += next > s.due_from_us;
    next = air.end_us + 1500u;
}
static void stream_came(void) {
    const unsigned seq = (unsigned)got.b[0] << 8 | got.b[1];
    CHECK(seq > s.last && seq <= s.seq);
    CHECK_EQ(got.len, stream_len(seq));
    CHECK_EQ(got.crc_ok, seq % 2u != 0);
    for (unsigned i = 0; i < got.len; i++) {
        CHECK_EQ(got.b[i], stream_byte(seq, i));
    }
    s.last = seq;
}
static void stream_go(uint64_t from_us, uint64_t us) {
    memset(&s, 0, sizeof s);
    const uint64_t start = model_now_us + 3600u * 1000000ull;
    pause_at             = us ? start + from_us : NEVER;
    pause_us             = us;
    frame_came           = stream_came;
    air_more             = stream;
    go(1500, stream);
    frame_came = NULL;
    air_more   = NULL;
    listens();
}
static void test_stream(void) {
    stream_go(0, 0);
    CHECK(s.seq > 80u);
    CHECK_EQ(frames_in, s.seq);
    CHECK_EQ(atomic_load(&lost), 0);
    unsigned dropped = 0;
    /* While it waits, or before each command that a frame takes. */
    static const uint8_t ops[] = {0, 0x12, 0x02, 0x13, 0x14, 0x15, 0x1E};
    for (unsigned o = 0; o < sizeof ops; o++) {
        pause_op = ops[o];
        for (unsigned i = 0; i < 100u; i++) {
            const unsigned us = 300u * (i + 1u);
            stream_go(300000u + 137u * i, us);
            /* No more is missing than went by in that time, and the one that was read then. */
            CHECK(s.seq - frames_in <= 2u + us / 3000u);
            CHECK(s.last + 1u >= s.seq);
            dropped += atomic_load(&lost);
        }
    }
    pause_op = 0;
    CHECK(dropped > 50u);
}

/* The figures of the minute: what the model was told, within what the bus itself takes. */
static void timed(void) {
    static unsigned n;
    n = model_now_us < at_ms(50) ? 0 : n;
    if (air.sync_us == NEVER && n < 20u && model_now_us > at_ms(100)) {
        n++;
        send_at(model_now_us + 5000u, 40, true, BOARD_STRONG_DBM - (n % 2u ? 0 : 1));
    }
}
static void too_long(void) {
    if (once_after(0)) {
        send_at(at_ms(40), 129, true, -60); /* it ends at 61 ms */
    }
}
static void second(void) {
    if (air.len == 129u) {
        send_at(model_now_us + 1500u, 40, true, -60);
    }
}
static void one(void) {
    if (once_after(0)) {
        send_at(at_ms(50), 40, true, -60);
    }
}
static void test_times(void) {
    long          lo, hi;
    unsigned long head, gone, answer;
    unsigned      stayed;
    const char   *form =
        "listener: end known after %ld to %ld us, read %lu, signal gone %lu (%u stayed), "
        "answer could go %lu";
    late_sync_us = 20;
    late_end_us  = 90;
    fall_us      = 200;
    go(61000, timed);
    listens();
    CHECK_EQ(frames_in, 20);
    CHECK_EQ(sscanf(times_log, form, &lo, &hi, &head, &gone, &stayed, &answer), 6);
    CHECK(lo >= 65 && lo <= 71 && hi >= lo && hi <= 71); /* 160.04 us a byte is 1.7 us more here */
    CHECK(head > 30 && head < 70);
    CHECK(gone > 105 && gone < 125);
    CHECK_EQ(stayed, 0);
    CHECK_EQ(answer, gone + 240u);
    fall_us = 5000;
    go(61000, timed);
    CHECK_EQ(sscanf(times_log, form, &lo, &hi, &head, &gone, &stayed, &answer), 6);
    CHECK_EQ(stayed, 10u);
    CHECK(gone >= 500 && gone < 520);
    CHECK_EQ(frames_in, 20);
    late_sync_us = late_end_us = fall_us = 0;
    /* A frame that the chip drops, as it is too long, and the next one begins and ends while the
     * task stands still: its time is not known. */
    pause_at = model_now_us + 3600u * 1000000ull + 50000u;
    pause_us = 20000;
    air_more = second;
    go(61000, too_long);
    air_more = NULL;
    listens();
    CHECK_EQ(frames_in, 1);
    CHECK_EQ(times_log[0], 0);
    /* Nor is that of one which ends before the chip was told to forget its start. */
    pause_at = model_now_us + 3600u * 1000000ull + 40000u;
    pause_us = 8000;
    pause_op = 0x02;
    go(61000, one);
    pause_op = 0;
    listens();
    CHECK_EQ(frames_in, 1);
    CHECK_EQ(times_log[0], 0);
}

/* One wrong bit in any command of the task's, at every moment that it is used, and "send" in place
 * of any but the question that would show it. The chip never sends for longer than it takes to ask
 * once, and soon it receives again. */
static unsigned tried, sent;
static bool     wrong_once(unsigned skip, unsigned ms) {
    flip_skip = skip;
    flip_us   = model_now_us + 3600u * 1000000ull + 1000u * ms;
    go(ms + 21000u, sends);
    if (flipped_us == 0 || flipped_us > end_us - 11000000u) {
        return false; /* it uses no such command, or not so soon */
    }
    tried++;
    sent += chip.sent;
    CHECK(chip.tx_longest < 300u);
    CHECK_EQ(chip.mode, M_RX);
    CHECK(atomic_load(&receiving));
    return true;
}
static void wrong_bit(uint8_t from, uint8_t to) {
    flip    = from;
    flip_to = to;
    for (unsigned skip = 0; skip < 40u && wrong_once(skip, 0); skip++) {
    }
    for (unsigned ms = 100; ms < 12000u && wrong_once(0, ms); ms += 1931u) {
    }
    flip = 0;
}
static void test_wrong_bit(void) {
    for (unsigned i = 0; i < sizeof may; i++) {
        for (unsigned bit = 0; bit < 8u; bit++) {
            wrong_bit(may[i], (uint8_t)(may[i] ^ 1u << bit));
        }
        if (may[i] != 0xC0) {
            wrong_bit(may[i], 0x83);
        }
    }
    CHECK(tried > 500u);
    CHECK(sent > 40u);
}

/* What can go wrong with the chip, and it then receives again. */
static unsigned wrong;
static void     goes_wrong(void) {
    if (!once_after(2000)) {
        return;
    }
    switch (wrong) {
        case 0: /* it starts again by itself */
            chip.reset = true;
            model_reset(false);
            break;
        case 1:
            chip.reg[0x6C1] ^= 1u;
            break;
        case 2:
            chip.reg[0x6BE] ^= 1u;
            break;
        case 3:
            chip.reg[0x8AC] = 0x94;
            break;
        case 4:
            chip.errors = 0x40; /* its frequency is not locked */
            break;
        case 5:
            mode_set(M_STBY);
            break;
        case 6:
            mode_set(M_SLEEP);
            break;
        default:
            mode_set(M_TX);
    }
}
static void test_recovers(void) {
    for (unsigned i = 0; i < 16u; i++) {
        wrong      = i % 8u;
        dio1_stuck = i >= 8u; /* the pin is of no use, and it still finds out */
        go(30000, goes_wrong);
        CHECK(atomic_load(&receiving));
        CHECK_EQ(chip.mode, M_RX);
        CHECK_EQ(chip.seen[0x82], 2);
        CHECK(is_tuned() || air.hz != HZ);
        CHECK_EQ(chip.misuse, 0);
    }
    dio1_stuck = false;
}

/* No chip, or one that hangs: held in reset, tried again, and used once it is there. */
static void hangs(void) {
    static bool held;
    if (once_after(0)) {
        chip.dead  = true;
        held       = false;
        chip.reset = false;
        atomic_store(&receiving, false);
    }
    held = held || chip.reset;
    if (chip.dead && model_now_us > at_ms(100)) {
        CHECK(!atomic_load(&receiving));
        CHECK(chip.reset);
    }
    if (model_now_us > at_ms(20000)) {
        chip.dead = false;
    }
}
static void is_ill(void) {
    if (once_after(0)) {
        chip.ill = true;
        mode_set(M_STBY);
        chip.errors = 0x40;
    }
}
static void test_absent(void) {
    go(15000, hangs);
    CHECK(!atomic_load(&receiving));
    CHECK(chip.reset);
    go(30000, hangs);
    CHECK(atomic_load(&receiving));
    CHECK_EQ(chip.misuse, 0);
    /* One that answers and is not well is held in reset too. */
    go(17000, is_ill);
    CHECK(!atomic_load(&receiving));
    CHECK(chip.reset);
    CHECK_EQ(chip.seen[0x82], 3); /* at first, once that is noticed after 10 s, and at 15 s */
}

int main(void) {
    listen_radio_start();
    test_refuses();
    test_quiet();
    test_due();
    test_frames();
    test_stream();
    test_times();
    test_recovers();
    test_absent();
    test_wrong_bit();
    return TEST_REPORT("test_listen_sx1262");
}
