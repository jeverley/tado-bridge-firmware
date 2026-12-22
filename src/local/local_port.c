/* What joins the local model, the coordinator and the bridge: the
 * model's ports (src/local/model/local_kvs.h,
 * src/local/model/zone_model.h, src/local/model/zone_feed.h): FreeRTOS for locks and
 * time, the flash driver's area for the framework (src/mx25r.h), the device list.
 * Another board replaces this file and src/local/model/kvs_flash.c. */
#include "local/model/local_keep.h"
#include "local/model/local_kvs.h"
#include "local/model/local_learn.h"
#include "local/model/zone_feed.h"
#include "local/model/zone_model.h"

#include "devlist.h"
#include "log.h"
#include "mx25r.h"
#include "server_mode.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

#if !LOCAL_FRAMEWORK
#error "the local framework is built only with LOCAL_FRAMEWORK=1"
#endif

void local_kvs_port_open(void) {
    (void)mx25r_area(MX25R_AREA_LOCAL);
}

void local_kvs_port_close(void) {
    (void)mx25r_area(MX25R_AREA_RECORDS);
}

/* Both locks guard copies of at most the arena (2560 B) or one queued
 * callback: microseconds, shorter than an SPI1 transaction's critical
 * section (src/spi1.c). */
void local_kvs_port_lock(void) {
    taskENTER_CRITICAL();
}

void local_kvs_port_unlock(void) {
    taskEXIT_CRITICAL();
}

/* Commands (src/local/model/zone_feed.h): a command goes to the
 * zone's owner as a z/s?lid= push, in images built with LOCAL_SEND=1. Until
 * that has been tried on the bench (docs/local-framework.md), images built
 * without it log the command and refuse it, so that no controller shows a
 * change that never reached a device. The bridge's own schedule (below) is
 * then a dry run: its writes are logged and count as done, as a refusal
 * would only have it try again each second. */
#ifndef LOCAL_SEND
#define LOCAL_SEND 0
#endif
#if SERVER_MODE_NONE
#include "local/coordinator/coord_schedule.h"
bool coord_schedule_port_write(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s) {
    const bool sent = !LOCAL_SEND || zone_feed_program_set(zone, on, c100, resume, now_s);
    if (sent) { /* else it is tried again each second */
        LOG("schedule: zone %u: %s, 0.01 C %d%s: %s",
            (unsigned)zone,
            on ? "on" : "off",
            (int)c100,
            resume ? ", ending the manual change" : "",
            LOCAL_SEND ? "written to the zone's owner" : "not sent (built with LOCAL_SEND=0)");
    }
    return sent;
}
#endif

bool zone_model_port_command(uint8_t zone, enum zone_command what, int32_t value) {
#if LOCAL_SEND
    if (what == ZONE_CMD_RESUME) {
#if SERVER_MODE_NONE
        return coord_schedule_resume(zone, xTaskGetTickCount() * portTICK_PERIOD_MS)
               == COORD_SCHEDULE_OK;
#else
        return false; /* the server has the schedule */
#endif
    }
    bool sent = zone_feed_command(zone, what, value, xTaskGetTickCount() / configTICK_RATE_HZ);
    LOG("local: zone %u: command %u value %ld: %s",
        (unsigned)zone,
        (unsigned)what,
        (long)value,
        sent ? "pushed to the zone's owner"
             : "not sent (no zone state or owner known yet, or the radio queue is full)");
    return sent;
#else
    LOG("local: zone %u: command %u value %ld refused (built with LOCAL_SEND=0)",
        (unsigned)zone,
        (unsigned)what,
        (long)value);
    return false;
#endif
}

bool zone_feed_port_iid(uint8_t slot, uint8_t iid[8]) {
    struct devlist_slot s;
    bool                ok = false;
    /* The radio task may change the list meanwhile (higher priority): ask
     * again, or a device would seem to have left its network. */
    for (unsigned t = 0; t < 4u && !ok; t++) {
        ok = devlist_slot(slot, &s);
    }
    if (!ok || s.removed) {
        return false;
    }
    memcpy(iid, s.iid, 8);
    return true;
}

/* tado's serials live with the device list, which keeps them over a
 * restart (src/devlist.h devlist_serial()). The radio task takes a new one
 * at its next loop, so a read just after zone_model_port_set_serial() may
 * still give the old one; zone_feed sets it again with the device's next
 * uplink, which is how a full handover is retried too. */
void zone_model_port_serial(uint8_t dev, uint8_t packed[8]) {
    struct devlist_slot s;
    if (devlist_slot(dev, &s)) {
        memcpy(packed, s.serial, 8);
    } else {
        memset(packed, 0, 8);
    }
}

void zone_model_port_set_serial(uint8_t dev, const uint8_t packed[8]) {
    struct devlist_slot s;
    if (devlist_slot(dev, &s)) {
        (void)devlist_serial(dev, s.iid, packed);
    }
}

/* Each device list slot's generation as the model knows it, for the slots
 * in seen_valid: a slot that went to another device since (src/devlist.h,
 * a slot reused) is cleared from the model before the new device's first
 * message is read. Kept with the layout over a restart
 * (src/local/model/local_keep.h), so a slot reused while the bridge was off is
 * caught too. */
static uint64_t seen_gen, seen_valid;
/* The offline schedule enable last logged, for the slots in offline_known. */
static uint64_t offline_on, offline_known;

int zone_feed_port_slot(const uint8_t iid[8]) {
    unsigned n = devlist_count();
    for (unsigned i = 0; i < n && i < ZONE_DEVICES_MAX; i++) {
        struct devlist_slot s;
        if (!devlist_slot(i, &s) || memcmp(s.iid, iid, 8) != 0) {
            continue;
        }
        if (s.removed) {
            return -1;
        }
        uint64_t bit = (uint64_t)1 << i;
        if ((seen_valid & bit) && ((seen_gen & bit) != 0) != s.gen) {
            zone_model_device_clear((uint8_t)i);
            local_learn_device_clear((uint8_t)i);
            offline_known &= ~bit;
        }
        seen_valid |= bit;
        seen_gen = s.gen ? seen_gen | bit : seen_gen & ~bit;
        return (int)i;
    }
    return -1;
}

void zone_feed_port_offline(uint8_t dev, bool on) {
    if (dev >= ZONE_DEVICES_MAX) {
        return;
    }
    uint64_t bit = (uint64_t)1 << dev;
    if ((offline_known & bit) && ((offline_on & bit) != 0) == on) {
        return;
    }
    offline_known |= bit;
    offline_on = on ? offline_on | bit : offline_on & ~bit;
    LOG("local: device %u (zone %u): offline schedules (02b3) %s",
        (unsigned)dev,
        (unsigned)zone_model_device(dev)->zone,
        on ? "on" : "off");
}

void local_port_learn_log(uint32_t now_ms) {
    struct local_learn_missing m;
    char                       a[28], b[28];
    if (!local_learn_due(now_ms, &m)) {
        return;
    }
    if (!local_learn_missing(&m)) {
        LOG("learn: %u devices, nothing missing for running with no server", m.devices);
        return;
    }
    /* The home's number itself is not logged: it names the owner's home. */
    LOG("learn: %u devices; missing: home %s, circuit %s, heat source %s, hot water %s",
        m.devices,
        m.home ? "yes" : "no",
        m.circuit_long ? "yes (longer than can be kept)"
        : m.circuit    ? "yes"
                       : "no",
        m.source ? "yes" : "no",
        m.hot_water ? "yes" : "no");
    local_learn_list(m.zone, a, sizeof a);
    local_learn_list(m.measuring, b, sizeof b);
    LOG("learn: missing: zone of devices %s; measuring device of room slots %s", a, b);
    local_learn_list(m.offset, a, sizeof a);
    local_learn_list(m.interface, b, sizeof b);
    LOG("learn: missing: offset of devices %s; boiler interface of devices %s", a, b);
}

void local_keep_port_gens(uint8_t out[8]) {
    memcpy(out, &seen_gen, 8);
}

void local_keep_port_set_gens(const uint8_t in[8]) {
    memcpy(&seen_gen, in, 8);
    seen_valid = ~(uint64_t)0;
}
