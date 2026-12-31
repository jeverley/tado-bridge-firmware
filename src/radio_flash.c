/* Radio task, flash work and update operations: the flash check at boot
 * and on request (#10), the factory reset (P6), the update's flash
 * operations handed over by the update task (#24), the config ETag record
 * (#59, src/server/etag.h), and serving the receiver from inside flash work
 * (#22, src/mx25r.h "Radio port"). The radio task owns SPI1, which the flash
 * shares with the radio. This file is the IB01's: another board has its own
 * with the same functions. Part of the radio task (src/radio.c); the state it
 * shares, src/radio_internal.h. */
#include "radio.h"

#include "radio_cc110l.h"
#include "radio_internal.h"

#include "cc110l.h"
#include "fwupd.h"
#include "handoff.h"
#include "identity.h"
#include "log.h"
#include "mx25r.h"
#include "network.h"
#include "server/etag.h"
#include "server/server_cfg.h"
#include "watchdog.h"

#if BRIDGE_MODEL
#include "bridge_network.h"
#include "local_protocol.h"
#else
#include "bridge_protocol_storage.h"
#endif

#include "FreeRTOS.h"
#include "task.h"

#include <libopencm3/cm3/scb.h>

#include <stdbool.h>
#include <stdint.h>

#include "radio_pins.h"

/* --- Flash on the shared bus (#10) ----------------------------------------- */
/* Wake the chip, wait for a program or erase still running (an MCU reset
 * does not stop it, and the array reads garbage meanwhile), then check the
 * JEDEC ID. True if the flash may be read: otherwise no record is read. */
bool flash_boot(void) {
    (void)mx25r_wake(); /* its ID check fails while WIP = 1; checked below */
    bool     idle = mx25r_wait_idle();
    uint32_t id   = 0;
    uint8_t  sr   = 0;
    if (idle) {
        id = mx25r_read_id();
        sr = mx25r_read_status();
    }
    bool ok = idle && id == MX25R_JEDEC_ID;
    LOG("flash: JEDEC ID %06lx%s, status register %02x%s",
        (unsigned long)id,
        id == MX25R_JEDEC_ID ? " (MX25R1635F)" : " (UNEXPECTED, want c22815)",
        sr,
        ok     ? ""
        : idle ? " (read failed): flash not used"
               : " (still busy after 480 ms): flash not used");
    return ok;
}

void flash_check(void) {
    bool     in_frame = radio_rx.assembling || radio_on_air();
    uint32_t id       = mx25r_read_id();
    if (id == MX25R_JEDEC_ID) {
        COUNT(flash_ok);
    } else {
        COUNT(flash_bad);
        LOG("flash: JEDEC ID mismatch: %06lx", (unsigned long)id);
    }
    if (in_frame) {
        COUNT(flash_in_frame);
    }
}

/* The update's flash operations (#24, src/fwupd.h): one at a time, posted
 * by the update task through src/handoff.c, run by this task's loop as
 * flash work (update_op_run() below). The hand-over has a time limit
 * (#24 review M1): an operation this task has not claimed after
 * RADIO_UPDATE_OP_WAIT_MS (src/radio.h, 10 s) is withdrawn and never runs,
 * so the update task never waits for ever on a loop that does not run
 * (radio_configure() failing, src/radio.c). The limit is well above the longest
 * wait in normal operation: the transaction in flight (at most a 1 s wait
 * for its sample, a 1 s train and the ACK window, docs/boards/ib01/design.md "Flash
 * work and the coordinator") plus one store write before the operation.
 * src/fwupd_task.c writes the 10 s out in a log line. */

static TaskHandle_t volatile upd_task;

uint32_t handoff_port_ms(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

void handoff_port_wake(void) {
    xTaskNotify(radio_self, NOTE_UPDATE, eSetBits);
}

void handoff_port_sleep(uint32_t ms) {
    /* Any notification wakes it (a block handed over meanwhile, too):
     * handoff_run() looks at done and the clock. */
    (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms));
}

bool radio_update_op(struct fwupd_op *op) {
    TickType_t t0 = xTaskGetTickCount();
    while (radio_self == NULL) {
        /* The radio task has not started yet: it sets radio_self first thing. */
        if (xTaskGetTickCount() - t0 >= pdMS_TO_TICKS(RADIO_UPDATE_OP_WAIT_MS)) {
            op->ok   = false;
            op->done = false;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    upd_task = xTaskGetCurrentTaskHandle();
    return handoff_run(op, RADIO_UPDATE_OP_WAIT_MS);
}

/* Factory reset (P6, docs/boards/ib01/design.md "Lifecycle"): erase the network record
 * and the counter log, keep the identity, restart. With the bridge framework
 * the zones and all that belongs to them go first (bridge/storage/snapshot.h),
 * and with no server the zones' schedules (34 sectors, about 2 s if all were
 * used and 8 s at worst; with what a local protocol keeps 66 sectors, 4 s and
 * 16 s). At a quiet moment; the network's erases (four
 * sectors, up to about 1 s) receive frames meanwhile (#22), which, without a
 * key, are not acknowledged. The restart makes the next
 * boot read what the flash holds: no network after a complete reset
 * ("network: no network record"), or whatever survived a failed one. */
#define FACTORY_LOG_MS 200u /* time for the debugger to read the last RTT lines */

#if BRIDGE_MODEL
/* How long the net task has to clear the local protocol's keys before the
 * radio task does it: the net task looks at every pass of its loop. */
#define BRIDGE_RESET_WAIT_MS 1000u

/* The local protocol's keys and pairings go (src/local_protocol.h). With
 * everything, the zones, their schedules, the time zone and what was learned
 * about the devices go too. */
static bool bridge_clear(bool everything) {
    LOG("reset: clearing the local protocol's pairings%s",
        everything ? ", the zones and what was learned about the devices" : "");
    local_protocol_reset_request(everything);
    for (unsigned waited = 0; !bridge_kvs_reset_is_applied() && waited < BRIDGE_RESET_WAIT_MS;
         waited += 10u) {
        vTaskDelay(pdMS_TO_TICKS(10));
        watchdog_checkin(WDG_RADIO);
    }
    return bridge_reset(everything, xTaskGetTickCount());
}
#endif

#if HOMEKIT || MATTER
#define LOCAL_NAME (HOMEKIT ? "HomeKit" : "Matter")
void local_reset(void) {
    if (!flash_ready) {
        LOG("%s reset: flash not ready at boot: nothing erased", LOCAL_NAME);
        return;
    }
    bool ok = bridge_clear(false);
    LOG("%s reset: %s; restarting",
        LOCAL_NAME,
        ok ? "done" : "FAILED (the record was not rewritten); hold the button again");
    vTaskDelay(pdMS_TO_TICKS(FACTORY_LOG_MS));
    scb_reset_system();
}
#endif

void factory_reset(void) {
    if (!flash_ready) {
        LOG("factory reset: flash not ready at boot: nothing erased");
        return;
    }
    LOG("factory reset: erasing the network, the counter log, the device list and the keys of "
        "apps; the identity stays");
    bool ok = true;
    /* The network last: after a power cut before it the devices are still
     * paired, and holding the button again finishes the reset. */
#if BRIDGE_MODEL
    ok = bridge_clear(true);
#else
    /* An earlier image may have had a local protocol: its keys go too. */
    ok = bridge_protocol_storage_erase();
#endif
    ok = network_factory_reset() && ok;
    LOG("factory reset: %s; restarting",
        ok ? "done" : "FAILED (an erase failed or did not read back blank); hold the button again");
    vTaskDelay(pdMS_TO_TICKS(FACTORY_LOG_MS));
    scb_reset_system(); /* SYSRESETREQ, rm0383.txt:4551-4559 */
}

/* One update operation (#24), at flash_quiet() with the coordinator held,
 * like the store's writes (#22): the driver serves the receiver throughout,
 * so Enhanced ACKs and beacon answers go on; the coordinator starts nothing
 * until the operation is over (at most one sector erase with its blank
 * check, about 250 ms, or one boot-state write). Between two operations
 * the loop runs csl_step() before the update task (lower priority) can
 * post the next one, so the coordinator gets a transaction in between
 * (tests/host/test_csl.c, test_update_windows_under_traffic()). */
static void update_op_run(void) {
    struct fwupd_op *op = handoff_claim();
    if (op == NULL) {
        return; /* withdrawn by the update task a moment ago (src/handoff.h) */
    }
    op->identity = identity_state() == IDENTITY_OK;
    if (op->kind == FWUPD_OP_RESTART) {
        /* The update task asked: an update was written (PENDING), or the
         * candidate under test was not confirmed in time. At a quiet
         * moment, so no flash write is cut; the bootloader takes over. */
        LOG("update: restarting into the bootloader");
        vTaskDelay(pdMS_TO_TICKS(FACTORY_LOG_MS));
        scb_reset_system(); /* SYSRESETREQ, rm0383.txt:4551-4559 */
    }
    if (flash_ready) {
        (void)fwupd_op_run(op); /* selects its writable area and the default again */
    } else {
        op->ok = false; /* the flash did not answer at boot: nothing is touched */
    }
    handoff_finish(op); /* op->done last: the update task may return at once */
    xTaskNotifyGive(upd_task);
}

/* The config ETag record (#59): loaded at boot, written at a quiet moment
 * when the net task has a value the flash does not hold yet (src/server/etag.h).
 * Only the ETag's length is logged: the bytes are the server's, and the
 * length is enough to follow the record. A write is one sector erase and
 * one record program, as a network record's (#22: the receiver is served
 * throughout, the coordinator held). */
static void etag_flash_boot(bool flash_ok) {
    struct etag_boot_info i;
    etag_boot(flash_ok, &i);
    if (!i.flash) {
        LOG("etag: flash not ready: config ETag kept in RAM only, from none");
    } else if (i.found) {
        LOG("etag: record seq %lu: %s%u bytes",
            (unsigned long)i.seq,
            i.len ? "config ETag of " : "no config ETag (cleared), ",
            (unsigned)i.len);
    } else {
        LOG("etag: no config ETag record at 0x108000/0x109000: no ETag until a config arrives");
    }
}

static void etag_flash_run(uint32_t now_ms) {
    uint8_t          len = 0;
    uint32_t         seq = 0;
    enum etag_run_rc rc  = etag_run(now_ms, &len, &seq);
    if (rc == ETAG_RUN_WRITTEN) {
        LOG("etag: record seq %lu written: %s%u bytes",
            (unsigned long)seq,
            len ? "config ETag of " : "config ETag cleared, ",
            (unsigned)len);
    } else if (rc == ETAG_RUN_FAILED) {
        LOG("etag: record write FAILED (config ETag of %u bytes); retry in %u s",
            (unsigned)len,
            ETAG_WRITE_GAP_MS / 1000u);
    }
}

/* --- The records of the IB01 alone ------------------------------------------- */
void flash_records_boot(bool flash_ok) {
    /* The server record (#93): before identity_boot() publishes its
     * verdict, which the net task and the session wait for, so both see
     * this one too (server/server_cfg.h). */
    server_cfg_boot(flash_ok);
    /* Before the session's first GET d/<IB>/config (#59), which waits for
     * etag_ready(). */
    etag_flash_boot(flash_ok);
#if BRIDGE_MODEL
    /* The net task waits for it (bridge_kvs_is_ready()). */
    bridge_flash_boot(flash_ok);
#endif
}

bool flash_records_due(uint32_t now_ms) {
#if BRIDGE_MODEL
    if (bridge_flash_is_due(now_ms)) {
        return true;
    }
#endif
    return handoff_pending() || etag_due(now_ms);
}

/* The framework's record first, which cannot be fetched again; losing the
 * ETag costs one config transfer. The update operation last, as it may be the
 * restart: what is due is then saved. The update task waits long enough
 * for the writes before it (RADIO_UPDATE_OP_WAIT_MS). */
void flash_records_run(uint32_t now_ms) {
#if BRIDGE_MODEL
    if (bridge_flash_is_due(now_ms) && flash_quiet()) {
        bridge_flash_run(now_ms);
    }
#endif
    if (etag_due(now_ms) && flash_quiet()) {
        etag_flash_run(now_ms);
    }
    if (handoff_pending() && flash_quiet()) {
        update_op_run();
    }
}

void flash_minute_log(const struct counters *snap, unsigned step) {
    if (step == 0) {
        LOG("flash: 60 s: JEDEC ID ok %lu, mismatch %lu (%lu during a frame); total frames %lu, "
            "flash mismatches %lu",
            (unsigned long)snap->flash_ok,
            (unsigned long)snap->flash_bad,
            (unsigned long)snap->flash_in_frame,
            (unsigned long)radio_total.frames,
            (unsigned long)radio_total.flash_bad);
        return;
    }
    const struct mx25r_stats *fs = mx25r_stats();
    LOG("flash: 60 s: radio served %lu times during flash work, frames %lu, acks %lu",
        (unsigned long)snap->flash_serve,
        (unsigned long)snap->flash_frames,
        (unsigned long)snap->flash_acks);
    LOG("flash: totals: cycles %lu (longest %lu us), held %lu (longest %lu us, gave up %lu)",
        (unsigned long)fs->cycles,
        (unsigned long)fs->cycle_max,
        (unsigned long)fs->held,
        (unsigned long)fs->held_max,
        (unsigned long)fs->gave_up);
}

/* --- Flash work while frames arrive (#22, src/mx25r.h) -------------------------
 * Flash writes start only at a quiet moment of the task loop (no frame
 * arriving, no coordinator transaction set up: flash_quiet()), but a
 * program cycle takes up to 10 ms and a sector erase up to 240 ms
 * (mx25r1635f.txt:3337-3341), and frames keep coming. The driver therefore calls back here: between
 * its status polls, and instead of starting a bus transaction while a frame arrives or a frame of
 * ours is on the air. A pass here is the receiver's part of a task loop pass: the FIFO is pumped
 * every tick from the sync edge on, so radio_ack_consider() prepares the Enhanced ACK as in the
 * loop, and complete frames are handled (radio_frame(): link, beacon answer, log). Not here: the
 * coordinator (csl_step(), so no transaction starts during flash work), the quiet-moment work, and
 * the notifications for it, which stay in pending_bits for the loop. A flash access made from here
 * would nest: there is none, and `serving` stops the nesting anyway. */
static bool serving;

bool mx25r_port_radio_busy(void) {
    return radio_running && (packet_arriving() || txrules_on_air());
}

void mx25r_port_radio_serve(void) {
    watchdog_checkin(WDG_RADIO);
    if (!radio_running || serving) {
        vTaskDelay(1);
        return;
    }
    serving         = true;
    uint32_t bits   = 0;
    uint32_t frames = radio_total.frames, acks = radio_total.ack_sent;
    /* As the loop: wake on a GDO interrupt, else at the next tick. */
    (void)xTaskNotifyWait(0, UINT32_MAX, &bits, 1);
    watchdog_checkin(WDG_RADIO);
    bits |= pending_bits;
    pending_bits = 0;
    rx_service(bits);
    pending_bits |= bits & ~RX_SERVICE_BITS;
    COUNT(flash_serve);
    radio_minute.flash_frames += radio_total.frames - frames;
    radio_total.flash_frames += radio_total.frames - frames;
    radio_minute.flash_acks += radio_total.ack_sent - acks;
    radio_total.flash_acks += radio_total.ack_sent - acks;
    (void)txrules_on_air();
    if (!tx_watch()) {
        radio_reinit();
    }
    serving = false;
}
