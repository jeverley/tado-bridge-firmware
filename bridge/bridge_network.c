/* What the firmware calls on the framework (bridge/include/bridge_network.h). */
#include "bridge_network.h"

#include "board_interface.h"
#include "bridge_internal.h"
#include "bridge_records.h"

#include "messaging/exchange.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "storage/flash_wipe.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"
#if BRIDGE_COORDINATOR
#include "coap.h"
#include "coordinator/manual.h"
#include "coordinator/request.h"
#include "coordinator/schedule.h"
#include "coordinator/utc_clock.h"
#include "coordinator/zone_config.h"
#include "storage/schedule_store.h"
#endif
#if BRIDGE_RECORDS
#include "storage/records.h"
#endif

#include <string.h>

/* --- For its own files --------------------------------------------------------- */
static uint32_t at_ms, at_s, whole_ms; /* whole_ms: the ms that at_s stands for */

static void clock_at(uint32_t now_ms) {
    if (bridge_is_older(now_ms, whole_ms)) {
        return; /* a time from before the last call's: 49 days on, if taken as later */
    }
    const uint32_t s = (now_ms - whole_ms) / 1000u;
    at_ms            = now_ms;
    at_s += s;
    whole_ms += s * 1000u;
}

uint32_t bridge_ms_get(void) {
    return at_ms;
}

uint32_t bridge_seconds_get(void) {
    return at_s;
}

/* --- The framework's task ------------------------------------------------------ */
static uint32_t own_answers; /* the last minute's */

/* What the model holds of a device that has left its slot goes. by_owner: the
 * home has fewer devices from now on, and the others of its zone hear of it. */
static void device_forget(uint8_t dev, bool by_owner) {
#if BRIDGE_COORDINATOR
    zone_config_device_drop(dev, by_owner);
#endif
    uint8_t    hot;
    const bool drove = by_owner && bridge_system_hot_water_device_get(&hot) && hot == dev;
    exchange_device_drop(dev);
    device_slot_clear(dev);
    if (drove) {
        exchange_hot_water_drop();
        system_hot_water_none();
    }
}

/* Nothing is held of the device: at a start, one whose removal was done. */
static bool is_forgotten(uint8_t dev) {
    const struct bridge_device *d = bridge_device_get(dev);
    uint8_t                     hot;
    return d->kind == BRIDGE_KIND_NONE && d->zone == 0 && !bridge_device_drives_get(dev)
           && !(bridge_system_hot_water_device_get(&hot) && hot == dev);
}

/* What is held is about the devices that the board has now. Before every
 * message, so that none is read as another device's. */
static void devices_check(void) {
    const bool     was     = snapshot_is_checked();
    const uint64_t other   = snapshot_devices_check();
    const bool     start   = !was && snapshot_is_checked();
    unsigned       dropped = 0;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (other >> i & 1u) {
            dropped += bridge_device_get(i)->zone != 0 ? 1u : 0u;
            device_forget(i, false);
        } else if (start && device_slot_is_gone(i) && is_forgotten(i)) {
#if BRIDGE_COORDINATOR
            zone_config_device_drop(i, true); /* it may be waiting for a zone */
#endif
            device_slot_clear(i);
        } else if (device_slot_is_gone(i)) {
            if (bridge_device_get(i)->kind != BRIDGE_KIND_NONE) {
                bridge_log("bridge: device %u left the home", (unsigned)i);
            }
            device_forget(i, true);
        }
    }
    if (dropped != 0) {
        bridge_log("bridge: zone of %u devices dropped: no longer in their slot", dropped);
    }
}

static void heard(const uint8_t ipv6[16]) {
    const int slot = device_slot_find(ipv6 + 8);
    if (slot >= 0) {
        device_heard((uint8_t)slot, at_s);
    }
}

void bridge_push_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms) {
    clock_at(now_ms);
    devices_check();
    heard(ipv6);
    exchange_push_receive(ipv6, coap, len, bridge_seconds_get());
}

#if BRIDGE_COORDINATOR
/* The last minute's, for the log. */
static uint32_t answered[REQUEST_KINDS], not_queued, documents;
_Static_assert(REQUEST_ANSWER_MAX <= ZONE_CONFIG_ANSWER_MAX, "every answer fits");
_Static_assert(ZONE_CONFIG_ANSWER_MAX <= BOARD_SEND_MAX, "and can be sent");

static void log_answer(enum request_kind k, const struct coap_msg *m) {
    char path[48];
    switch (k) {
        case REQUEST_SIGN_IN:
            bridge_log("coord: a device signed in (mid %04x)", (unsigned)m->mid);
            break;
        case REQUEST_NO_DOCUMENT:
            request_path_format(m, path, sizeof path);
            bridge_log(
                "coord: GET %s (mid %04x) from a device that holds none, or lost its place: 5.03. "
                "It is in no zone, or its zone cannot be set up here",
                path,
                (unsigned)m->mid);
            break;
        case REQUEST_UNKNOWN:
            request_path_format(m, path, sizeof path);
            bridge_log("coord: NOT KNOWN: code 0.%02u %s (mid %04x, %u bytes): 4.04",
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
    if (core_message_send(ipv6 + 8, 0, coap, len)) {
        exchange_downlink_receive(ipv6, coap, len);
    } else {
        not_queued++; /* the device repeats its request */
    }
}

static void answer(const uint8_t ipv6[16], const struct coap_msg *m, uint32_t now_ms) {
    uint8_t   out[ZONE_CONFIG_ANSWER_MAX];
    size_t    len;
    const int slot = device_slot_find(ipv6 + 8);
    if (slot >= 0 && zone_config_document_answer((uint8_t)slot, m, out, &len)) {
        documents++;
        reply(ipv6, out, len);
        return;
    }
    uint32_t                t;
    const bool              timed = utc_clock_get(now_ms, &t);
    const enum request_kind k     = request_answer(ipv6 + 8, m, timed ? &t : NULL, out, &len);
    answered[k]++;
    log_answer(k, m);
    if (len != 0) {
        reply(ipv6, out, len);
    }
}

bool bridge_clock_set(uint32_t unix_s, uint32_t now_ms) {
    return utc_clock_set(unix_s, now_ms);
}

bool bridge_clock_get(uint32_t now_ms, uint32_t *unix_s) {
    return utc_clock_get(now_ms, unix_s);
}
#endif

/* What the core gives it (core/core.h). With no server it also answers. */
static bool uplink_read(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms) {
    clock_at(now_ms);
    devices_check();
    heard(ipv6);
#if BRIDGE_COORDINATOR
    struct coap_msg m;
    if (!coap_parse(coap, len, &m)) {
        bridge_log("coord: a device's message is not CoAP (%u bytes)", (unsigned)len);
        return true;
    }
#endif
    if (exchange_reply_receive(ipv6, coap, len, bridge_seconds_get())) {
        own_answers++;
        return true;
    }
#if BRIDGE_COORDINATOR
    const int slot = device_slot_find(ipv6 + 8);
    if (slot < 0 || !zone_config_hot_water_refuse((uint8_t)slot, &m, now_ms)) {
        exchange_uplink_receive(ipv6, coap, len, bridge_seconds_get());
    }
    answer(ipv6, &m, now_ms);
    return true;
#else
    exchange_uplink_receive(ipv6, coap, len, bridge_seconds_get());
    return false;
#endif
}

static void downlink_read(const uint8_t ipv6[16], const uint8_t *coap, size_t len) {
    devices_check();
    exchange_downlink_receive(ipv6, coap, len);
}

#if BRIDGE_COORDINATOR
static void paired_read(const uint8_t ipv6[16]) {
    devices_check(); /* what its slot held of another device goes first */
    int slot = device_slot_find(ipv6 + 8);
    if (slot < 0) {
        /* The list may not say yet that it is back. It gets a zone only once it does. */
        slot = device_slot_find_removed(ipv6 + 8);
    }
    if (slot >= 0) {
        zone_config_device_paired((uint8_t)slot);
    }
}
#endif

void bridge_boot(void) {
    static const struct core_reader reader = {
        .uplink   = uplink_read,
        .downlink = downlink_read,
#if BRIDGE_COORDINATOR
        .paired = paired_read,
#endif
    };
    core_reader_set(&reader);
    const unsigned kept = snapshot_load();
#if BRIDGE_COORDINATOR
    zone_config_boot();
    schedule_boot();
    manual_boot();
#endif
    if (kept & SNAPSHOT_LOADED_LAYOUT) {
        bridge_log("bridge: layout of the last run loaded");
    }
    if (kept & SNAPSHOT_LOADED_ZONES) {
        bridge_log("bridge: zone kinds of the last run loaded");
    }
    if (kept & SNAPSHOT_LOADED_SYSTEM) {
        bridge_log("bridge: system configuration of the last run loaded");
    }
}

static void system_log(uint32_t now_ms) {
    struct bridge_system_missing m;
    char                         a[28], b[28];
    if (!system_missing_is_due(now_ms, &m)) {
        return;
    }
    if (!bridge_system_missing_get(&m)) {
        bridge_log("system: %u devices, nothing missing for running with no server", m.devices);
        return;
    }
    /* The home's number itself is not logged: it names the owner's home. */
    bridge_log("system: %u devices; missing: home %s, what drives the boiler %s, hot water %s",
               m.devices,
               m.home ? "yes" : "no",
               m.source ? "yes" : "no",
               m.hot_water ? "yes" : "no");
    system_slots_format(m.zone, a, sizeof a);
    system_slots_format(m.measuring, b, sizeof b);
    bridge_log("system: missing: zone of devices %s; measuring device of zone slots %s", a, b);
    system_slots_format(m.offset, a, sizeof a);
    system_slots_format(m.interface, b, sizeof b);
    bridge_log("system: missing: offset of devices %s; boiler interface of devices %s", a, b);
    system_slots_format(m.circuit, a, sizeof a);
    bridge_log("system: missing: circuit of devices %s%s",
               a,
               m.circuit_long != 0 ? " (one is longer than can be kept)" : "");
}

void bridge_poll(uint32_t now_ms) {
    clock_at(now_ms);
    devices_check();
#if BRIDGE_COORDINATOR
    uint32_t   t;
    const bool timed = utc_clock_get(now_ms, &t);
    zone_config_poll(now_ms);
    schedule_poll(now_ms, timed ? &t : NULL);
    manual_poll(now_ms, timed ? &t : NULL);
    uint8_t hot;
    if (snapshot_is_checked() && bridge_hot_water_get() == NULL
        && bridge_system_hot_water_device_get(&hot) && hot == BRIDGE_DEVICE_NONE) {
        (void)schedule_clear(0); /* it went with its device, maybe before the last start */
    }
#endif
    exchange_poll(bridge_seconds_get(), BRIDGE_COORDINATOR);
    snapshot_poll(now_ms);
    system_log(now_ms);
}

void bridge_minute_log(void) {
#if BRIDGE_COORDINATOR
    bridge_log("coord: 60 s: sign-ins %lu, time %lu (not known yet %lu), reports %lu, "
               "unchanged %lu, no document %lu, zone reads %lu, dial %lu, window %lu, not "
               "known %lu",
               (unsigned long)answered[REQUEST_SIGN_IN],
               (unsigned long)answered[REQUEST_TIME],
               (unsigned long)answered[REQUEST_NO_TIME],
               (unsigned long)answered[REQUEST_REPORT],
               (unsigned long)answered[REQUEST_KEEP],
               (unsigned long)answered[REQUEST_NO_DOCUMENT],
               (unsigned long)answered[REQUEST_ZONE_STATE],
               (unsigned long)answered[REQUEST_DIAL],
               (unsigned long)answered[REQUEST_WINDOW],
               (unsigned long)answered[REQUEST_UNKNOWN]);
    bridge_log("coord: 60 s: answers not sent (queue full) %lu, answers to the bridge's own "
               "commands %lu; time %s",
               (unsigned long)not_queued,
               (unsigned long)own_answers,
               utc_clock_is_known() ? "known" : "NOT KNOWN");
    const struct exchange_counts *z = exchange_counts();
    bridge_log("coord: zones since the start: pushes read %lu, states asked for %lu, told %lu; "
               "commands sent again %lu, given up %lu",
               (unsigned long)z->pushes,
               (unsigned long)z->asked,
               (unsigned long)z->told,
               (unsigned long)z->resent,
               (unsigned long)z->given_up);
    unsigned n_due = 0;
    for (uint64_t due = zone_config_due_get(); due != 0; due &= due - 1u) {
        n_due++;
    }
    bridge_log("coord: 60 s: documents and states sent %lu; devices still to read theirs %u",
               (unsigned long)documents,
               n_due);
    const struct schedule_counts w = schedule_counts();
    bridge_log("coord: schedules %u, time zone %s; since the start: scheduled targets %s %lu, "
               "flash failures %lu",
               w.schedules,
               schedule_time_zone_is_known() ? "set" : "NOT SET",
               BRIDGE_SEND ? "written" : "due but not sent (built with BRIDGE_SEND=0)",
               (unsigned long)w.targets,
               (unsigned long)w.failed);
    memset(answered, 0, sizeof answered);
    not_queued = documents = 0;
#else
    if (own_answers != 0) {
        bridge_log("bridge: 60 s: answers to the bridge's own pushes, kept from the server %lu",
                   (unsigned long)own_answers);
    }
#endif
    own_answers = 0;
}

/* --- The flash's task ---------------------------------------------------------- */
#define HAS_PROTOCOL (BRIDGE_RECORDS || BRIDGE_PROTOCOL_KVS)
#if HAS_PROTOCOL
#if BRIDGE_RECORDS
#define PROTOCOL_MARK RECORDS_MAGIC
#else
#define PROTOCOL_MARK KVS_MAGIC
#endif
/* Another protocol's image ran before this one, and what it kept has to go, its keys among it. An
 * update that fails goes back to that image, so it stays until this one is confirmed. Until then
 * nothing is written to the area: records are not ready, and a key-value store is in RAM alone. */
static struct {
    bool     held;
    bool     record_held;          /* the framework's own record does not fit in this image */
    unsigned next, erased, failed; /* the unit to look at, and how it went */
} claim;

static bool claim_is_due(void) {
    return (claim.held || claim.record_held) && board_image_is_confirmed();
}

/* One unit at a time, as every other write, so that the radio is not kept waiting. */
static void claim_run(void) {
    if (claim.held) {
        const enum flash_claim c =
            flash_unit_claim(BOARD_AREA_PROTOCOL, claim.next++, PROTOCOL_MARK);
        claim.erased += c == FLASH_CLAIM_ERASED;
        claim.failed += c == FLASH_CLAIM_FAILED;
    }
    claim.record_held = false;
    if (!claim.held || claim.next < BOARD_PROTOCOL_UNITS) {
        return;
    }
    claim.held = false;
    bridge_log("local protocol: another one's data: %u sectors erased, %u FAILED",
               claim.erased,
               claim.failed);
#if BRIDGE_RECORDS
    records_open();
#endif
}
#endif

/* Only sizes are logged of the key-value store: a local protocol keeps its
 * keys there. */
void bridge_flash_boot(bool flash_ok) {
    struct kvs_boot_info info[KVS_STORES];
#if HAS_PROTOCOL
    memset(&claim, 0, sizeof claim);
    claim.held =
        flash_ok && !flash_units_are_own(BOARD_AREA_PROTOCOL, BOARD_PROTOCOL_UNITS, PROTOCOL_MARK);
    if (claim.held) {
        bridge_log("local protocol: another one's data is kept until this image is confirmed");
    }
#endif
#if BRIDGE_COORDINATOR
    unsigned n = 0;
    schedule_store_boot(flash_ok);
    for (unsigned k = 0; k < SCHEDULE_STORE_SLOTS; k++) {
        n += schedule_store_zone_get(k) != SCHEDULE_STORE_NONE;
    }
    bridge_log("schedules: %u in the flash%s", n, flash_ok ? "" : " (not ready: none is kept)");
#endif
#if BRIDGE_RECORDS
    bridge_log("records: %u in the flash%s",
               records_boot(flash_ok),
               flash_ok ? "" : " (not ready: none is kept)");
    if (!claim.held) {
        records_open();
    }
#endif
    kvs_boot(flash_ok, info); /* last: the framework's task waits for it */
    const struct kvs_boot_info i = info[KVS_FRAMEWORK];
#if HAS_PROTOCOL
    claim.record_held = i.too_long; /* the image before may need it again */
#endif
    if (!i.flash) {
        bridge_log("bridge: flash not ready: what is learned is lost at the next restart");
    } else if (i.found) {
        bridge_log("bridge: record seq %lu, %u bytes", (unsigned long)i.seq, (unsigned)i.used);
    } else if (i.too_long) {
        bridge_log("bridge: the record in the flash is too long for this image, and not used");
    } else {
        bridge_log("bridge: no record in the flash");
    }
#if BRIDGE_PROTOCOL_KVS
    const struct kvs_boot_info p = info[KVS_PROTOCOL];
    bridge_log("local protocol: %u bytes in the flash", p.found ? (unsigned)p.used : 0u);
#endif
}

static bool framework_is_due(uint32_t now_ms) {
#if HAS_PROTOCOL
    if (claim.record_held) {
        return false;
    }
#endif
    return kvs_is_due(KVS_FRAMEWORK, now_ms);
}

bool bridge_flash_is_due(uint32_t now_ms) {
#if BRIDGE_COORDINATOR
    if (schedule_store_is_due()) {
        return true;
    }
#endif
#if BRIDGE_RECORDS
    if (records_is_due()) {
        return true;
    }
#endif
#if HAS_PROTOCOL
    if (claim_is_due()) {
        return true;
    }
#endif
#if BRIDGE_PROTOCOL_KVS
    if (!claim.held && kvs_is_due(KVS_PROTOCOL, now_ms)) {
        return true;
    }
#endif
    return framework_is_due(now_ms);
}

/* A key-value store: one sector erase and a record of at most 2.5 KB. */
static void record_run(enum kvs_store s, uint32_t now_ms) {
    const char           *who = s == KVS_FRAMEWORK ? "bridge" : "local protocol";
    uint32_t              seq = 0;
    const enum kvs_run_rc rc  = kvs_run(s, now_ms, &seq);
    if (rc == KVS_WROTE) {
        bridge_log("%s: record seq %lu written, %u bytes",
                   who,
                   (unsigned long)seq,
                   (unsigned)kvs_used_get(s));
    } else if (rc == KVS_FLASH_FAIL) {
        bridge_log("%s: record write FAILED; tried again later", who);
    }
    /* KVS_SAME: the change was undone, nothing was written.
     * KVS_CHANGED: it changed meanwhile; the next quiet moment writes
     * it, not logged. */
}

void bridge_flash_run(uint32_t now_ms) {
#if HAS_PROTOCOL
    if (claim_is_due()) {
        claim_run();
        return;
    }
#endif
#if BRIDGE_PROTOCOL_KVS
    if (!claim.held && kvs_is_due(KVS_PROTOCOL, now_ms)) { /* a protocol's keys first */
        record_run(KVS_PROTOCOL, now_ms);
        return;
    }
#endif
    if (framework_is_due(now_ms)) {
        record_run(KVS_FRAMEWORK, now_ms);
        return;
    }
#if BRIDGE_COORDINATOR
    if (schedule_store_is_due()) {
        if (schedule_store_run()) {
            bridge_log("schedules: record written");
        }
        return;
    }
#endif
#if BRIDGE_RECORDS
    if (records_run()) {
        bridge_log("records: one written or removed");
    }
#endif
}

bool bridge_reset(bool everything, uint32_t now_ms) {
    bool ok = true;
    if (!bridge_kvs_reset_is_applied()) {
        /* The framework's task is stuck; the bridge restarts next, so it
         * never reads the arena again. */
        bridge_log("reset: the framework's task did not answer; clearing them here");
        bridge_kvs_reset_apply(now_ms);
    }
#if BRIDGE_COORDINATOR
    if (everything) {
        bridge_log("reset: erasing the zones' schedules");
        ok = schedule_store_erase();
    }
#else
    (void)everything; /* no schedules are kept here */
#endif
    /* All that a protocol kept, also another one in an earlier image. What this image's own
     * protocol keeps over a reset is in its key-value store, which finishes below. */
    bridge_log("reset: erasing what local protocols kept");
#if BRIDGE_RECORDS
    ok = records_erase() && ok; /* the older copy of each first */
#else
    ok = flash_units_wipe(
             BOARD_AREA_PROTOCOL, BRIDGE_PROTOCOL_KVS ? KVS_UNITS : 0u, BOARD_PROTOCOL_UNITS)
         && ok;
#endif
    return kvs_reset_finish(now_ms) && ok;
}
