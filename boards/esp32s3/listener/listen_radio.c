/* The listener's receiver (listener.h). It uses the shared driver and its set-up, on another
 * channel, and none of the code that answers, pairs or wakes devices: that is the radio's task
 * (src/radio.c), which is not started. Nothing here calls a function that sends.
 *
 * The interrupts stay off, as nothing has a deadline: the chip's buffer holds 10 ms, and this task
 * looks each ms.
 *
 * One wrong bit on the wires can make "send" of a command that is allowed (src/radio.c, "TX-state
 * watch"). So tx_watch(), which stops the chip and restarts the board then, follows every use of
 * the chip at once, and the power is set to the lowest there is. */
#include "listener.h"

#include "cc110l.h"
#include "log.h"
#include "radio.h"
#include "radio_cc110l.h"
#include "radio_internal.h"
#include "radio_pins.h"
#include "spi1.h"

#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdatomic.h>
#include <string.h>

#if RADIO_TX_ALLOWED
#error "the listener is for images that cannot send"
#endif

#define CHANNEL     CONFIG_BRIDGE_LISTEN_CHANNEL
#define STACK_BYTES 6144u
#define PRIORITY    (configMAX_PRIORITIES - 3) /* as the radio's own */
#ifdef CONFIG_SPIRAM
#define QUEUE_BYTES (64u * 1024u) /* some seconds, while a page or the flash is busy */
#else
#define QUEUE_BYTES (16u * 1024u) /* about 100 frames: Wi-Fi needs the rest of the memory */
#endif
#define LOOK_MS   20u   /* for a frame that began and ended between two looks */
#define STALE_MS  40u   /* a frame takes 21 at most */
#define STUCK_MS  1000u /* no traffic keeps the pin high for so long */
#define WATCH_MS  100u  /* while it does not receive */
#define PA_LOWEST 0x03u /* -30 dBm (cc110l.txt, Table 5-15); nothing is ever sent */
#define CHECK_MS  10000u
#define RETRY_MS  5000u
#define REGS      (CC_MCSM0 + 1u) /* those that the chip never changes itself */

static RingbufHandle_t queue;
static atomic_uint     lost;
static atomic_bool     receiving;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- The chip ----------------------------------------------------------------- */
static uint8_t regs[REGS]; /* as they read once it listens */

static bool idle(void) {
    return cc110l_strobe(CC_SIDLE, NULL) && wait_marcstate(CC_MARC_IDLE, 1000);
}
static bool receive_on(void) {
    return cc110l_strobe(CC_SFRX, NULL) && cc110l_strobe(CC_SRX, NULL)
           && wait_marcstate(CC_MARC_RX, 2000);
}
/* False if the chip does not answer. One that did not lock receives nothing either. */
static bool calibrate(void) {
    uint8_t  fscal[3];
    unsigned tries;
    return cc110l_calibrate(fscal, &tries) == CC_CAL_LOCKED;
}

static bool chip_start(void) {
    bool ok = radio_configure();
    gdo_irq_enable(false);
    ok = ok && cc110l_set_pa(PA_LOWEST) && idle() && cc110l_write_reg(CC_CHANNR, CHANNEL)
         && calibrate() && cc110l_read_burst(0, regs, sizeof regs) && regs[CC_CHANNR] == CHANNEL
         && receive_on();
    ok = tx_watch() && ok;
    if (ok) {
        LOG("listener: receives on channel %u, and has no way to send", (unsigned)CHANNEL);
    } else {
        (void)cc110l_strobe(CC_SIDLE, NULL);
        (void)tx_watch();
        LOG("listener: the radio does not work, trying again");
    }
    atomic_store(&receiving, ok);
    return ok;
}

static bool chip_is_well(void) {
    uint8_t back[REGS];
    return tx_watch() && cc110l_read_burst(0, back, sizeof back)
           && memcmp(back, regs, sizeof back) == 0 && wait_marcstate(CC_MARC_RX, 2000);
}

/* --- Frames ------------------------------------------------------------------- */
static struct {
    uint8_t  b[RX_BUF_MAX]; /* length, frame, and two bytes of the chip */
    unsigned got;
    uint32_t since_ms;
} in;

/* The loop then looks for a wrong "send" in the same pass, and starts the chip again. */
static void broken(void) {
    atomic_store(&receiving, false);
}

static void flush(void) {
    in.got = 0;
    if (!idle() || !receive_on()) {
        broken();
    }
}

static void hand_over(void) {
    struct listen_frame f = {.at_ms = now_ms(), .crc_ok = (in.b[in.b[0] + 2u] & 0x80u) != 0};
    f.len                 = in.b[0] < sizeof f.b ? in.b[0] : (uint8_t)sizeof f.b;
    memcpy(f.b, in.b + 1, f.len);
    if (xRingbufferSend(queue, &f, offsetof(struct listen_frame, b) + f.len, 0) != pdTRUE) {
        atomic_fetch_add(&lost, 1u);
    }
}

/* What the chip has. Never its last byte while a frame still arrives: one that is read as the next
 * is written comes twice (cc110l.txt:2593-2597; as rx_pump(), src/radio_cc110l_rx.c). */
static void take(void) {
    if (in.got != 0 && now_ms() - in.since_ms > STALE_MS) {
        atomic_fetch_add(&lost, 1u);
        flush();
        return;
    }
    for (unsigned guard = 0; guard < 16u; guard++) {
        uint8_t rb;
        if (!cc110l_read_status_stable(CC_RXBYTES, &rb)) {
            return;
        }
        /* More than 64 is a full buffer too: after a frame of 66 or 67 bytes the chip hangs with 65
         * and without the flag, until it is flushed (TI's errata swrz037, 4.1). */
        const unsigned n = rb & CC_RXBYTES_NUM;
        if ((rb & CC_RXBYTES_OVERFLOW) || n > CC_FIFO_SIZE) {
            atomic_fetch_add(&lost, 1u);
            flush();
            return;
        }
        const unsigned left = in.got == 0 ? 1u : in.b[0] + 3u - in.got;
        unsigned       take = 0;
        if (n >= left && (in.got != 0 || n > 1u)) {
            take = left;
        } else if (n > 1u) {
            take = n - 1u;
        }
        if (take == 0 || !cc110l_read_rxfifo(in.b + in.got, take)) {
            return;
        }
        if (in.got == 0) {
            in.since_ms = now_ms();
            if (in.b[0] == 0 || in.b[0] > PKTLEN_MAX) {
                flush();
                return;
            }
        }
        in.got += take;
        if (in.got == in.b[0] + 3u) {
            hand_over();
            in.got = 0;
        }
    }
}

static void run(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    gdo_irq_setup();
    bool     failed = !chip_start();
    uint32_t looked = now_ms(), checked = looked, calibrated = looked, low = looked;
    bool     was_high = false;
    for (;;) {
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        vTaskDelay(1);
        const uint32_t now = now_ms();
        if (!atomic_load(&receiving)) {
            if (!failed || now - checked >= RETRY_MS) { /* at once after it worked */
                in.got = 0;
                failed = !chip_start();
                looked = checked = calibrated = low = now_ms();
            } else if (now - looked >= WATCH_MS) {
                looked = now;
                (void)tx_watch();
            }
            continue;
        }
        /* The pin is high while a frame arrives. Without one the bus is quiet, as its edges
         * disturb the receiver. */
        const bool high = radio_gdo0_is_high();
        low             = high ? low : now;
        bool used       = high || was_high || in.got != 0 || now - looked >= LOOK_MS;
        if (used) {
            looked = now;
            take();
        }
        was_high = high;
        if (in.got == 0 && (!high || now - low >= STUCK_MS)) {
            if (now - calibrated >= RECAL_PERIOD_MS) {
                calibrated = now;
                used       = true;
                if (!idle() || !calibrate() || !receive_on()) {
                    broken();
                }
            } else if (now - checked >= CHECK_MS) {
                checked = now;
                used    = true;
                if (!chip_is_well()) {
                    broken();
                    LOG("listener: the radio lost its settings");
                }
            }
        }
        if (used && !tx_watch()) {
            atomic_store(&receiving, false);
        }
    }
}

void listen_radio_start(void) {
    queue = xRingbufferCreate(QUEUE_BYTES, RINGBUF_TYPE_NOSPLIT);
    configASSERT(queue != NULL);
    BaseType_t ok =
        xTaskCreatePinnedToCore(run, "listener", STACK_BYTES, NULL, PRIORITY, NULL, RADIO_CORE);
    configASSERT(ok == pdPASS);
}

bool listen_radio_is_receiving(void) {
    return atomic_load(&receiving);
}
uint32_t listen_radio_lost_get(void) {
    return atomic_load(&lost);
}

bool listen_radio_take(struct listen_frame *out) {
    size_t n;
    void  *p = xRingbufferReceive(queue, &n, 0);
    if (p == NULL) {
        return false;
    }
    memcpy(out, p, n);
    vRingbufferReturnItem(queue, p);
    return true;
}
