/* What the firmware calls on the framework (framework/include/framework.h). */
#include "framework.h"

#include "framework_internal.h"
#include "framework_port.h"

#include "model/local_keep.h"
#include "model/local_kvs.h"
#include "model/local_learn.h"
#include "model/zone_feed.h"
#if FRAMEWORK_COORDINATOR
#include "coap.h"
#include "coordinator/coord_answer.h"
#include "coordinator/coord_clock.h"
#include "coordinator/coord_schedule.h"
#include "coordinator/coord_zones.h"
#include "coordinator/schedule_store.h"
#include "model/devices.h"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* --- For its own files --------------------------------------------------------- */
void framework_log(const char *fmt, ...) {
    char    line[FRAMEWORK_LOG_MAX];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    port_log(line);
}

static uint32_t at_ms, at_s, whole_ms; /* whole_ms: the ms that at_s stands for */

static void clock_at(uint32_t now_ms) {
    if (framework_older(now_ms, whole_ms)) {
        return; /* a time from before the last call's: 49 days on, if taken as later */
    }
    const uint32_t s = (now_ms - whole_ms) / 1000u;
    at_ms            = now_ms;
    at_s += s;
    whole_ms += s * 1000u;
}

uint32_t framework_ms(void) {
    return at_ms;
}

uint32_t framework_seconds(void) {
    return at_s;
}

/* --- The framework's task ------------------------------------------------------ */
static uint32_t own_answers; /* the last minute's */

void framework_boot(void) {
    const unsigned kept = local_keep_boot();
#if FRAMEWORK_COORDINATOR
    coord_zones_boot();
    coord_schedule_boot();
#endif
    if (kept & LOCAL_KEEP_LOADED_LAYOUT) {
        framework_log("local: layout of the last run loaded");
    }
    if (kept & LOCAL_KEEP_LOADED_ZONES) {
        framework_log("local: zone kinds of the last run loaded");
    }
    if (kept & LOCAL_KEEP_LOADED_LEARN) {
        framework_log("local: what was learned in the last run loaded");
    }
}

void framework_downlink(const uint8_t ipv6[16], const uint8_t *coap, size_t len) {
    zone_feed_downlink(ipv6, coap, len);
}

void framework_push(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms) {
    clock_at(now_ms);
    zone_feed_push(ipv6, coap, len, framework_seconds());
}

#if FRAMEWORK_COORDINATOR
/* The last minute's, for the log. */
static uint32_t answered[COORD_KINDS], not_queued, documents;
_Static_assert(COORD_ANSWER_MAX <= COORD_ZONES_ANSWER_MAX, "every answer fits");
_Static_assert(COORD_ZONES_ANSWER_MAX <= PORT_SEND_MAX, "and can be sent");

static void log_answer(enum coord_kind k, const struct coap_msg *m) {
    char path[48];
    switch (k) {
        case COORD_SIGN_IN:
            framework_log("coord: a device signed in (mid %04x)", (unsigned)m->mid);
            break;
        case COORD_NO_DOCUMENT:
            coord_path(m, path, sizeof path);
            framework_log(
                "coord: GET %s (mid %04x) from a device that holds none, or lost its place: 5.03. "
                "It is in no zone, or its zone cannot be set up here",
                path,
                (unsigned)m->mid);
            break;
        case COORD_UNKNOWN:
            coord_path(m, path, sizeof path);
            framework_log("coord: NOT KNOWN: code 0.%02u %s (mid %04x, %u bytes): 4.04",
                          (unsigned)(m->code & 31u),
                          path,
                          (unsigned)m->mid,
                          (unsigned)m->payload_len);
            break;
        default:
            break;
    }
}

/* The model reads what the framework tells a device as it would a server's. */
static void reply(const uint8_t ipv6[16], const uint8_t *coap, size_t len) {
    if (port_send(ipv6 + 8, coap, len)) {
        zone_feed_downlink(ipv6, coap, len);
    } else {
        not_queued++; /* the device repeats its request */
    }
}

static void answer(const uint8_t ipv6[16], const struct coap_msg *m, uint32_t now_ms) {
    uint8_t   out[COORD_ZONES_ANSWER_MAX];
    size_t    len;
    const int slot = device_slot(ipv6 + 8);
    if (slot >= 0 && coord_zones_answer((uint8_t)slot, m, out, &len)) {
        documents++;
        reply(ipv6, out, len);
        return;
    }
    uint32_t              t;
    const bool            timed = coord_clock_get(now_ms, &t);
    const enum coord_kind k     = coord_answer(ipv6 + 8, m, timed ? &t : NULL, out, &len);
    answered[k]++;
    log_answer(k, m);
    if (len != 0) {
        reply(ipv6, out, len);
    }
}

bool framework_clock_set(uint32_t unix_s, uint32_t now_ms) {
    return coord_clock_set(unix_s, now_ms);
}

bool framework_clock_get(uint32_t now_ms, uint32_t *unix_s) {
    return coord_clock_get(now_ms, unix_s);
}
#endif

bool framework_uplink(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms) {
    clock_at(now_ms);
#if FRAMEWORK_COORDINATOR
    struct coap_msg m;
    if (!coap_parse(coap, len, &m)) {
        framework_log("coord: a device's message is not CoAP (%u bytes)", (unsigned)len);
        return false;
    }
#endif
    if (zone_feed_answer(ipv6, coap, len, framework_seconds())) {
        own_answers++;
        return true;
    }
    zone_feed_uplink(ipv6, coap, len, framework_seconds());
#if FRAMEWORK_COORDINATOR
    answer(ipv6, &m, now_ms);
#endif
    return false;
}

static void learn_log(uint32_t now_ms) {
    struct local_learn_missing m;
    char                       a[28], b[28];
    if (!local_learn_due(now_ms, &m)) {
        return;
    }
    if (!local_learn_missing(&m)) {
        framework_log("learn: %u devices, nothing missing for running with no server", m.devices);
        return;
    }
    /* The home's number itself is not logged: it names the owner's home. */
    framework_log("learn: %u devices; missing: home %s, circuit %s, heat source %s, hot water %s",
                  m.devices,
                  m.home ? "yes" : "no",
                  m.circuit_long ? "yes (longer than can be kept)"
                  : m.circuit    ? "yes"
                                 : "no",
                  m.source ? "yes" : "no",
                  m.hot_water ? "yes" : "no");
    local_learn_list(m.zone, a, sizeof a);
    local_learn_list(m.measuring, b, sizeof b);
    framework_log("learn: missing: zone of devices %s; measuring device of room slots %s", a, b);
    local_learn_list(m.offset, a, sizeof a);
    local_learn_list(m.interface, b, sizeof b);
    framework_log("learn: missing: offset of devices %s; boiler interface of devices %s", a, b);
}

void framework_poll(uint32_t now_ms) {
    clock_at(now_ms);
#if FRAMEWORK_COORDINATOR
    uint32_t   t;
    const bool timed = coord_clock_get(now_ms, &t);
    coord_zones_poll(now_ms);
    coord_schedule_poll(now_ms, timed ? &t : NULL);
#endif
    zone_feed_poll(framework_seconds(), FRAMEWORK_COORDINATOR);
    local_keep_poll(now_ms);
    learn_log(now_ms);
}

void framework_log_minute(void) {
#if FRAMEWORK_COORDINATOR
    framework_log("coord: 60 s: sign-ins %lu, time %lu (not known yet %lu), reports %lu, "
                  "unchanged %lu, no document %lu, zone reads %lu, dial %lu, window %lu, not "
                  "known %lu",
                  (unsigned long)answered[COORD_SIGN_IN],
                  (unsigned long)answered[COORD_TIME],
                  (unsigned long)answered[COORD_NO_TIME],
                  (unsigned long)answered[COORD_REPORT],
                  (unsigned long)answered[COORD_KEEP],
                  (unsigned long)answered[COORD_NO_DOCUMENT],
                  (unsigned long)answered[COORD_ZONE_STATE],
                  (unsigned long)answered[COORD_DIAL],
                  (unsigned long)answered[COORD_WINDOW],
                  (unsigned long)answered[COORD_UNKNOWN]);
    framework_log("coord: 60 s: answers not sent (queue full) %lu, answers to the bridge's own "
                  "commands %lu; time %s",
                  (unsigned long)not_queued,
                  (unsigned long)own_answers,
                  coord_clock_known() ? "known" : "NOT KNOWN");
    const struct zone_feed_counts *z = zone_feed_counts();
    framework_log("coord: zones since the start: pushes read %lu, states asked for %lu, told %lu; "
                  "commands sent again %lu, given up %lu",
                  (unsigned long)z->pushes,
                  (unsigned long)z->asked,
                  (unsigned long)z->told,
                  (unsigned long)z->resent,
                  (unsigned long)z->given_up);
    unsigned n_due = 0;
    for (uint64_t due = coord_zones_due(); due != 0; due &= due - 1u) {
        n_due++;
    }
    framework_log("coord: 60 s: documents and states sent %lu; devices still to read theirs %u",
                  (unsigned long)documents,
                  n_due);
    const struct coord_schedule_counts w = coord_schedule_counts();
    framework_log("coord: schedules %u, time zone %s; since the start: scheduled targets %s %lu, "
                  "flash failures %lu",
                  w.schedules,
                  coord_schedule_time_zone_known() ? "set" : "NOT SET",
                  FRAMEWORK_SEND ? "written" : "due but not sent (built with LOCAL_SEND=0)",
                  (unsigned long)w.targets,
                  (unsigned long)w.failed);
    memset(answered, 0, sizeof answered);
    not_queued = documents = 0;
#else
    if (own_answers != 0) {
        framework_log("local: 60 s: answers to the bridge's own pushes, kept from the server %lu",
                      (unsigned long)own_answers);
    }
#endif
    own_answers = 0;
}

/* --- The flash's task ---------------------------------------------------------- */
/* Only sizes are logged of the key-value store: a local protocol keeps its
 * keys there. */
void framework_flash_boot(bool flash_ok) {
    struct local_kvs_boot_info i;
#if FRAMEWORK_COORDINATOR
    unsigned n = 0;
    schedule_store_boot(flash_ok);
    for (unsigned k = 0; k < SCHEDULE_STORE_SLOTS; k++) {
        n += schedule_store_zone(k) != SCHEDULE_STORE_NONE;
    }
    framework_log("schedules: %u in the flash%s", n, flash_ok ? "" : " (not ready: none is kept)");
#endif
    local_kvs_boot(flash_ok, &i); /* last: the framework's task waits for it */
    if (!i.flash) {
        framework_log("local: flash not ready: what is learned is lost at the next restart");
    } else if (i.found) {
        framework_log("local: record seq %lu, %u bytes", (unsigned long)i.seq, (unsigned)i.used);
    } else {
        framework_log("local: no record in the flash");
    }
}

bool framework_flash_due(uint32_t now_ms) {
#if FRAMEWORK_COORDINATOR
    if (schedule_store_due()) {
        return true;
    }
#endif
    return local_kvs_due(now_ms);
}

/* The key-value store: one sector erase and a record of at most 2 KB. */
static void record_run(uint32_t now_ms) {
    uint32_t                    seq = 0;
    const enum local_kvs_run_rc rc  = local_kvs_run(now_ms, &seq);
    if (rc == LOCAL_KVS_WROTE) {
        framework_log("local: record seq %lu written, %u bytes",
                      (unsigned long)seq,
                      (unsigned)local_kvs_used());
    } else if (rc == LOCAL_KVS_FLASH_FAIL) {
        framework_log("local: record write FAILED; tried again later");
    }
    /* LOCAL_KVS_SAME: the change was undone, nothing was written.
     * LOCAL_KVS_CHANGED: it changed meanwhile; the next quiet moment writes
     * it, not logged. */
}

void framework_flash_run(uint32_t now_ms) {
    if (local_kvs_due(now_ms)) {
        record_run(now_ms);
        return;
    }
#if FRAMEWORK_COORDINATOR
    if (schedule_store_run()) {
        framework_log("schedules: record written");
    }
#endif
}

bool framework_reset(bool everything, uint32_t now_ms) {
    bool ok = true;
    if (!local_kvs_reset_applied()) {
        /* The framework's task is stuck; the bridge restarts next, so it
         * never reads the arena again. */
        framework_log("reset: the framework's task did not answer; clearing them here");
        local_kvs_reset_apply(now_ms);
    }
#if FRAMEWORK_COORDINATOR
    if (everything) {
        framework_log("reset: erasing the zones' schedules");
        ok = schedule_store_erase_all();
    }
#else
    (void)everything; /* no schedules are kept here */
#endif
    return local_kvs_reset_finish(now_ms) && ok;
}
