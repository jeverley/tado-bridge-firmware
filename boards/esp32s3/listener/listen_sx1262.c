/* The listener's receiver on an SX1262 (listener.h, src/sx1262.h). The chip hands over whole
 * frames, and has no way to send.
 *
 * It also measures what docs/sx1262.md, "Steps", asks for before anything may send: how soon after
 * a frame an answer could go. Once a minute the log has the figures. */
#include "listener.h"

#include "log.h"
#include "phy.h"
#include "sx1262.h"
#include "timebase.h"

#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <string.h>

#define CHANNEL   CONFIG_BRIDGE_LISTEN_CHANNEL
#define LOOK_MS   20u /* the longest sleep without a frame */
#define CHECK_MS  10000u
#define RETRY_MS  5000u
#define MINUTE_MS 60000u
#define AIR_US    25000u /* no frame takes longer */
/* Most settings cannot be read back, so they are all made again now and then. */
#define RENEW_MS 3600000u

static bool     begun; /* a frame began, at begun_us */
static uint32_t begun_us;

/* --- The measurements ----------------------------------------------------------------------- */
#define HEAD_BYTES 16u /* what an answer needs of a frame */
/* From here on frames should be without errors. About -70 at the antenna, as the board's amplifier
 * adds about 20 (docs/sx1262.md, "Hardware"). */
#define STRONG_DBM  (-50)
#define FALL_DB     10 /* the signal is gone once it reads so much less */
#define FALL_MAX_US 500u
#define LISTEN_US   240u /* before an answer, as the IB01 (ACK_CCA_LISTEN_US, src/cc110l.c) */

static struct {
    unsigned frames, damaged, strong, strong_damaged, timed, stayed;
    int32_t  report_min, report_max; /* from a frame's end until the board knew, us */
    uint32_t head_max;               /* from there until its first bytes were read */
    uint32_t fall_max;               /* and until the signal read as gone */
    uint32_t answer_max;             /* and until an answer could go */
} m;

/* `end` is when the board knew that the frame had ended, `head` when its first bytes were read. */
static void measure(const struct sx1262_frame *f, bool timed, uint32_t end, uint32_t head) {
    const bool strong = f->dbm >= STRONG_DBM;
    m.frames++;
    m.damaged += !f->crc_ok;
    m.strong += strong;
    m.strong_damaged += strong && !f->crc_ok;
    if (!timed || !f->crc_ok) {
        return; /* of a damaged one the length may be wrong */
    }
    /* From the sync word's end: length, frame, checksum. The chip's report of the sync word is late
     * as well, so this is what the second report is later than the first. */
    const uint32_t length = (1u + f->len + 2u) * 8000000u / PHY_BAUD;
    const int32_t  report = (int32_t)(end - begun_us - length);
    m.report_min          = m.timed == 0 || report < m.report_min ? report : m.report_min;
    m.report_max          = m.timed == 0 || report > m.report_max ? report : m.report_max;
    m.timed++;
    uint32_t ready = head - end;
    m.head_max     = ready > m.head_max ? ready : m.head_max;
    if (strong) {
        int16_t  now;
        uint32_t us;
        bool     gone;
        do {
            gone = sx1262_signal_get(&now) && now <= f->dbm - FALL_DB;
            us   = timebase_us() - end;
        } while (!gone && us < FALL_MAX_US);
        m.stayed += !gone;
        m.fall_max = us > m.fall_max ? us : m.fall_max;
        ready      = us > ready ? us : ready;
    }
    m.answer_max = ready + LISTEN_US > m.answer_max ? ready + LISTEN_US : m.answer_max;
}

static void report(void) {
    if (m.frames != 0) {
        LOG("listener: %u frames, %u damaged; above %d dBm %u, %u damaged",
            m.frames,
            m.damaged,
            STRONG_DBM,
            m.strong,
            m.strong_damaged);
    }
    if (m.timed != 0) {
        LOG("listener: end known after %ld to %ld us, read %lu, signal gone %lu (%u stayed), "
            "answer could go %lu",
            (long)m.report_min,
            (long)m.report_max,
            (unsigned long)m.head_max,
            (unsigned long)m.fall_max,
            m.stayed,
            (unsigned long)m.answer_max);
    }
    memset(&m, 0, sizeof m);
}

/* --- The chip --------------------------------------------------------------------------------- */
static bool chip_start(void) {
    uint32_t set = 0, back = 0;
    bool     ok = sx1262_start((uint32_t)PHY_CARRIER_HZ(CHANNEL));
    begun       = false;
    if (ok) {
        const bool known = sx1262_frequency_get(&set, &back);
        ok               = sx1262_is_receiving();
        if (known) {
            LOG("listener: frequency set to %08lx, reads back %08lx",
                (unsigned long)set,
                (unsigned long)back);
        }
    }
    if (ok) {
        LOG("listener: receives on channel %u, and has no way to send", (unsigned)CHANNEL);
    } else {
        LOG("listener: the radio does not work, trying again");
    }
    listen_radio_receiving_set(ok);
    return ok;
}

/* DIO1 is high: a frame began, or is in. False if the chip does not answer. */
static bool take(void) {
    static uint32_t     last_edge;
    static uint8_t      b[MAC_FRAME_MAX + 1u];
    struct sx1262_frame f;
    uint16_t            events, newer;
    const uint32_t      edge = sx1262_board_edge_us();
    const uint32_t      last = last_edge;
    last_edge                = edge;
    if (!sx1262_events_take(&events)) {
        return false;
    }
    if (!(events & SX1262_FRAME)) {
        if (events & SX1262_SYNC) {
            begun    = edge != last; /* the same: DIO1 never fell, so the time is not this one's */
            begun_us = edge;
        }
        return true;
    }
    const bool timed = begun && edge != last && !(events & SX1262_SYNC);
    begun            = false;
    if (!sx1262_frame_get(&f)) {
        return false;
    }
    if (f.len == 0 || f.len > sizeof b) {
        return true; /* no frame of tado's */
    }
    const unsigned head = f.len < HEAD_BYTES ? f.len : HEAD_BYTES;
    if (!sx1262_frame_read(&f, 0, b, head)) {
        return false;
    }
    measure(&f, timed, edge, timebase_us());
    if (!sx1262_frame_read(&f, head, b + head, f.len - head) || !sx1262_events_get(&newer)) {
        return false;
    }
    if (newer & SX1262_FRAME) {
        listen_radio_lost_add(); /* this task was late: which one was read is not certain */
        return true;
    }
    listen_radio_put(b, f.len, f.crc_ok);
    return true;
}

void listen_radio_run(void *arg) {
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    sx1262_board_edges_start();
    bool     failed  = !chip_start();
    uint32_t started = listen_radio_ms(), checked = started, minute = started;
    for (;;) {
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LOOK_MS));
        const uint32_t now = listen_radio_ms();
        if (now - minute >= MINUTE_MS) {
            minute = now;
            report();
        }
        if (!listen_radio_is_receiving()) {
            if (!failed || now - started >= RETRY_MS) { /* at once after it worked */
                failed  = !chip_start();
                started = checked = listen_radio_ms();
            }
            continue;
        }
        bool used = sx1262_board_dio1_is_high();
        bool ok   = !used || take();
        /* Not while a frame is on its way. */
        if (ok && !(begun && timebase_us() - begun_us < AIR_US)) {
            if (now - started >= RENEW_MS) {
                used = true;
                ok   = false;
            } else if (now - checked >= CHECK_MS) {
                checked = now;
                used    = true;
                ok      = sx1262_is_well();
                if (!ok) {
                    LOG("listener: the radio lost its settings");
                }
            }
        }
        if (used && !(sx1262_is_receiving() && ok)) {
            listen_radio_receiving_set(false);
        }
    }
}
