/* Setting up zones with no server. See coordinator/zone_config.h. */
#include "coordinator/zone_config.h"

#include "coordinator/schedule.h"

#include "board_interface.h"
#include "core/core.h"
#include "messaging/exchange.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"

#include <stdio.h>
#include <string.h>

#define BLOCK_SZX 3u /* 128 bytes, as the cloud's */
/* A wireless sensor's: 64. It asks for 128 each time, and counts in the size
 * it was served (PROTOCOL.md:2640-2662). */
#define SENSOR_SZX 2u
#define ETAG_LEN   8u
/* A server may have set more than the owner can here, BRIDGE_WATER_MAX_C_MAX. */
#define WATER_SEEN_MAX_C 100u
#define TAG_WATER_MAX    0x2040u /* of the circuit's document, 0.01 C */
#define VALVE_ID         0x0070u /* 015d of every valve; no other value works (PROTOCOL.md:626) */
#define ROLE_OWNER       0x0Du
#define ROLE_MEMBER      0x05u
/* The device that drives the boiler, in its own zone, as its owner or not,
 * and in any other (PROTOCOL.md:1670-1725; emu.go initialNodeTable()). */
#define ROLE_SOURCE_OWNER  0x0Bu
#define ROLE_SOURCE_MEMBER 0x03u
#define ROLE_SOURCE        0x02u
/* A document other than a zone's by its number. */
#define DOC_DEVICE  0u
#define DOC_CIRCUIT 0xFFu
#define NO_ZONE     0xFFu
#define OFFSET_MAX  1000 /* the app's range */
/* The cloud's defaults: detection on, 15 minutes; the controller's gains. */
#define WINDOW_S  900u
#define REFRESH_S 900u
#define GAIN_P    1000u
#define GAIN_I    500u
#define GAIN_D    1500u

_Static_assert(ZONE_CONFIG_SAVE_MAX <= KVS_VALUE_MAX, "the store takes it");
_Static_assert(ZONE_CONFIG_SAVE_HEAD == 1u + 8u + 8u + 1u + DEVICE_SLOT_ID_LEN + 1u,
               "zone_config.h");
/* Each value has a header of 4. */
_Static_assert(1184u + 420u + 60u + 3u * 4u + EXCHANGE_SAVE_LEN + SNAPSHOT_LAYOUT_LEN
                       + SYSTEM_SAVE_LEN + 51u + 4u + ZONE_CONFIG_SAVE_MAX + 4u
                       + ZONE_CONFIG_CONTROLLERS_LEN
                   <= KVS_ARENA,
               "beside all else it holds (storage/kvs.h)");
_Static_assert(BRIDGE_DEVICES_MAX == 64u && BRIDGE_ZONES_MAX <= 16u, "a bit per slot");

#define CONTROLLERS ZONE_CONFIG_CONTROLLERS_MAX

static uint64_t ours;        /* devices whose documents are this file's */
static uint16_t untold;      /* zone slots whose devices are to be told, once they can be */
static uint16_t was_unknown; /* zone slots with no known controller as a device was removed */
static uint16_t here;        /* zone slots of zones created here: no server's set-up has them */
static uint8_t  slot_zone[BRIDGE_ZONES_MAX]; /* the zones these are of */
/* What each zone's controller was set to: a place in controllers[], or one of these. What was
 * seen is never put here, but for a zone whose documents this file made from it: they say so
 * from then on. */
#define LINK_AUTO    0xFFu /* nothing: zone_link() works it out */
#define LINK_NONE    0xFEu
#define LINK_UNKNOWN 0xFDu /* zone_link()'s alone */
static uint8_t link_set[BRIDGE_ZONES_MAX];
/* The device that a zone's controller still asks for the zone's demand, though another measures or
 * the zone has another controller: it has not read that yet. It may have left the zone. Else
 * BRIDGE_DEVICE_NONE. */
#define ASKS_GONE 0xFEu /* one that lost its slot, which can be another's by now */
static uint8_t  asks[BRIDGE_ZONES_MAX];
static uint64_t due;                    /* devices that have not read the newest yet ... */
static uint64_t own_read;               /* ... but for the documents that follow their own */
static uint32_t to_follow[CONTROLLERS]; /* and those a controller still has to read: zone
                                         * slots, HOT_BIT */
#define HOT_BIT ((uint32_t)1 << BRIDGE_ZONES_MAX)
static uint64_t served; /* devices reading ours: a later block is ours too */
static uint64_t fresh;  /* told their zone, and it has not run yet: they need its state */
static uint8_t  told[BRIDGE_DEVICES_MAX];
static uint32_t tell_ms;
static bool     tell_timed, dirty;
static uint8_t  tell_next;

/* The home's wall thermostats and wireless receivers: those that are wired are its zone
 * controllers. One stays here while it is not in the network, until its owner removes it. */
#define ID_NOT_SET 0xFFu /* every byte: a free place, or a setting not made; 0 for no device */
static struct {
    uint8_t  iid[8];
    uint16_t interface; /* 015d, 0 not known */
    uint8_t  water_c;   /* 0 not set */
    uint8_t  circuit;   /* 0 none yet */
    uint8_t  flags;
    uint8_t  at; /* the slot it was last in, BRIDGE_DEVICE_NONE once that is not its own */
} controllers[CONTROLLERS];
#define IS_WIRED   0x01u /* the owner says so */
#define IS_SENSOR  0x02u /* the owner says that it only measures */
#define SEEN_WIRED 0x04u
#define HAD_OURS   0x08u /* it was given a document of this file's */
#define OWED       0x10u /* a change it is to hear of once it is back */
#define KEEPS_ZONE 0x20u /* a zone was taken from it, and it has not read that yet */
#define NO_HOT     0x40u /* it switches no hot water */
#define FLAGS_ALL  0x7Fu

/* The home's one device that switches the hot water. */
enum { HOT_NOT_SET, HOT_NONE, HOT_FIRST /* and the controller's place */ };
static uint8_t hot;
static uint8_t control[DEVICE_SLOT_ID_LEN]; /* the one to control it from */
static uint8_t control_at;                  /* the slot it was last in */
static uint8_t others_n, other;             /* devices that could be wired, and are not above */
static bool    due_unsaved;                 /* one has read all, and the record does not say so */

static uint64_t bit(uint8_t dev) {
    return (uint64_t)1 << dev;
}

/* --- What the devices reported ----------------------------------------------------- */
static uint8_t leaving = BRIDGE_DEVICE_NONE; /* zone_config_removal_effects_get(): as if it had */

static bool live(uint8_t dev, uint8_t iid[8]) {
    return dev < BRIDGE_DEVICES_MAX && dev != leaving && device_slot_iid_get(dev, iid);
}

static bool in_zone(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    return zone != 0 && dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->zone == zone
           && live(dev, iid);
}

static bool is_kind(uint8_t dev, enum bridge_device_kind kind) {
    return dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->kind == (uint8_t)kind;
}

/* A wall thermostat and a wireless receiver do the same job: they switch the boiler
 * when a zone calls for heat. */
static bool is_relay(uint8_t dev) {
    return is_kind(dev, BRIDGE_KIND_WALL) || is_kind(dev, BRIDGE_KIND_RECEIVER);
}

static bool all_are(const uint8_t *p, size_t n, uint8_t v) {
    size_t i = 0;
    while (i < n && p[i] == v) {
        i++;
    }
    return i == n;
}

static bool is_used(uint8_t c) {
    return c < CONTROLLERS && !all_are(controllers[c].iid, sizeof controllers[c].iid, ID_NOT_SET);
}

/* The device in the network now, or BRIDGE_DEVICE_NONE. */
static uint8_t controller_dev(uint8_t c) {
    uint8_t iid[8];
    return is_used(c) && live(controllers[c].at, iid)
                   && memcmp(iid, controllers[c].iid, sizeof iid) == 0
               ? controllers[c].at
               : BRIDGE_DEVICE_NONE;
}

/* The device's place, wired or not; CONTROLLERS for none. */
static uint8_t place_of(uint8_t dev) {
    uint8_t c = 0;
    while (c < CONTROLLERS && (dev == BRIDGE_DEVICE_NONE || controller_dev(c) != dev)) {
        c++;
    }
    return c;
}

static bool control_is_set(void) {
    return !all_are(control, sizeof control, ID_NOT_SET) && !all_are(control, sizeof control, 0);
}

/* The device to control the hot water from, or BRIDGE_DEVICE_NONE. */
static uint8_t control_dev(void) {
    uint8_t iid[8], id[DEVICE_SLOT_ID_LEN];
    for (uint8_t i = 0; control_is_set() && i < BRIDGE_DEVICES_MAX; i++) {
        device_slot_id_get(i, id);
        if (live(i, iid) && memcmp(id, control, sizeof id) == 0) {
            return i;
        }
    }
    return BRIDGE_DEVICE_NONE;
}

/* Whether the slot's device is, or was before it left, that one. Its slot can be another's
 * already, and then only the slot tells. */
static bool is_control(uint8_t dev) {
    uint8_t id[DEVICE_SLOT_ID_LEN];
    device_slot_id_get(dev, id);
    return control_is_set()
           && (memcmp(id, control, sizeof id) == 0
               || (control_at == dev && all_are(id, sizeof id, 0)));
}

enum wired { WIRED_NO, WIRED_YES, WIRED_UNKNOWN };
/* The owner's word first: a wall thermostat can be hung up as a sensor. */
static enum wired wired(uint8_t c) {
    const uint8_t f = controllers[c].flags;
    bool          seen;
    if (f & (IS_WIRED | IS_SENSOR)) {
        return f & IS_WIRED ? WIRED_YES : WIRED_NO;
    }
    if (f & SEEN_WIRED) {
        return WIRED_YES;
    }
    return controllers[c].at < BRIDGE_DEVICES_MAX && system_wired_get(controllers[c].at, &seen)
                   && !seen
               ? WIRED_NO
               : WIRED_UNKNOWN;
}

/* The device's place if it is wired, else CONTROLLERS. */
static uint8_t controller_of(uint8_t dev) {
    const uint8_t c = place_of(dev);
    return c < CONTROLLERS && wired(c) == WIRED_YES ? c : CONTROLLERS;
}

/* It may be the controller of a zone. One that the hot water is controlled from is not, unless
 * it is known to be wired. */
static bool may_control(uint8_t c) {
    if (!is_used(c) || wired(c) == WIRED_NO) {
        return false;
    }
    return wired(c) == WIRED_YES
           || !(memcmp(controllers[c].iid + 8u - DEVICE_SLOT_ID_LEN, control, sizeof control) == 0
                || (controllers[c].at < BRIDGE_DEVICES_MAX
                    && bridge_system_hot_water_control_get() == controllers[c].at));
}

/* The slot's zone goes, so what is held of it does. */
static void slot_clear(size_t slot) {
    const uint16_t keep = (uint16_t)~(1u << slot);
    here &= keep;
    untold &= keep;
    was_unknown &= keep;
    link_set[slot] = LINK_AUTO;
    asks[slot]     = BRIDGE_DEVICE_NONE;
}

/* The model gives a zone that is new on the air the slot of one with no devices. */
static void slots_check(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(i);
        const uint8_t             zone = r->used ? r->zone : 0;
        if (slot_zone[i] != zone) {
            dirty        = dirty || slot_zone[i] != 0;
            slot_zone[i] = zone;
            slot_clear(i);
        }
    }
}

/* A free place, else that of one that is lost and that no zone names; CONTROLLERS for none. */
static uint8_t place_free(void) {
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (!is_used(c)) {
            return c;
        }
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (controllers[c].at == BRIDGE_DEVICE_NONE && hot != HOT_FIRST + c
            && memchr(link_set, c, sizeof link_set) == NULL) {
            return c;
        }
    }
    return CONTROLLERS;
}

static bool circuit_taken(uint8_t n) {
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (is_used(c) && controllers[c].circuit == n) {
            return true;
        }
    }
    return false;
}

/* What was seen gives a setting that is missing its first value. */
static void first_values_take(uint8_t c) {
    const uint8_t dev   = controllers[c].at;
    uint8_t       flags = controllers[c].flags;
    uint16_t      id;
    bool          is;
    flags |= system_wired_get(dev, &is) && is ? SEEN_WIRED : 0u;
    flags |= system_has_no_hot_water(dev) ? NO_HOT : 0u;
    if (system_is_blank(dev)) {
        flags &= (uint8_t)~KEEPS_ZONE; /* it was reset */
    }
    if (flags != controllers[c].flags) {
        controllers[c].flags = flags;
        dirty                = true;
    }
    if (controllers[c].interface == 0 && bridge_device_interface_get(dev, &id)) {
        controllers[c].interface = id;
        dirty                    = true;
    }
    /* Not one that another has by this bridge's documents: then it gets one of its own, circuit().
     */
    const uint8_t n = system_circuit_number_get(dev);
    if (controllers[c].circuit == 0 && n != 0 && !circuit_taken(n)) {
        controllers[c].circuit = n;
        dirty                  = true;
    }
}

/* Every wall thermostat and wireless receiver of the network has its place, and what was seen
 * of it. Not while a removal is being tried out: that must leave no trace. */
static void begin(void) {
    uint8_t iid[8], dev;
    if (!snapshot_is_checked() || leaving != BRIDGE_DEVICE_NONE) {
        return;
    }
    slots_check();
    others_n = 0;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (!live(i, iid)) {
            continue;
        }
        uint8_t c = 0;
        while (c < CONTROLLERS && memcmp(controllers[c].iid, iid, sizeof iid) != 0) {
            c++;
        }
        if (c == CONTROLLERS && is_relay(i) && (c = place_free()) < CONTROLLERS) {
            memset(&controllers[c], 0, sizeof controllers[c]);
            memcpy(controllers[c].iid, iid, sizeof iid);
            controllers[c].at = BRIDGE_DEVICE_NONE;
        }
        if (c < CONTROLLERS) {
            dirty             = dirty || controllers[c].at != i;
            controllers[c].at = i;
            first_values_take(c);
        } else if (is_relay(i) || is_kind(i, BRIDGE_KIND_NONE)) {
            others_n++;
            other = i;
        }
    }
    if (hot == HOT_NOT_SET && bridge_system_hot_water_device_get(&dev)
        && controller_of(dev) < CONTROLLERS) {
        hot   = (uint8_t)(HOT_FIRST + place_of(dev));
        dirty = true;
    }
    dev = bridge_system_hot_water_control_get();
    if (all_are(control, sizeof control, ID_NOT_SET) && live(dev, iid)) {
        device_slot_id_get(dev, control);
        dirty = true;
    }
    dev = control_dev();
    if (dev != BRIDGE_DEVICE_NONE && dev != control_at) {
        control_at = dev;
        dirty      = true;
    }
}

/* What the documents of a server that ran the home before say of the zone: the one that heats
 * it, none, or LINK_UNKNOWN as they were not all seen. */
static uint8_t link_seen(size_t slot) {
    uint8_t by  = LINK_NONE;
    bool    any = false, all = others_n == 0;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        uint32_t zones = 0;
        if (!may_control(c)) {
            continue;
        }
        any = true;
        all = controllers[c].at < BRIDGE_DEVICES_MAX
              && bridge_device_zones_heated_get(controllers[c].at, &zones) && all;
        if (zones >> slot & 1u) {
            if (by != LINK_NONE) {
                return LINK_UNKNOWN;
            }
            by = c;
        }
    }
    return by != LINK_NONE || (any && all) ? by : LINK_UNKNOWN;
}

/* A controller that was removed, or only measures, is none: its zones go on by themselves. */
static uint8_t link_left(uint8_t link) {
    return link < CONTROLLERS
                   && (wired(link) == WIRED_NO
                       || (leaving != BRIDGE_DEVICE_NONE && controllers[link].at == leaving))
               ? LINK_NONE
               : link;
}

/* The zone's controller but for a thermostat in it: what was set; what a server had; the home's
 * only one. */
static uint8_t link_base(size_t slot) {
    const uint8_t set   = link_set[slot];
    uint8_t       found = LINK_NONE, link;
    unsigned      n     = others_n - (others_n != 0 && other == leaving ? 1u : 0u);
    link = set == LINK_AUTO ? here >> slot & 1u ? LINK_UNKNOWN : link_seen(slot) : set;
    if (link == LINK_UNKNOWN) {
        for (uint8_t c = 0; c < CONTROLLERS; c++) {
            if (may_control(c) && (leaving == BRIDGE_DEVICE_NONE || controllers[c].at != leaving)) {
                found = c;
                n++;
            }
        }
        link = n == 0                                                       ? LINK_NONE
               : n == 1u && found != LINK_NONE && wired(found) == WIRED_YES ? found
                                                                            : LINK_UNKNOWN;
    }
    return link_left(link);
}

/* The zone's controller: its place, LINK_NONE or LINK_UNKNOWN. A wired thermostat in the zone
 * is it. While it is not known whether one there is wired, what was set stands, so that a zone
 * in use does not lose its controller; its edits wait (editable()). */
static uint8_t zone_link(size_t slot) {
    const uint8_t zone  = bridge_zone_slot_get(slot)->zone;
    uint8_t       found = LINK_NONE;
    bool          asked = false;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        const uint8_t at = is_used(c) ? controllers[c].at : BRIDGE_DEVICE_NONE;
        if (at >= BRIDGE_DEVICES_MAX || at == leaving || !is_kind(at, BRIDGE_KIND_WALL)
            || bridge_device_get(at)->zone != zone) {
            continue;
        }
        if (wired(c) == WIRED_YES) {
            if (found != LINK_NONE) {
                return LINK_UNKNOWN; /* two, which a server would not have */
            }
            found = c;
        }
        asked = asked || wired(c) == WIRED_UNKNOWN;
    }
    if (found != LINK_NONE) {
        return found;
    }
    return asked && link_set[slot] == LINK_AUTO ? LINK_UNKNOWN : link_base(slot);
}

static size_t slot_of(uint8_t zone) {
    size_t i = 0;
    while (i < BRIDGE_ZONES_MAX
           && !(bridge_zone_slot_get(i)->used && bridge_zone_slot_get(i)->zone == zone)) {
        i++;
    }
    return i;
}

/* zone_link() by the zone's number. */
static uint8_t link_of(uint8_t zone) {
    const size_t i = slot_of(zone);
    return i < BRIDGE_ZONES_MAX ? zone_link(i) : LINK_NONE;
}

static void choose(size_t slot, uint8_t link) {
    dirty          = dirty || link_set[slot] != link;
    link_set[slot] = link;
}

static bool switches_hot_water(uint8_t c) {
    return c < CONTROLLERS && hot == HOT_FIRST + c;
}

static unsigned members(uint8_t zone) {
    unsigned n = 0;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        n += in_zone(i, zone);
    }
    return n;
}

static bool offset_known(uint8_t dev) {
    int16_t c100;
    return is_kind(dev, BRIDGE_KIND_RECEIVER)  /* it measures nothing */
           || is_kind(dev, BRIDGE_KIND_SENSOR) /* taken as 0: its readings do not tell it */
           || bridge_device_offset_get(dev, &c100);
}

/* Its circuit's document as it was seen, with the owner's water temperature. */
static bool water_is_known(uint8_t c) {
    const uint8_t *doc;
    size_t         n;
    return controllers[c].water_c != 0
           || bridge_device_circuit_get(controller_dev(c), &doc, &n) != 0;
}

/* It may have records of zones that nobody knows of: it has documents, not this bridge's, and
 * they were not seen. */
static bool may_hold_others(uint8_t c) {
    uint32_t      zones;
    const uint8_t at = controllers[c].at;
    return !(controllers[c].flags & HAD_OURS)
           && (at >= BRIDGE_DEVICES_MAX
               || (!system_is_blank(at) && !bridge_device_zones_heated_get(at, &zones)));
}

/* The controller has a record of the zone, or may have one, and would go on with its last call
 * for heat once the zone has another. had: the zone's controller before. */
static bool holds(uint8_t c, size_t slot, uint8_t had) {
    uint32_t zones = 0;
    if (c == had) {
        return true;
    }
    if (!is_used(c) || wired(c) != WIRED_YES) {
        return false;
    }
    if (had == LINK_UNKNOWN && may_hold_others(c)) {
        return true;
    }
    if (!(controllers[c].flags & HAD_OURS) && !(here >> slot & 1u)
        && controllers[c].at < BRIDGE_DEVICES_MAX) {
        (void)bridge_device_zones_heated_get(controllers[c].at, &zones);
    }
    return zones >> slot & 1u;
}

/* With this zone it heats more than it is made for: one of them may call for heat unheard. */
static bool is_too_many(uint8_t c, uint8_t zone) {
    unsigned n = 0;
    for (size_t i = 0; c < CONTROLLERS && i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        n += r->used && r->zone != zone && members(r->zone) != 0 && zone_link(i) == c;
    }
    return n >= BRIDGE_CONTROLLER_ZONES_ADVISED;
}

#define NEEDS_DEVICE 0x80u /* it is not in the network */
/* It may go on heating by the documents it has, a server's or this bridge's. */
static bool can_go_on(uint8_t c) {
    return (controllers[c].flags & (HAD_OURS | KEEPS_ZONE))
           || controllers[c].at >= BRIDGE_DEVICES_MAX || !system_is_blank(controllers[c].at);
}

/* What is missing for a controller's documents: a record for each zone names its measuring
 * device too. but: a zone whose measuring device is about to be set, or 0. */
static uint8_t needs(uint8_t c, uint8_t but) {
    const uint8_t dev = controller_dev(c);
    uint8_t       n   = 0;
    if (dev == BRIDGE_DEVICE_NONE) {
        return NEEDS_DEVICE;
    }
    n |= controllers[c].interface == 0 ? BRIDGE_CONTROLLER_NEEDS_INTERFACE : 0u;
    n |= !water_is_known(c) ? BRIDGE_CONTROLLER_NEEDS_WATER_MAX : 0u;
    n |= hot == HOT_NOT_SET && !(controllers[c].flags & NO_HOT) ? BRIDGE_CONTROLLER_NEEDS_HOT_WATER
                                                                : 0u;
    n |= !system_home_get(NULL) || !offset_known(dev) ? BRIDGE_CONTROLLER_NEEDS_REPORTS : 0u;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used || members(r->zone) == 0) {
            continue;
        }
        const uint8_t link = zone_link(i);
        if (link == c && r->zone != but && !in_zone(r->measuring, r->zone)
            && (leaving == BRIDGE_DEVICE_NONE || r->measuring != leaving)) {
            n |= BRIDGE_CONTROLLER_NEEDS_REPORTS;
        }
        if (link == LINK_UNKNOWN && may_hold_others(c)) {
            n |= BRIDGE_CONTROLLER_NEEDS_ZONES;
        }
    }
    return n;
}

/* What an edit is refused with whatever its zone. Before the devices are known an edit could
 * not be kept whole (save()), and a zone with devices would look empty. */
static enum zone_config_rc network(void) {
    uint8_t iid[8];
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    /* The home has a number, and soon tells it. */
    for (uint8_t i = 0; !system_home_get(NULL) && i < BRIDGE_DEVICES_MAX; i++) {
        if (is_relay(i) && live(i, iid) && !system_is_blank(i)) {
            return ZONE_CONFIG_NOT_LEARNED;
        }
    }
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_check(void) {
    begin();
    return network();
}

/* No device of the zones an edit touches would lose its offset. */
static bool offsets_known(uint8_t zone, uint8_t other_zone, uint8_t dev) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if ((i == dev || in_zone(i, zone) || in_zone(i, other_zone)) && !offset_known(i)) {
            return false;
        }
    }
    return true;
}

/* Whether the zones can be edited, with dev, which may be in neither. */
static enum zone_config_rc editable(uint8_t zone, uint8_t other_zone, uint8_t dev) {
    const enum zone_config_rc rc = network();
    uint8_t                   iid[8];
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (live(i, iid) && is_kind(i, BRIDGE_KIND_NONE)
            && (i == dev || in_zone(i, zone) || in_zone(i, other_zone))) {
            return ZONE_CONFIG_UNKNOWN_KIND;
        }
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (!is_kind(i, BRIDGE_KIND_WALL) || !live(i, iid)
            || !(i == dev || in_zone(i, zone) || in_zone(i, other_zone))) {
            continue;
        }
        const uint8_t c = place_of(i);
        if (c == CONTROLLERS) {
            return ZONE_CONFIG_FULL;
        }
        if (wired(c) == WIRED_UNKNOWN) {
            return ZONE_CONFIG_CONTROLLER_NOT_KNOWN;
        }
        /* What a wall thermostat that only measures is to be sent was never seen, nor what a
         * second one in a zone is. */
        if (wired(c) == WIRED_NO || (i != dev && link_of(bridge_device_get(i)->zone) != c)) {
            return ZONE_CONFIG_WALL;
        }
    }
    /* A wired thermostat becomes the controller of the zone that it comes to. */
    if ((zone != 0 && controller_of(dev) == CONTROLLERS && link_of(zone) == LINK_UNKNOWN)
        || (other_zone != 0 && link_of(other_zone) == LINK_UNKNOWN)) {
        return ZONE_CONFIG_CONTROLLER_NOT_KNOWN;
    }
    return offsets_known(zone, other_zone, dev) ? ZONE_CONFIG_OK : ZONE_CONFIG_NOT_LEARNED;
}

/* The zone's last call for heat may be this device's: it measures there, or did when its
 * controller last read, or nobody else is left who does. */
static bool measures(uint8_t zone, uint8_t dev) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    return r != NULL && in_zone(dev, zone)
           && (members(zone) == 1u || r->measuring == dev || !in_zone(r->measuring, zone)
               || asks[slot_of(zone)] == dev);
}

/* If the device left the zone, the controller would go on asking it, and could not be told of
 * the next one: the boiler could stay on with the last call for heat. */
static bool strands(uint8_t zone, uint8_t dev) {
    const uint8_t c = link_of(zone);
    return c < CONTROLLERS && measures(zone, dev) && can_go_on(c) && needs(c, 0) != 0;
}

/* Before the zone's measuring device changes: whom may a controller go on asking
 * until it has read? Which one that is does not matter, nor need it be known. */
static void asks_keep(uint8_t zone, uint8_t dev) {
    const size_t slot = slot_of(zone);
    for (uint8_t c = 0; c < CONTROLLERS && asks[slot] == BRIDGE_DEVICE_NONE; c++) {
        if (is_used(c) && can_go_on(c)) {
            asks[slot] = dev;
            dirty      = true;
        }
    }
}

/* The device that measures the zone: the one that does now, else a wireless sensor, else a wall
 * thermostat, else the first. One must: no device takes it over by itself. The order is freedo's
 * (PROTOCOL.md:1713-1724); what a server of tado's does then was never seen. */
static uint8_t elect(uint8_t zone) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    if (r == NULL) {
        return BRIDGE_DEVICE_NONE;
    }
    if (in_zone(r->measuring, zone)) {
        return r->measuring;
    }
    static const enum bridge_device_kind first[] = {BRIDGE_KIND_SENSOR, BRIDGE_KIND_WALL};
    uint8_t                              any     = BRIDGE_DEVICE_NONE;
    for (size_t k = 0; k < sizeof first / sizeof first[0]; k++) {
        for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
            if (!in_zone(i, zone)) {
                continue;
            }
            if (is_kind(i, first[k])) {
                return i;
            }
            any = any == BRIDGE_DEVICE_NONE ? i : any;
        }
    }
    return any;
}

/* --- Documents -------------------------------------------------------------------- */
/* A document is made twice, never held: first for its length and its ETag
 * (FNV-1a, 64 bits, as freedo's), then for the block that was asked for. */
struct sink {
    size_t   at;
    uint64_t hash;
    size_t   from, cap, n;
    uint8_t *out; /* NULL: only the length and the hash */
};

static void put(struct sink *s, const void *b, size_t n) {
    const uint8_t *p = b;
    for (size_t i = 0; i < n; i++, s->at++) {
        s->hash = (s->hash ^ p[i]) * 0x100000001B3u;
        if (s->out && s->at >= s->from && s->n < s->cap) {
            s->out[s->n++] = p[i];
        }
    }
}

static void put_tlv(struct sink *s, uint16_t tag, const void *v, size_t n) {
    const uint8_t h[3] = {(uint8_t)(tag >> 8), (uint8_t)tag, (uint8_t)n};
    put(s, h, sizeof h);
    put(s, v, n);
}

static void put_u8(struct sink *s, uint16_t tag, uint8_t v) {
    put_tlv(s, tag, &v, 1);
}

static void put_u16(struct sink *s, uint16_t tag, uint16_t v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    put_tlv(s, tag, b, 2);
}

static void put_iid_uri(struct sink *s, uint16_t tag, const uint8_t d[8], const char *what) {
    char t[56];
    int  n = snprintf(t,
                      sizeof t,
                      "coap://[fe80:0:0:0:%x:%x:%x:%x]/z/%s",
                      (unsigned)(d[0] << 8 | d[1]),
                      (unsigned)(d[2] << 8 | d[3]),
                      (unsigned)(d[4] << 8 | d[5]),
                      (unsigned)(d[6] << 8 | d[7]),
                      what);
    put_tlv(s, tag, t, (size_t)n);
}

static void put_uri(struct sink *s, uint16_t tag, uint8_t dev, const char *what) {
    uint8_t d[8] = {0};
    (void)live(dev, d);
    put_iid_uri(s, tag, d, what);
}

static void put_record(struct sink *s, uint8_t role, uint8_t zone) {
    const uint8_t rec[2] = {role, zone};
    put_tlv(s, 0x015E, rec, sizeof rec);
}

/* The device that the hot water of dev is controlled from, or BRIDGE_DEVICE_NONE. */
static uint8_t hot_water_control(uint8_t dev) {
    return switches_hot_water(place_of(dev)) ? control_dev() : BRIDGE_DEVICE_NONE;
}

/* The number of its circuit, which its zones' documents name and it asks with. One that was
 * not seen gets the lowest that no other has. */
static uint8_t circuit(uint8_t c) {
    for (uint8_t n = 1; controllers[c].circuit == 0; n++) {
        if (!circuit_taken(n)) {
            controllers[c].circuit = n;
            dirty                  = true;
        }
    }
    return controllers[c].circuit;
}

/* A record for each zone that a controller heats; the hot water's is first, as the
 * cloud's. */
static void put_controller_records(struct sink *s, uint8_t c, uint8_t dev) {
    if (switches_hot_water(c)) {
        put_record(s, ROLE_OWNER, 0);
    }
    for (uint8_t z = 1; z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
        const struct bridge_zone *r = bridge_zone_get(z);
        if (r != NULL && members(z) != 0 && link_of(z) == c) {
            put_record(s,
                       !in_zone(dev, z)      ? ROLE_SOURCE
                       : r->measuring == dev ? ROLE_SOURCE_OWNER
                                             : ROLE_SOURCE_MEMBER,
                       z);
        }
    }
}

/* The device's own document, in the cloud's order (build_resources.go
 * configDocDefaults()). */
static void device_document(struct sink *s, uint8_t dev) {
    const struct bridge_device *d      = bridge_device_get(dev);
    const struct bridge_zone   *r      = bridge_zone_get(d->zone);
    const bool                  valve  = d->kind == BRIDGE_KIND_VALVE;
    const uint8_t               c      = controller_of(dev);
    const bool                  wall   = c < CONTROLLERS;
    uint32_t                    number = 0;
    int16_t                     offset;
    (void)system_home_get(&number);
    put_u8(s, 0x0143, 0);
    if (d->kind != BRIDGE_KIND_RECEIVER) {
        put_u16(s, 0x0140, bridge_device_offset_get(dev, &offset) ? (uint16_t)offset : 0u);
    }
    if (valve || wall) {
        put_u16(s, 0x015D, valve ? VALVE_ID : controllers[c].interface);
    }
    const uint8_t h[4] = {
        (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number};
    put_tlv(s, 0x015C, h, sizeof h);
    put_u8(s, 0x02B3, 0);
    if (valve) {
        put_u16(s, 0x021A, 0);
        put_u8(s, 0x0149, 0);
    }
    if (wall) {
        put_controller_records(s, c, dev);
    } else {
        put_record(s, r && r->measuring == dev ? ROLE_OWNER : ROLE_MEMBER, d->zone);
    }
    put_u16(s, 0x0158, wall ? 0u : 0x0200u);
}

/* As it was seen, as not all its tags are known, with the owner's 2040 for its own. */
static void circuit_document(struct sink *s, uint8_t c) {
    const uint8_t *doc;
    size_t         n;
    (void)bridge_device_circuit_get(controller_dev(c), &doc, &n);
    if (controllers[c].water_c == 0) {
        put(s, doc, n);
        return;
    }
    put_u16(s, TAG_WATER_MAX, (uint16_t)(controllers[c].water_c * 100u));
    for (size_t i = 0; i + 3u <= n && i + 3u + doc[i + 2] <= n; i += 3u + doc[i + 2]) {
        if ((doc[i] << 8 | doc[i + 1]) != TAG_WATER_MAX) {
            put(s, doc + i, 3u + (size_t)doc[i + 2]);
        }
    }
}

/* What else the ETag of a controller's document stands for.
 * It reads the circuit's document, and follows another owner of a zone,
 * only after a new document of its own (emu.go flowETagInput(),
 * measureETagInput()). */
static void put_controller_etag(struct sink *s, uint8_t c, uint8_t dev) {
    const uint8_t n = circuit(c);
    put(s, &n, 1);
    circuit_document(s, c);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && members(r->zone) != 0 && zone_link(i) == c) {
            put(s, &r->zone, 1);
            put_uri(s, 0x6040, r->measuring, "p");
        }
    }
    const uint8_t from = hot_water_control(dev);
    if (from != BRIDGE_DEVICE_NONE) {
        put_uri(s, 0x8000, from, "s");
    }
}

/* One entry for each device of the zone, its owner first. */
static void put_members(struct sink *s, uint16_t tag, uint8_t zone, const char *what, bool valves) {
    uint8_t owner = bridge_zone_get(zone)->measuring;
    for (unsigned i = 0; i <= BRIDGE_DEVICES_MAX; i++) {
        uint8_t dev = i == 0 ? owner : (uint8_t)(i - 1u);
        if (!in_zone(dev, zone) || (i != 0 && dev == owner)
            || (valves && bridge_device_get(dev)->kind != BRIDGE_KIND_VALVE)) {
            continue;
        }
        put_uri(s, tag, dev, what);
    }
}

/* The zone's document. */
static void zone_document(struct sink *s, uint8_t zone) {
    const uint8_t owner  = bridge_zone_get(zone)->measuring;
    const uint8_t c      = link_of(zone);
    const bool    heated = c < CONTROLLERS;
    put_u8(s, 0x6020, 1);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, owner, "s");
    put_members(s, 0x8200, zone, "cpe", true);
    put_members(s, 0x8400, zone, "p", false);
    if (heated && !in_zone(controller_dev(c), zone)) {
        put_iid_uri(s, 0x8000, controllers[c].iid, "s"); /* also while it is not in the network */
    }
    put_members(s, 0x8000, zone, "s", false);
    if (heated) {
        put_u8(s, 0x6060, circuit(c));
    }
    put_uri(s, 0x6040, owner, "p");
    put_u16(s, 0x6080, GAIN_P);
    put_u16(s, 0x60A0, GAIN_I);
    put_u16(s, 0x60C0, GAIN_D);
    put_u8(s, 0x60E0, 1);
    put_u16(s, 0x62C0, WINDOW_S);
    put_u16(s, 0x6380, REFRESH_S);
}

/* The hot water's, which dev switches (the cloud names it twice). With a second
 * device to control it from no document was captured: that one is named as the
 * member of a zone is, and keeps its own documents. */
static void hot_water_document(struct sink *s, uint8_t dev) {
    put_u8(s, 0x6020, 2);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, dev, "s");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8000, dev, "s");
    const uint8_t from = hot_water_control(dev);
    if (from != BRIDGE_DEVICE_NONE) {
        put_uri(s, 0x8400, from, "p");
        put_uri(s, 0x8000, from, "s");
    }
}

/* what: DOC_DEVICE the device's own, DOC_CIRCUIT, or a zone's number.
 * Returns the whole length; n bytes of it from from on are in out. */
static size_t document(uint8_t  dev,
                       uint8_t  what,
                       uint8_t  etag[ETAG_LEN],
                       size_t   from,
                       uint8_t *out,
                       size_t   cap,
                       size_t  *n) {
    struct sink s = {.hash = 0xCBF29CE484222325u};
    for (unsigned pass = 0; pass < 2u; pass++) {
        if (pass == 1u) {
            if (what == DOC_DEVICE && controller_of(dev) < CONTROLLERS) {
                put_controller_etag(&s, controller_of(dev), dev);
            }
            for (unsigned i = 0; i < ETAG_LEN; i++) {
                etag[i] = (uint8_t)(s.hash >> (56u - 8u * i));
            }
            s = (struct sink){.from = from, .cap = cap, .out = out};
        }
        if (what == DOC_CIRCUIT) {
            circuit_document(&s, controller_of(dev));
        } else if (what == EXCHANGE_HOT_WATER) {
            hot_water_document(&s, dev);
        } else if (what != DOC_DEVICE) {
            zone_document(&s, what);
        } else {
            device_document(&s, dev);
        }
    }
    *n = s.n;
    return s.at;
}

/* --- Requests --------------------------------------------------------------------- */
static bool option(const struct coap_msg *m, unsigned want, const uint8_t **v, size_t *vl) {
    size_t   pos = 0;
    unsigned num = 0;
    while (coap_next_option(m, &pos, &num, v, vl)) {
        if (num == want) {
            return true;
        }
    }
    return false;
}

/* N in h/<home>/<z or c>/<N>/<what>, EXCHANGE_HOT_WATER for zone 0, or
 * NO_ZONE. */
static uint8_t number_path(const struct coap_msg *m, char plane, const char *what) {
    size_t         pos = 0, vl;
    unsigned       num = 0, n = 0, z = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num != COAP_OPT_URI_PATH) {
            continue;
        }
        bool ok = true;
        if (n == 0) {
            ok = vl == 1u && v[0] == 'h';
        } else if (n == 2u) {
            ok = vl == 1u && v[0] == (uint8_t)plane;
        } else if (n == 3u) {
            ok = vl >= 1u && vl <= 2u;
            for (size_t i = 0; ok && i < vl; i++) {
                ok = v[i] >= '0' && v[i] <= '9';
                z  = z * 10u + (unsigned)(v[i] - '0');
            }
        } else if (n == 4u) {
            ok = vl == strlen(what) && memcmp(v, what, vl) == 0;
        } else {
            ok = n == 1u;
        }
        if (!ok) {
            return NO_ZONE;
        }
        n++;
    }
    return n != 5u ? NO_ZONE : (uint8_t)(z == 0 ? EXCHANGE_HOT_WATER : z);
}

static uint8_t zone_path(const struct coap_msg *m, const char *what) {
    return number_path(m, 'z', what);
}

/* d/<serial>/config */
static bool device_path(const struct coap_msg *m) {
    size_t         pos = 0, vl;
    unsigned       num = 0, n = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num == COAP_OPT_URI_PATH) {
            if ((n == 0 && !(vl == 1u && v[0] == 'd'))
                || (n == 2u && !(vl == 6u && memcmp(v, "config", 6) == 0))) {
                return false;
            }
            n++;
        }
    }
    return n == 3u;
}

/* Whether the device has a record for the zone: its own, and for a controller every zone it
 * heats. */
static bool has_zone(uint8_t dev, uint8_t z) {
    if (z == NO_ZONE) {
        return false;
    }
    if (z == EXCHANGE_HOT_WATER) {
        return switches_hot_water(place_of(dev));
    }
    const uint8_t c = controller_of(dev);
    return in_zone(dev, z)
           || (c < CONTROLLERS && bridge_zone_get(z) != NULL && members(z) != 0 && link_of(z) == c);
}

static void due_add(uint8_t dev) {
    due |= bit(dev);
    own_read &= ~bit(dev);
    told[dev] = 0;
    dirty     = true;
}

/* The device has read one of its documents to the end, or holds the newest. It is done
 * once it has read its own and then the others that one names. */
static void read_done(uint8_t dev, uint8_t what) {
    const uint8_t c = controller_of(dev);
    if (!(due & bit(dev))) {
        return;
    }
    if (what == DOC_DEVICE) {
        own_read |= bit(dev);
        if (c < CONTROLLERS) {
            to_follow[c] = switches_hot_water(c) ? HOT_BIT : 0u;
            for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
                const struct bridge_zone *r = bridge_zone_slot_get(i);
                to_follow[c] |= r->used && has_zone(dev, r->zone) ? (uint32_t)1 << i : 0u;
            }
        }
        return;
    }
    if (!(own_read & bit(dev))) {
        return;
    }
    if (c < CONTROLLERS && what != DOC_CIRCUIT) {
        to_follow[c] &= ~(what == EXCHANGE_HOT_WATER ? HOT_BIT : (uint32_t)1 << slot_of(what));
    }
    if (c == CONTROLLERS || to_follow[c] == 0) {
        due &= ~bit(dev);
        told[dev]   = 0;
        due_unsaved = true;
    }
}

/* The zones that are this controller's by what was seen are so by its documents from now on:
 * another device that comes later does not put that in question. */
static void take(size_t slot, uint8_t c);
static void links_keep(uint8_t c) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && link_set[i] == LINK_AUTO && members(r->zone) != 0 && zone_link(i) == c) {
            take(i, c);
        }
    }
}

static bool any_ours(uint8_t zone) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if ((ours & bit(i)) && in_zone(i, zone)) {
            return true;
        }
    }
    return false;
}

static bool
answer_document(uint8_t dev, uint8_t what, const struct coap_msg *m, uint8_t *out, size_t *len) {
    const uint8_t     *tag;
    size_t             tl  = 0;
    uint32_t           num = 0;
    bool               more;
    const bool         sensor = bridge_device_get(dev)->kind == BRIDGE_KIND_SENSOR;
    const unsigned     max    = sensor ? SENSOR_SZX : BLOCK_SZX;
    unsigned           szx    = max;
    enum coap_block_rc b      = coap_block(m, COAP_OPT_BLOCK2, &num, &more, &szx);
    const bool         held   = option(m, COAP_OPT_ETAG, &tag, &tl) && tl != 0;
    /* A device that holds a document keeps it unless it is one of ours to
     * change; one that holds none was reset or is new. */
    if (b == COAP_BLOCK_BAD || (!(ours & bit(dev)) && (num != 0 ? !(served & bit(dev)) : held))) {
        return false;
    }
    uint8_t body[128], etag[ETAG_LEN];
    size_t  n;
    if (b == COAP_BLOCK_NONE) {
        num = 0;
        szx = max;
    } else if (szx > max) {
        num = sensor ? num : num << (szx - max);
        szx = max;
    }
    const size_t size = (size_t)16u << szx, from = (size_t)num * size;
    const size_t whole = document(dev, what, etag, from, body, size, &n);
    const bool   same  = num == 0 && held && tl == ETAG_LEN && memcmp(tag, etag, ETAG_LEN) == 0;
    struct coap_writer w;
    if (!same && num != 0 && from >= whole) {
        return false;
    }
    coap_begin(&w,
               out,
               ZONE_CONFIG_ANSWER_MAX,
               COAP_ACK,
               same ? COAP_VALID : COAP_CONTENT,
               m->mid,
               m->token,
               m->tkl);
    coap_option(&w, COAP_OPT_ETAG, etag, ETAG_LEN);
    more = from + n < whole;
    if (b != COAP_BLOCK_NONE || more) {
        uint8_t v[3];
        size_t  vl = coap_block1_put(num, more && !same, szx, v); /* the same form in Block2 */
        coap_option(&w, COAP_OPT_BLOCK2, v, vl);
    }
    if (!same) {
        coap_payload(&w, body, n);
        served |= bit(dev);
        if (what == DOC_DEVICE) {
            fresh |= bit(dev);
        }
        const uint8_t c = controller_of(dev);
        if (what == DOC_DEVICE && c < CONTROLLERS) {
            const uint8_t f = (uint8_t)((controllers[c].flags | HAD_OURS) & ~KEEPS_ZONE);
            dirty           = dirty || controllers[c].flags != f;
            links_keep(c);
            controllers[c].flags = f;
        }
    }
    const uint8_t own = controller_of(dev);
    if (same && what == DOC_DEVICE && own < CONTROLLERS && (controllers[own].flags & KEEPS_ZONE)) {
        controllers[own].flags &= (uint8_t)~KEEPS_ZONE; /* it got the zone back before it read */
        dirty = true;
    }
    if (same || !more) {
        /* Its own document made it start over, and the zone's says whom to ask from now on. */
        const size_t slot = slot_of(what);
        if (slot < BRIDGE_ZONES_MAX && asks[slot] != BRIDGE_DEVICE_NONE && own < CONTROLLERS
            && zone_link(slot) == own && (~due | own_read) & bit(dev)) {
            asks[slot] = BRIDGE_DEVICE_NONE;
            dirty      = true;
        }
        /* An emptied zone is in it no more, and has no document to follow. */
        for (size_t i = 0; what == DOC_DEVICE && own < CONTROLLERS && i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *r = bridge_zone_slot_get(i);
            if (asks[i] != BRIDGE_DEVICE_NONE && r->used && members(r->zone) == 0
                && zone_link(i) == own) {
                asks[i] = BRIDGE_DEVICE_NONE;
                dirty   = true;
            }
        }
        read_done(dev, what);
    }
    *len = w.overflow ? 0u : w.len;
    return *len != 0;
}

bool zone_config_document_answer(uint8_t                dev,
                                 const struct coap_msg *m,
                                 uint8_t                out[ZONE_CONFIG_ANSWER_MAX],
                                 size_t                *len) {
    *len = 0;
    if (dev >= BRIDGE_DEVICES_MAX || m->type != COAP_CON) {
        return false;
    }
    begin();
    const struct bridge_device *d = bridge_device_get(dev);
    const uint8_t               c = controller_of(dev);
    if (m->code == COAP_PUT) {
        const uint8_t own = d->zone != 0 ? d->zone : EXCHANGE_HOT_WATER;
        if (zone_path(m, "act") == own || zone_path(m, "overlay") == own) {
            fresh &= ~bit(dev); /* its zone runs */
        }
        return false;
    }
    if (m->code != COAP_GET || d->kind == BRIDGE_KIND_NONE) {
        return false;
    }
    if (c < CONTROLLERS) {
        /* Its boiler interface starts only once it has this one, whoever
         * its own document came from, or its zones' (PROTOCOL.md:639-645). */
        const uint8_t n = number_path(m, 'c', "config");
        if (n != NO_ZONE && n != EXCHANGE_HOT_WATER && water_is_known(c)
            && (n == circuit(c) || n == system_circuit_number_get(dev))) {
            return answer_document(dev, DOC_CIRCUIT, m, out, len);
        }
    }
    if ((d->zone == 0 && c == CONTROLLERS) || !system_home_get(NULL) || network() != ZONE_CONFIG_OK
        || !offset_known(dev) || (c < CONTROLLERS ? needs(c, 0) != 0 : is_relay(dev))) {
        return false;
    }
    const struct bridge_zone *r = bridge_zone_get(d->zone);
    if (d->zone != 0
        && (r == NULL
            || !in_zone(r->measuring, d->zone)
            /* Those that have this bridge's documents already were told of none. */
            || (link_of(d->zone) == LINK_UNKNOWN && !any_ours(d->zone)))) {
        return false;
    }
    if (device_path(m)) {
        return answer_document(dev, DOC_DEVICE, m, out, len);
    }
    uint8_t z = zone_path(m, "config");
    if (has_zone(dev, z)) {
        return answer_document(dev, z, m, out, len);
    }
    z = zone_path(m, "s");
    if ((fresh & bit(dev)) && has_zone(dev, z)) {
        /* A device in a new zone has no state for it, and one that moved
         * has its old zone's. */
        uint8_t            b[EXCHANGE_BLOCK_MAX];
        size_t             n = exchange_state_get(z, b);
        struct coap_writer w;
        if (n == 0) {
            return false;
        }
        coap_begin(
            &w, out, ZONE_CONFIG_ANSWER_MAX, COAP_ACK, COAP_CONTENT, m->mid, m->token, m->tkl);
        coap_payload(&w, b, n);
        *len = w.overflow ? 0u : w.len;
        return *len != 0;
    }
    return false;
}

/* --- Commands --------------------------------------------------------------------- */
static bool name_good(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= BRIDGE_ZONE_NAME_MAX) {
        return false;
    }
    for (; *s; s++) {
        if ((unsigned char)*s < 0x20u || *s == 0x7F) {
            return false;
        }
    }
    return true;
}

/* The exchange takes these devices' zones from here, not from their reports. Not while an
 * offset is still to be learned, as it is learned only from a device that is not placed. */
static void placed_tell(void) {
    uint64_t devs = ours;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        /* A thermostat in no zone was lost, and says itself which is its own. */
        const bool lost = bridge_device_get(i)->zone == 0 && is_kind(i, BRIDGE_KIND_WALL);
        devs &= offset_known(i) && !lost ? ~(uint64_t)0 : ~bit(i);
    }
    exchange_zones_read(devs);
}

/* The controller is to read its documents again, once it can. */
static void controller_tell(uint8_t c) {
    const uint8_t dev = controller_dev(c);
    dirty             = true;
    if (dev == BRIDGE_DEVICE_NONE) {
        controllers[c].flags |= OWED;
        return;
    }
    controllers[c].flags &= (uint8_t)~OWED;
    ours |= bit(dev);
    due_add(dev);
    placed_tell();
}

static void controller_edited(uint8_t c) {
    if (controller_dev(c) != BRIDGE_DEVICE_NONE) {
        links_keep(c);
    }
    controller_tell(c);
}

/* Whether the controller hears that a zone is taken from it: it can be told, or has nothing to
 * go on with. If not it is to hear later, and the owner knows (BRIDGE_EFFECT_HEAT_STAYS). */
static bool can_let_go(uint8_t c, uint8_t but_needs) {
    return controller_dev(c) == BRIDGE_DEVICE_NONE || !can_go_on(c)
           || (needs(c, 0) & ~but_needs) == 0;
}

/* It has lost a zone. Its other zones are kept as it reads (links_keep()), not here, which that
 * calls. */
static void let_go(uint8_t c) {
    if (can_go_on(c)) {
        controllers[c].flags |= KEEPS_ZONE;
    }
    controller_tell(c);
}

/* It may go on heating a zone that was taken from it, and cannot be told so now. */
static bool goes_on(uint8_t c) {
    return (controllers[c].flags & KEEPS_ZONE) && (wired(c) != WIRED_YES || needs(c, 0) != 0);
}

static uint8_t may_lack(uint8_t had) {
    return had == LINK_UNKNOWN ? BRIDGE_CONTROLLER_NEEDS_ZONES : 0u;
}

/* The zone has gone to the controller want, or none: the others that hold it hear of it. Returns
 * whether there is one. */
static bool others_let_go(size_t slot, uint8_t want, uint8_t had) {
    bool any = false;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (c != want && holds(c, slot, had)) {
            let_go(c);
            any = true;
        }
    }
    return any;
}

/* The zone goes from whoever had it, to the controller link or to none. c is the one that knows of
 * it anyway: the new controller, or one that leaves. Every change of a zone in use goes this way,
 * as whoever had it is not known any more once another is set. */
static void hand_over(size_t slot, uint8_t link, uint8_t c) {
    const uint8_t had = link_base(slot);
    choose(slot, link);
    if (had != c) {
        (void)others_let_go(slot, c, had);
    }
}

static void take(size_t slot, uint8_t c) {
    hand_over(slot, c, c);
}

/* An empty zone made here that no controller can go on heating: no document has it, or the one that
 * had it has read that nobody is left. Choosing another is nobody's business then. */
static bool is_unused(size_t slot) {
    const uint8_t had = link_base(slot);
    return members(bridge_zone_slot_get(slot)->zone) == 0 && ((here & ~untold) >> slot & 1u)
           && (had >= CONTROLLERS
               || !((controllers[had].flags & OWED)
                    || (controller_dev(had) != BRIDGE_DEVICE_NONE
                        && (due & bit(controller_dev(had))))));
}

/* The zone was edited: its measuring device is settled, and its devices' documents are
 * this file's from now on, as are its controller's. */
static void edited(uint8_t zone) {
    const size_t  slot = slot_of(zone);
    const uint8_t c    = zone_link(slot);
    (void)zone_measuring_set(zone, elect(zone));
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            ours |= bit(i);
            due_add(i);
        }
    }
    untold &= (uint16_t)~(1u << slot);
    if (c == LINK_NONE && link_set[slot] == LINK_AUTO && !(here >> slot & 1u)
        && link_seen(slot) == LINK_NONE) {
        choose(slot, LINK_NONE); /* a server had it so, and its devices' documents say so now */
    }
    if (c < CONTROLLERS) {
        take(slot, c);
        controller_edited(c);
    }
    placed_tell();
    dirty = true;
}

enum zone_config_rc zone_config_create(const char *name, uint8_t *zone) {
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    begin();
    const enum zone_config_rc rc = network();
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    unsigned used = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        used += bridge_zone_slot_get(i)->used;
    }
    if (used == BRIDGE_ZONES_MAX) {
        return ZONE_CONFIG_FULL;
    }
    for (uint8_t z = 1; z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
        if (bridge_zone_get(z) == NULL && exchange_state_create(z)) {
            if (zone_add(z, name) == NULL) {
                return ZONE_CONFIG_FULL;
            }
            slots_check();
            here |= (uint16_t)(1u << slot_of(z));
            (void)schedule_clear(z); /* another zone had this number */
            *zone = z;
            dirty = true;
            return ZONE_CONFIG_OK;
        }
    }
    return ZONE_CONFIG_FULL;
}

enum zone_config_rc zone_config_name_set(uint8_t zone, const char *name) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    (void)zone_add(zone, name);
    dirty = true;
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_delete(uint8_t zone) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (members(zone) != 0) {
        return ZONE_CONFIG_HAS_DEVICES;
    }
    const size_t slot = slot_of(zone);
    if (untold >> slot & 1u) { /* it was to hear that nobody is left */
        const uint8_t had = zone_link(slot);
        zone_remove(zone);
        slots_check();
        if (had < CONTROLLERS) {
            let_go(had);
        }
    } else {
        zone_remove(zone);
        slots_check();
    }
    exchange_state_delete(zone);
    (void)schedule_clear(zone);
    dirty = true;
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_device_set(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    begin();
    const struct bridge_device *d   = bridge_device_get(dev);
    const uint8_t               was = d->zone;
    const uint8_t               c   = controller_of(dev);
    enum zone_config_rc         rc  = editable(zone, was, dev);
    if (d->kind == BRIDGE_KIND_RECEIVER || dev == control_dev()) {
        return ZONE_CONFIG_NOT_FOR_ZONE;
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (was == zone) {
        return ZONE_CONFIG_OK;
    }
    if (members(zone) >= ZONE_CONFIG_MEMBERS_MAX) {
        return ZONE_CONFIG_FULL;
    }
    const uint8_t now = link_of(zone);
    if (c < CONTROLLERS && now < CONTROLLERS && is_kind(controller_dev(now), BRIDGE_KIND_WALL)
        && in_zone(controller_dev(now), zone)) {
        return ZONE_CONFIG_WALL; /* a zone has one */
    }
    if (strands(was, dev)) { /* the one change that waits for a controller */
        return ZONE_CONFIG_CONTROLLER_NOT_READY;
    }
    if (!system_home_get(NULL)) {
        /* A network that never had a server: any number other than 0. */
        char     t[12];
        uint32_t r;
        board_random_get((uint8_t *)&r, sizeof r);
        snprintf(t, sizeof t, "%lu", (unsigned long)(1u + r % 9999999u));
        system_home_read(t);
    }
    if (was != 0 && bridge_zone_get(was)->measuring == dev) {
        asks_keep(was, dev);
    }
    if (c < CONTROLLERS) {                            /* it goes on heating the zone it leaves */
        const bool unused = is_unused(slot_of(zone)); /* before the other has something to hear */
        if (was != 0) {
            take(slot_of(was), c);
        }
        if (unused) {
            choose(slot_of(zone), c);
        } else {
            take(slot_of(zone), c);
        }
    }
    device_zone_set(dev, zone, (enum bridge_device_kind)d->kind);
    if (was != 0) {
        edited(was);
    }
    edited(zone);
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_measuring_set(uint8_t zone, uint8_t dev) {
    begin();
    const enum zone_config_rc rc = editable(zone, 0, BRIDGE_DEVICE_NONE);
    const struct bridge_zone *r  = bridge_zone_get(zone);
    if (rc == ZONE_CONFIG_NO_NETWORK) {
        return rc;
    }
    if (r == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!in_zone(dev, zone)) {
        return ZONE_CONFIG_NOT_IN_ZONE;
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    /* The controller asks the one before until it has read. That one is in the zone still, and
     * tells it what the zone wants. */
    if (r->measuring != dev) {
        asks_keep(zone, r->measuring);
    }
    /* Also if it does already, but by a server's documents: they may not say so. */
    if (r->measuring != dev || !(ours & bit(dev))) {
        (void)zone_measuring_set(zone, dev);
        edited(zone);
    }
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_measuring_effects_get(uint8_t zone, uint8_t *effects) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    *effects                    = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (r == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    begin();
    const uint8_t c = link_of(zone), asked = asks[slot_of(zone)];
    /* That one is told of the next, but for what else it needs. The device it asks may have left
     * before. */
    if (c < CONTROLLERS && members(zone) != 0
        && (!in_zone(r->measuring, zone) || (asked != BRIDGE_DEVICE_NONE && !in_zone(asked, zone)))
        && needs(c, zone) != 0) {
        *effects = BRIDGE_EFFECT_HEAT_STAYS;
    }
    return ZONE_CONFIG_OK;
}

/* --- Zone controllers -------------------------------------------------------------- */
enum zone_config_rc zone_config_controller_get(uint8_t zone, uint8_t *dev) {
    *dev = BRIDGE_DEVICE_NONE;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    begin();
    const uint8_t c = link_of(zone);
    if (c == LINK_UNKNOWN) {
        return ZONE_CONFIG_CONTROLLER_NOT_KNOWN;
    }
    *dev = controller_dev(c);
    return c < CONTROLLERS && *dev == BRIDGE_DEVICE_NONE ? ZONE_CONFIG_CONTROLLER_NOT_READY
                                                         : ZONE_CONFIG_OK;
}

/* The place of a device that is to be wired. */
static enum zone_config_rc wired_place(uint8_t dev, uint8_t *c) {
    uint8_t iid[8];
    *c = CONTROLLERS;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    if (!is_relay(dev)) {
        return ZONE_CONFIG_CONTROLLER;
    }
    *c = place_of(dev);
    return *c == CONTROLLERS            ? ZONE_CONFIG_FULL
           : wired(*c) == WIRED_UNKNOWN ? ZONE_CONFIG_CONTROLLER_NOT_KNOWN
           : wired(*c) == WIRED_NO      ? ZONE_CONFIG_CONTROLLER
                                        : ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_controller_set(uint8_t zone, uint8_t dev) {
    uint8_t             want = LINK_NONE;
    enum zone_config_rc rc   = ZONE_CONFIG_OK;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (dev != BRIDGE_DEVICE_NONE) {
        rc = wired_place(dev, &want);
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    begin();
    const size_t  slot = slot_of(zone);
    const uint8_t now = zone_link(slot), was = link_set[slot];
    const uint8_t had = link_base(slot); /* not now's yet, if its thermostat only just showed */
    if (now < CONTROLLERS && now != want && is_kind(controller_dev(now), BRIDGE_KIND_WALL)
        && in_zone(controller_dev(now), zone)) {
        return ZONE_CONFIG_CONTROLLER; /* a wired thermostat in the zone has it for good */
    }
    if (members(zone) == 0) {
        if (is_unused(slot)) {
            choose(slot, want);
        } else {
            take(slot, want);
        }
        return ZONE_CONFIG_OK;
    }
    /* The documents say so already: by one made here, or a server's. */
    if ((now == want && had == want
         && (was != LINK_AUTO || any_ours(zone)
             || (!(here >> slot & 1u) && link_seen(slot) == want)))) {
        choose(slot, want);
        return ZONE_CONFIG_OK;
    }
    link_set[slot] = want; /* as the zone's controller is not asked for now */
    rc             = editable(zone, 0, BRIDGE_DEVICE_NONE);
    link_set[slot] = was;
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    take(slot, want);
    edited(zone);
    return ZONE_CONFIG_OK;
}

enum zone_config_rc
zone_config_controller_effects_get(uint8_t zone, uint8_t dev, uint8_t *effects) {
    uint8_t iid[8];
    *effects = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (dev != BRIDGE_DEVICE_NONE && !live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    begin();
    const uint8_t want = place_of(dev), now = link_of(zone);
    const size_t  slot = slot_of(zone);
    const uint8_t had  = link_base(slot); /* not now's yet, if its thermostat only just showed */
    if (others_n != 0 && now == LINK_UNKNOWN && members(zone) != 0) {
        *effects = BRIDGE_EFFECT_HEAT_STAYS; /* it may be that device's, whatever that is */
    }
    if (is_too_many(want, zone)) {
        *effects |= BRIDGE_EFFECT_UNHEARD;
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (!is_used(c)) {
            continue;
        }
        if (c == want) {
            /* It got the zone back before it read, and may ask one that has left it since. */
            *effects |= members(zone) != 0 && goes_on(c) ? BRIDGE_EFFECT_HEAT_STAYS : 0u;
            continue;
        }
        const bool lost = controller_dev(c) == BRIDGE_DEVICE_NONE;
        if (goes_on(c)
            || (members(zone) != 0
                && ((c == now && lost)
                    || (c != now && now < CONTROLLERS && holds(c, slot, had)
                        && (lost || !can_let_go(c, may_lack(had))))
                    || (now == LINK_UNKNOWN && may_control(c) && may_hold_others(c)
                        && (lost || wired(c) != WIRED_YES))))) {
            *effects |= BRIDGE_EFFECT_HEAT_STAYS;
        }
    }
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_wired_get(uint8_t dev, bool *is) {
    uint8_t                   c;
    const enum zone_config_rc rc = wired_place(dev, &c);
    *is                          = rc == ZONE_CONFIG_OK;
    /* Known, and it only measures. */
    return rc == ZONE_CONFIG_CONTROLLER && c < CONTROLLERS ? ZONE_CONFIG_OK : rc;
}

enum zone_config_rc zone_config_wired_set(uint8_t dev, bool is) {
    uint8_t                   c;
    const enum zone_config_rc rc = wired_place(dev, &c);
    if (c == CONTROLLERS) {
        return rc;
    }
    if (is_kind(dev, BRIDGE_KIND_RECEIVER)) {
        return is ? ZONE_CONFIG_OK : ZONE_CONFIG_CONTROLLER;
    }
    const uint8_t flags = controllers[c].flags;
    if (is == (rc == ZONE_CONFIG_OK) && rc != ZONE_CONFIG_CONTROLLER_NOT_KNOWN) {
        controllers[c].flags =
            (uint8_t)((flags & ~(IS_WIRED | IS_SENSOR)) | (is ? IS_WIRED : IS_SENSOR));
        dirty = true;
        return ZONE_CONFIG_OK;
    }
    const uint8_t zone = bridge_device_get(dev)->zone;
    if (is) {
        const size_t  slot = slot_of(zone);
        const uint8_t had  = slot < BRIDGE_ZONES_MAX ? link_base(slot) : LINK_NONE;
        for (uint8_t i = 0; slot < BRIDGE_ZONES_MAX && i < CONTROLLERS; i++) {
            if (i != c && controller_dev(i) != BRIDGE_DEVICE_NONE && wired(i) == WIRED_YES
                && in_zone(controller_dev(i), zone)) {
                return ZONE_CONFIG_WALL; /* a zone has one */
            }
        }
        controllers[c].flags = (uint8_t)((flags & ~(IS_SENSOR | KEEPS_ZONE)) | IS_WIRED);
        dirty                = true;
        if (slot < BRIDGE_ZONES_MAX) {
            choose(slot, c); /* the zone is its own */
            untold |= (uint16_t)(others_let_go(slot, c, had) || any_ours(zone) ? 1u << slot : 0u);
        }
        return ZONE_CONFIG_OK;
    }
    /* With this bridge's documents it goes on heating, and none takes that back. */
    if (flags & HAD_OURS) {
        return ZONE_CONFIG_CONTROLLER_IN_USE;
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && zone_link(i) == c) {
            hand_over(i, LINK_NONE, c);
            untold |= (uint16_t)(members(r->zone) != 0 ? 1u << i : 0u);
        }
    }
    if (switches_hot_water(c)) {
        hot = HOT_NOT_SET;
    }
    controllers[c].flags = (uint8_t)((flags & ~(IS_WIRED | OWED)) | IS_SENSOR | NO_HOT
                                     | (system_is_blank(dev) ? 0u : KEEPS_ZONE));
    ours &= ~bit(dev);
    due &= ~bit(dev);
    own_read &= ~bit(dev);
    placed_tell();
    dirty = true;
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_wired_effects_get(uint8_t dev, bool is, uint8_t *effects) {
    uint8_t                   c;
    const enum zone_config_rc rc = wired_place(dev, &c);
    *effects                     = 0;
    if (c == CONTROLLERS) {
        return rc;
    }
    if (!is) {
        *effects = (uint8_t)((wired(c) != WIRED_NO ? BRIDGE_EFFECT_CONTROLLER : 0u)
                             | (switches_hot_water(c) ? BRIDGE_EFFECT_HOT_WATER : 0u)
                             /* It keeps the documents it has, until it is reset. */
                             | ((wired(c) != WIRED_NO ? can_go_on(c)
                                                      : (controllers[c].flags & KEEPS_ZONE) != 0)
                                    ? BRIDGE_EFFECT_HEAT_STAYS
                                    : 0u));
    } else if (wired(c) != WIRED_YES && bridge_device_get(dev)->zone != 0) {
        (void)zone_config_controller_effects_get(bridge_device_get(dev)->zone, dev, effects);
    }
    return ZONE_CONFIG_OK;
}

uint8_t zone_config_controller_needs_get(uint8_t dev) {
    begin();
    const uint8_t c = snapshot_is_checked() ? controller_of(dev) : CONTROLLERS;
    return c < CONTROLLERS ? needs(c, 0) : 0u;
}

/* The interfaces that drive a boiler (PROTOCOL.md, "The ids and what they select"). */
static bool is_interface(uint16_t id) {
    static const uint8_t ids[] = {1,  3,  4,  5,  6,   7,   9,   10,  11,  12,  20, 22,
                                  23, 24, 30, 31, 32,  40,  41,  42,  43,  44,  50, 60,
                                  61, 71, 80, 83, 100, 110, 111, 120, 121, 122, 123};
    return id < 256u && memchr(ids, (int)id, sizeof ids) != NULL;
}

enum zone_config_rc zone_config_interface_set(uint8_t dev, uint16_t id) {
    uint8_t                   c;
    uint16_t                  seen;
    const enum zone_config_rc rc = wired_place(dev, &c);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (!is_interface(id) && !(bridge_device_interface_get(dev, &seen) && seen == id)) {
        return ZONE_CONFIG_INVALID;
    }
    if (controllers[c].interface != id) {
        const bool first         = controllers[c].interface == 0;
        controllers[c].interface = id;
        dirty                    = true;
        if (!first) { /* else what it has already */
            controller_edited(c);
        }
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_interface_get(uint8_t dev, uint16_t *id) {
    begin();
    const uint8_t c = controller_of(dev);
    *id             = c < CONTROLLERS ? controllers[c].interface : 0u;
    return *id != 0;
}

/* What the document of its circuit has, whole degrees; 0 if that was not seen. */
static uint8_t water_seen(uint8_t dev) {
    const uint8_t *doc, *v;
    size_t         n, vl;
    if (bridge_device_circuit_get(dev, &doc, &n) == 0 || !tlv_find(doc, n, TAG_WATER_MAX, &v, &vl)
        || vl != 2u) {
        return 0;
    }
    const unsigned whole = (unsigned)(v[0] << 8 | v[1]) / 100u;
    return (uint8_t)(whole < WATER_SEEN_MAX_C ? whole : WATER_SEEN_MAX_C);
}

enum zone_config_rc zone_config_water_max_set(uint8_t dev, uint8_t t) {
    uint8_t                   c, now;
    const enum zone_config_rc rc = wired_place(dev, &c);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (t < BRIDGE_WATER_MAX_C_MIN || t > BRIDGE_WATER_MAX_C_MAX) {
        return ZONE_CONFIG_INVALID;
    }
    if (!zone_config_water_max_get(dev, &now) || now != t) {
        controllers[c].water_c = t;
        controller_edited(c);
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_water_max_get(uint8_t dev, uint8_t *t) {
    begin();
    const uint8_t c = controller_of(dev);
    *t              = c == CONTROLLERS              ? 0u
                      : controllers[c].water_c != 0 ? controllers[c].water_c
                                                    : water_seen(dev);
    return *t != 0;
}

/* --- The hot water ------------------------------------------------------------------ */
enum zone_config_rc zone_config_hot_water_set(uint8_t dev) {
    uint8_t             c  = CONTROLLERS;
    enum zone_config_rc rc = !snapshot_is_checked() ? ZONE_CONFIG_NO_NETWORK : ZONE_CONFIG_OK;
    if (dev != BRIDGE_DEVICE_NONE) {
        rc = wired_place(dev, &c);
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    begin();
    const uint8_t want = dev == BRIDGE_DEVICE_NONE ? HOT_NONE : (uint8_t)(HOT_FIRST + c);
    const uint8_t was  = hot >= HOT_FIRST ? (uint8_t)(hot - HOT_FIRST) : CONTROLLERS;
    if (hot == want) {
        return ZONE_CONFIG_OK;
    }
    /* The first says what it does already, unless it was seen that it does not. */
    const bool tell_it = c < CONTROLLERS && (hot != HOT_NOT_SET || (controllers[c].flags & NO_HOT));
    hot                = want;
    dirty              = true;
    if (was < CONTROLLERS || want == HOT_NONE) {
        exchange_hot_water_drop();
        system_hot_water_none();
    }
    if (was < CONTROLLERS) {
        controllers[was].flags |= NO_HOT;
        controller_edited(was);
    }
    if (c < CONTROLLERS) {
        controllers[c].flags &= (uint8_t)~NO_HOT;
        if (tell_it) {
            controller_edited(c);
        }
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_hot_water_get(uint8_t *dev) {
    begin();
    *dev = hot >= HOT_FIRST ? controller_dev((uint8_t)(hot - HOT_FIRST)) : BRIDGE_DEVICE_NONE;
    if (hot != HOT_NOT_SET) {
        return true;
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (is_used(c) && wired(c) == WIRED_YES && !(controllers[c].flags & NO_HOT)) {
            return false;
        }
    }
    return true; /* nothing that could */
}

enum zone_config_rc zone_config_hot_water_control_set(uint8_t dev) {
    uint8_t iid[8], id[DEVICE_SLOT_ID_LEN] = {0};
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    if (dev != BRIDGE_DEVICE_NONE) {
        if (!live(dev, iid)) {
            return ZONE_CONFIG_NO_DEVICE;
        }
        if (hot < HOT_FIRST || controller_of(dev) < CONTROLLERS || bridge_device_get(dev)->zone != 0
            || !(is_kind(dev, BRIDGE_KIND_SENSOR) || is_kind(dev, BRIDGE_KIND_WALL))) {
            return ZONE_CONFIG_INVALID;
        }
        device_slot_id_get(dev, id);
    }
    if (memcmp(id, control, sizeof id) != 0) {
        const bool named = control_is_set() || dev != BRIDGE_DEVICE_NONE;
        memcpy(control, id, sizeof id);
        control_at = dev;
        dirty      = true;
        if (named && hot >= HOT_FIRST) {
            controller_edited((uint8_t)(hot - HOT_FIRST));
        }
    }
    return ZONE_CONFIG_OK;
}

uint8_t zone_config_hot_water_control_get(void) {
    begin();
    return control_dev();
}

enum zone_config_rc zone_config_offset_set(uint8_t dev, int16_t c100) {
    uint8_t iid[8];
    int16_t was = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    if (is_kind(dev, BRIDGE_KIND_RECEIVER)) {
        return ZONE_CONFIG_NOT_FOR_ZONE; /* it measures nothing */
    }
    if (c100 < -OFFSET_MAX || c100 > OFFSET_MAX) {
        return ZONE_CONFIG_OFFSET;
    }
    const bool same = bridge_device_offset_get(dev, &was) && was == c100;
    system_offset_set(dev, c100);
    if (!same && (ours & bit(dev))) {
        due_add(dev);
    }
    return ZONE_CONFIG_OK;
}

uint64_t zone_config_due_get(void) {
    return due;
}

/* --- Kept over a restart ---------------------------------------------------------- */
static uint8_t record[ZONE_CONFIG_SAVE_MAX];

#define SAVE_HEAD ZONE_CONFIG_SAVE_HEAD
#define SAVE_ZONE ZONE_CONFIG_SAVE_ZONE
/* A zone's flags. */
#define SAVE_UNTOLD     0x01u
#define SAVE_HERE       0x02u
#define SAVE_NONE       0x04u /* its controller was set to none ... */
#define SAVE_CONTROLLER 0x08u /* ... or to the one at the place in the three bits above */
#define SAVE_PLACE      4u
_Static_assert(CONTROLLERS == 8u, "three bits");

static uint8_t link_flags(uint8_t link) {
    if (link < CONTROLLERS) {
        return (uint8_t)(SAVE_CONTROLLER | link << SAVE_PLACE);
    }
    return link == LINK_NONE ? SAVE_NONE : 0u;
}

static uint8_t flags_link(uint8_t flags) {
    return flags & SAVE_CONTROLLER ? (uint8_t)(flags >> SAVE_PLACE)
           : flags & SAVE_NONE     ? LINK_NONE
                                   : LINK_AUTO;
}

static void save_bits(size_t *n, uint64_t v) {
    for (unsigned i = 0; i < 8u; i++) {
        record[(*n)++] = (uint8_t)(v >> (8u * i));
    }
}

static uint64_t saved_bits(size_t at) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8u; i++) {
        v |= (uint64_t)record[at + i] << (8u * i);
    }
    return v;
}

static void save(uint32_t now_ms) {
    due_unsaved = false;
    size_t n    = 0;
    record[n++] = ZONE_CONFIG_SAVE_VERSION;
    save_bits(&n, ours);
    save_bits(&n, due);
    record[n++] = hot;
    memcpy(record + n, control, sizeof control);
    n += sizeof control;
    record[n++] = control_at;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used) {
            continue;
        }
        size_t nl   = strlen(r->name);
        record[n++] = r->zone;
        record[n++] = r->measuring;
        record[n++] = (uint8_t)((untold >> i & 1u ? SAVE_UNTOLD : 0u)
                                | (here >> i & 1u ? SAVE_HERE : 0u) | link_flags(link_set[i]));
        record[n++] = asks[i];
        record[n++] = (uint8_t)nl;
        memcpy(record + n, r->name, nl);
        n += nl;
    }
    snapshot_save(now_ms); /* the devices' zones: one without the other is wrong */
    (void)bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY, record, n, now_ms);
    n           = 0;
    record[n++] = ZONE_CONFIG_SAVE_VERSION;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        memcpy(record + n, controllers[c].iid, 8);
        n += 8u;
        record[n++] = (uint8_t)controllers[c].interface;
        record[n++] = (uint8_t)(controllers[c].interface >> 8);
        record[n++] = controllers[c].water_c;
        record[n++] = controllers[c].circuit;
        record[n++] = controllers[c].flags;
        record[n++] = controllers[c].at;
    }
    (void)bridge_kvs_set(
        BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_CONTROLLERS_KEY, record, n, now_ms);
}

static bool saved_get(uint8_t key, size_t *len) {
    bool found = false;
    return bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK, key, record, sizeof record, len, &found)
           && found && *len <= sizeof record && *len != 0 && record[0] == ZONE_CONFIG_SAVE_VERSION;
}

/* Into controllers[]. False if they do not hold together. */
static bool controllers_load(void) {
    size_t len = 0;
    if (!saved_get(ZONE_CONFIG_CONTROLLERS_KEY, &len) || len != ZONE_CONFIG_CONTROLLERS_LEN) {
        return false;
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        const uint8_t *p = record + 1u + c * ZONE_CONFIG_CONTROLLER_LEN;
        if (all_are(p, 8, ID_NOT_SET)) {
            continue;
        }
        if (p[10] > WATER_SEEN_MAX_C || p[12] > FLAGS_ALL
            || (p[13] >= BRIDGE_DEVICES_MAX && p[13] != BRIDGE_DEVICE_NONE)) {
            return false;
        }
        memcpy(controllers[c].iid, p, 8);
        controllers[c].interface = (uint16_t)(p[8] | p[9] << 8);
        controllers[c].water_c   = p[10];
        controllers[c].circuit   = p[11];
        controllers[c].flags     = p[12];
        controllers[c].at        = p[13];
    }
    return true;
}

/* The rooms' record holds together, in itself and with controllers[]. */
static bool saved_is_good(size_t len) {
    if (len < SAVE_HEAD || record[17] >= HOT_FIRST + CONTROLLERS
        || (record[17] >= HOT_FIRST && !is_used((uint8_t)(record[17] - HOT_FIRST)))) {
        return false;
    }
    for (size_t at = SAVE_HEAD; at < len; at += SAVE_ZONE + record[at + 4u]) {
        if (len - at < SAVE_ZONE || record[at] == 0 || record[at] > BRIDGE_ZONE_NUMBER_MAX
            || record[at + 4u] == 0 || record[at + 4u] >= BRIDGE_ZONE_NAME_MAX
            || record[at + 4u] > len - at - SAVE_ZONE) {
            return false;
        }
        const uint8_t link = flags_link(record[at + 2u]);
        if (link < LINK_UNKNOWN && !is_used(link)) {
            return false;
        }
    }
    return true;
}

void zone_config_boot(void) {
    size_t len = 0;
    ours = due = served = fresh = own_read = 0;
    untold = here = was_unknown = 0;
    memset(link_set, LINK_AUTO, sizeof link_set);
    memset(asks, BRIDGE_DEVICE_NONE, sizeof asks);
    memset(to_follow, 0, sizeof to_follow);
    memset(controllers, ID_NOT_SET, sizeof controllers);
    memset(control, ID_NOT_SET, sizeof control);
    hot        = HOT_NOT_SET;
    control_at = BRIDGE_DEVICE_NONE;
    others_n   = 0;
    memset(slot_zone, 0, sizeof slot_zone);
    memset(told, 0, sizeof told);
    tell_timed = dirty = due_unsaved = false;
    tell_next                        = 0;
    /* All of it, or nothing. */
    if (!controllers_load() || !saved_get(ZONE_CONFIG_KEY, &len) || !saved_is_good(len)) {
        memset(controllers, ID_NOT_SET, sizeof controllers);
        return;
    }
    ours = saved_bits(1);
    due  = saved_bits(9);
    hot  = record[17];
    memcpy(control, record + 18, sizeof control);
    control_at = record[23];
    for (size_t at = SAVE_HEAD; at < len; at += SAVE_ZONE + record[at + 4u]) {
        char          name[BRIDGE_ZONE_NAME_MAX] = {0};
        const uint8_t zone = record[at], dev = record[at + 1u], flags = record[at + 2u];
        memcpy(name, record + at + SAVE_ZONE, record[at + 4u]);
        if (zone_add(zone, name) == NULL) {
            continue;
        }
        if (dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->zone == zone) {
            (void)zone_measuring_set(zone, dev);
        }
        const size_t   slot = slot_of(zone);
        const uint16_t b    = (uint16_t)(1u << slot);
        slot_zone[slot]     = zone;
        untold |= flags & SAVE_UNTOLD ? b : 0u;
        here |= flags & SAVE_HERE ? b : 0u;
        link_set[slot] = flags_link(flags);
        asks[slot]     = record[at + 3u]; /* a slot, or none: it is only compared */
    }
    placed_tell();
}

/* --- Telling the devices ---------------------------------------------------------- */
/* A PUT d/config makes a device of any kind read its documents again
 * (PROTOCOL.md:1748-1760). To a valve it carries the whole new document and
 * its ETag, as the cloud's; a wall thermostat and a wireless sensor take one
 * only as the answer to their own read, so theirs is empty. The answer is
 * of no use: what counts is the read. */
static bool tell(uint8_t dev) {
    static const uint8_t port[2] = {0xFF, 0xFF}, cf = 42;
    uint8_t              iid[8], b[112], body[72], etag[ETAG_LEN], rnd[6];
    size_t               n = 0;
    struct coap_writer   w;
    const bool           valve = bridge_device_get(dev)->kind == BRIDGE_KIND_VALVE;
    if (!live(dev, iid) || !offset_known(dev)) {
        return false;
    }
    if (valve) {
        if (document(dev, DOC_DEVICE, etag, 0, body, sizeof body, &n) != n
            || !tlv_put(body, sizeof body, &n, 0x015A, etag, ETAG_LEN)) {
            return false;
        }
    }
    board_random_get(rnd, sizeof rnd);
    coap_begin(&w, b, sizeof b, COAP_CON, COAP_PUT, (uint16_t)(rnd[4] << 8 | rnd[5]), rnd, 4);
    coap_option(&w, 7u, port, sizeof port);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "config", 6);
    if (valve) {
        coap_option(&w, 12u, &cf, 1);
        coap_payload(&w, body, n);
    }
    return !w.overflow && core_message_send(iid, 0, b, w.len);
}

/* A device that left the network: its zone needs another owner, and the
 * others' documents no longer name it. */
static void look_for_gone(void) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t iid[8];
        if (!(ours & bit(i))
            || (live(i, iid)
                && (bridge_device_get(i)->zone != 0 || controller_of(i) < CONTROLLERS))) {
            continue;
        }
        uint8_t zone = bridge_device_get(i)->zone;
        for (uint8_t c = 0; c < CONTROLLERS; c++) {
            if (is_used(c) && controllers[c].at == i) {
                controllers[c].flags |= OWED; /* it may not have read the newest */
            }
        }
        ours &= ~bit(i);
        due &= ~bit(i);
        own_read &= ~bit(i);
        served &= ~bit(i);
        fresh &= ~bit(i);
        dirty = true;
        for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) { /* its slot may be another's already */
            const struct bridge_zone *r = bridge_zone_slot_get(k);
            if (r->used && (r->zone == zone || r->measuring == i)) {
                untold |= (uint16_t)(1u << k);
            }
        }
    }
    /* Not made this bridge's before, as an offset is learned only from a device
     * that is not (messaging/exchange.c). */
    const bool can = untold != 0 && network() == ZONE_CONFIG_OK;
    for (size_t k = 0; untold != 0 && k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r = bridge_zone_slot_get(k);
        if (!(untold >> k & 1u)
            || (r->used && !(can && editable(r->zone, 0, BRIDGE_DEVICE_NONE) == ZONE_CONFIG_OK))) {
            continue;
        }
        untold &= (uint16_t)~(1u << k);
        dirty = true;
        if (r->used) {
            edited(r->zone);
        }
    }
}

/* A zone that this bridge set up with no controller, as there was none, gets the home's first.
 * And one whose thermostat turns out to be wired has that one, whatever was set. */
static void look_for_links(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used || !any_ours(r->zone)) {
            continue;
        }
        const uint8_t link = zone_link(i);
        if (link < CONTROLLERS && link != link_set[i]) {
            take(i, link);
            untold |= (uint16_t)(1u << i);
        }
    }
}

enum zone_config_rc zone_config_removal_effects_get(uint8_t dev, uint8_t *effects) {
    uint8_t iid[8], seen, before[BRIDGE_ZONES_MAX];
    *effects = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    begin();
    const uint8_t zone  = bridge_device_get(dev)->zone;
    const uint8_t place = place_of(dev);
    const uint8_t from  = hot >= HOT_FIRST ? (uint8_t)(hot - HOT_FIRST) : CONTROLLERS;
    /* It is one, or may be. */
    const bool controls = place < CONTROLLERS
                              ? may_control(place) || (controllers[place].flags & KEEPS_ZONE)
                              : is_relay(dev) || is_kind(dev, BRIDGE_KIND_NONE);
    const bool switches =
        place < CONTROLLERS
        && (switches_hot_water(place)
            || (hot == HOT_NOT_SET && bridge_system_hot_water_device_get(&seen) && seen == dev));
    /* It says that it is in a zone, and which is not known: one that a controller may heat. */
    bool unseen = zone == 0 && !system_is_blank(dev) && !is_control(dev) && !is_relay(dev);
    bool any    = false;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        any = any || (c != place && may_control(c));
    }
    unseen = unseen && any;
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        before[k] = bridge_zone_slot_get(k)->used ? zone_link(k) : LINK_NONE;
    }
    const size_t slot  = slot_of(zone);
    const bool   calls = slot < BRIDGE_ZONES_MAX && measures(zone, dev);
    const bool   goes_on =
        controls && (place < CONTROLLERS ? can_go_on(place) : !system_is_blank(dev));
    *effects = (uint8_t)((controls ? BRIDGE_EFFECT_CONTROLLER : 0u)
                         | (switches ? BRIDGE_EFFECT_HOT_WATER : 0u)
                         | (goes_on || unseen ? BRIDGE_EFFECT_HEAT_STAYS : 0u)
                         | (members(zone) == 1u ? BRIDGE_EFFECT_ZONE_EMPTY : 0u));
    leaving  = dev;
    if (is_control(dev) && from < CONTROLLERS && needs(from, 0) != 0) {
        *effects |= BRIDGE_EFFECT_TOLD_LATER; /* its documents name it */
    }
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(k);
        const bool                own  = k == slot;
        const uint8_t             link = before[k];
        /* One that still calls for heat, or may: not this device. */
        const bool heated = link == LINK_UNKNOWN ? any : link < CONTROLLERS && link != place;
        /* A controller hears of a zone that has nobody left too. */
        if (!r->used || !(own || link == place || (link == LINK_UNKNOWN && controls))
            || !(members(r->zone) != 0 || (own && heated))) {
            continue;
        }
        if (editable(r->zone, 0, BRIDGE_DEVICE_NONE) != ZONE_CONFIG_OK
            || (own && link < CONTROLLERS && link != place && needs(link, 0) != 0)) {
            *effects |= BRIDGE_EFFECT_TOLD_LATER;
            *effects |= own && calls && heated ? BRIDGE_EFFECT_HEAT_STAYS : 0u;
        }
    }
    leaving = BRIDGE_DEVICE_NONE;
    return ZONE_CONFIG_OK;
}

/* A wall thermostat or wireless receiver leaves its slot. Removed by its owner, its zones go on
 * by themselves, and no other takes its place in them. Else it is lost: they stay its own, and
 * it is to hear of what it missed. */
static void controller_drop(uint8_t c, bool by_owner) {
    const uint8_t dev = controllers[c].at;
    uint16_t      own = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        own |= (uint16_t)(bridge_zone_slot_get(i)->used && zone_link(i) == c ? 1u << i : 0u);
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (own >> i & 1u) {
            hand_over(i, by_owner ? LINK_NONE : c, c);
            untold |=
                (uint16_t)(by_owner && members(bridge_zone_slot_get(i)->zone) != 0 ? 1u << i : 0u);
        }
    }
    dirty = true;
    if (!by_owner) {
        /* Nor what it was seen not to heat. */
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            if (bridge_zone_slot_get(i)->used && link_set[i] == LINK_AUTO && !(here >> i & 1u)
                && link_seen(i) == LINK_NONE) {
                choose(i, LINK_NONE);
            }
        }
        controllers[c].flags |= (ours | due) & bit(dev) ? OWED : 0u;
        /* What was seen goes with the slot. */
        controllers[c].water_c =
            controllers[c].water_c != 0 ? controllers[c].water_c : water_seen(dev);
        controllers[c].at = BRIDGE_DEVICE_NONE;
        return;
    }
    if (switches_hot_water(c)) {
        hot = HOT_NOT_SET;
        for (uint8_t i = 0; i < CONTROLLERS; i++) { /* none of the others did */
            controllers[i].flags |= is_used(i) ? NO_HOT : 0u;
        }
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        link_set[i] = link_set[i] == c ? LINK_NONE : link_set[i];
    }
    memset(&controllers[c], ID_NOT_SET, sizeof controllers[c]);
}

void zone_config_device_drop(uint8_t dev, bool by_owner) {
    const uint8_t zone    = bridge_device_get(dev)->zone;
    uint16_t      unknown = 0;
    slots_check();
    for (size_t i = 0; by_owner && i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        unknown |= (uint16_t)(r->used && zone_link(i) == LINK_UNKNOWN ? 1u << i : 0u);
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (is_used(c) && controllers[c].at == dev) {
            controller_drop(c, by_owner);
        }
    }
    if (is_control(dev)) {
        control_at = BRIDGE_DEVICE_NONE;
        if (by_owner) {
            memset(control, 0, sizeof control);
            if (hot >= HOT_FIRST) {
                controller_edited((uint8_t)(hot - HOT_FIRST)); /* its documents named it */
            }
        }
        dirty = true;
    }
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r = bridge_zone_slot_get(k);
        if (asks[k] == dev) {
            asks[k] = ASKS_GONE;
            dirty   = true;
        }
        if (!r->used || r->zone != zone) {
            continue;
        }
        if (r->measuring == dev) {
            asks_keep(r->zone, ASKS_GONE);
        }
        if (by_owner && r->measuring == dev) {
            (void)zone_measuring_set(r->zone, elect(r->zone));
        }
        /* Not at once, though its own documents may be this bridge's: a controller's can be
         * so alone in its zone. */
        if (by_owner || (ours & bit(dev))
            || members(zone) == (in_zone(dev, zone) ? 1u : 0u)) { /* it was the last */
            untold |= (uint16_t)(1u << k);
            dirty = true;
        }
    }
    /* Not with begin(): the slot can be another device's already, with what was seen of this one
     * still in it. */
    was_unknown |= unknown;
}

/* The last that could have been a zone's controller was removed: now the zone has none, and
 * hears so. */
static void look_for_unknown(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if ((was_unknown >> i & 1u) && bridge_zone_slot_get(i)->used && zone_link(i) == LINK_NONE
            && members(bridge_zone_slot_get(i)->zone) != 0) {
            untold |= (uint16_t)(1u << i);
            dirty = true;
        }
    }
    was_unknown = 0;
}

/* A controller is back in the network, or came to it: it is to hear what it missed, or that
 * this bridge has set up a zone of its own. */
static void look_for_controllers(void) {
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        const uint8_t dev = controller_dev(c);
        if (dev == BRIDGE_DEVICE_NONE || wired(c) != WIRED_YES || (ours & bit(dev))) {
            continue;
        }
        bool tell_it = controllers[c].flags & (OWED | HAD_OURS);
        for (size_t i = 0; !tell_it && i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *r = bridge_zone_slot_get(i);
            tell_it                     = r->used && link_set[i] == c && any_ours(r->zone);
        }
        if (tell_it) {
            controller_edited(c);
        }
    }
}

void zone_config_poll(uint32_t now_ms) {
    if (snapshot_is_checked()) { /* with no network nobody is there, but nobody left */
        begin();
        look_for_unknown();
        look_for_links();
        look_for_gone();
        look_for_controllers();
        placed_tell();
    }
    if (dirty) {
        dirty = false;
        save(now_ms);
    }
    if (due == 0 && due_unsaved) {
        save(now_ms);
    }
    if (due == 0 || (tell_timed && now_ms - tell_ms < ZONE_CONFIG_TELL_MS)) {
        return;
    }
    /* The controllers first: a zone that one no longer heats must not leave it with the
     * zone's last call for heat. */
    uint64_t held = 0; /* those that keep what they have */
    for (uint8_t c = CONTROLLERS; c-- > 0;) {
        const uint8_t dev = controller_dev(c);
        if (dev == BRIDGE_DEVICE_NONE || !(due & bit(dev))) {
            continue;
        }
        if (needs(c, 0) != 0) {
            held |= bit(dev);
        } else if (told[dev] == 0) {
            tell_next = dev;
        }
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t dev = (uint8_t)((tell_next + i) % BRIDGE_DEVICES_MAX);
        if (!(due & bit(dev)) || told[dev] >= ZONE_CONFIG_TELL_MAX || (held & bit(dev))
            || network() != ZONE_CONFIG_OK) {
            continue;
        }
        tell_timed = true;
        tell_ms    = now_ms;
        tell_next  = (uint8_t)((dev + 1u) % BRIDGE_DEVICES_MAX);
        if (tell(dev)) {
            told[dev]++;
        }
        return;
    }
    if (due_unsaved) { /* nobody is left to tell: the others may stay silent for good */
        save(now_ms);
    }
}
