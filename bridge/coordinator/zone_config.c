/* Setting up zones with no server. See coordinator/zone_config.h. */
#include "coordinator/zone_config.h"

#include "coordinator/manual.h"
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
#define WATER_NONE       0xFFu   /* the owner set none, or a server had none */
#define TAG_WATER_MAX    0x2040u /* of the circuit's document, 0.01 C */
#define VALVE_ID         0x0070u /* 015d of every valve; no other value works (PROTOCOL.md:626) */
#define ROLE_OWNER       0x0Du
#define ROLE_MEMBER      0x05u
/* The device that drives the boiler, in its own zone, as its owner or not,
 * and in any other (PROTOCOL.md:1670-1725; emu.go initialNodeTable()). */
#define ROLE_SOURCE_OWNER  0x0Bu
#define ROLE_SOURCE_MEMBER 0x03u
#define ROLE_SOURCE        0x02u
/* A wall thermostat that controls no heating, in its zone: it measures there, or another does
 * (tanoclo docs/coap_tlv.md, 6.1b). Not seen in a capture. */
#define ROLE_WALL_OWNER  0x09u
#define ROLE_WALL_MEMBER 0x03u
/* The interface of a thermostat that controls nothing. */
#define INTERFACE_NONE 200u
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
_Static_assert(ZONE_CONFIG_SAVE_HEAD == 1u + 8u + 8u + 1u + DEVICE_SLOT_ID_LEN + 2u,
               "zone_config.h");
#if BRIDGE_COORDINATOR /* an image for a server never has the zones' record */
/* Each value has a header of 4. */
_Static_assert(3u * 4u + EXCHANGE_SAVE_LEN + SNAPSHOT_LAYOUT_LEN + SYSTEM_SAVE_LEN + 51u + 4u
                       + ZONE_CONFIG_SAVE_MAX + 4u + ZONE_CONFIG_CONTROLLERS_LEN + 4u
                       + ZONE_CONFIG_QUESTION_LEN + 4u + 16u /* config/config_access.h */
                       + 4u + MANUAL_SAVE_MAX
                   <= KVS_ARENA,
               "beside all else it holds (storage/kvs.h)");
#endif
_Static_assert(ZONE_CONFIG_CONTROLLERS_LEN <= ZONE_CONFIG_SAVE_MAX, "record[] has it");
_Static_assert(BRIDGE_DEVICES_MAX == 64u && BRIDGE_ZONES_MAX <= 16u, "a bit per slot");

#define CONTROLLERS ZONE_CONFIG_CONTROLLERS_MAX

static uint64_t ours;   /* devices whose documents are this file's */
static uint16_t untold; /* zone slots whose devices are to be told, once they can be */
static uint16_t unread; /* zone slots whose measuring device has not read that it is ... */
static uint8_t  knows[BRIDGE_ZONES_MAX]; /* ... and the one that measures there by what it read */
static uint16_t emptied;     /* zone slots whose last device the owner removed: the zone goes */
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
/* The place of a controller that came while zones had none: the owner is asked if they call it. */
#define NO_QUESTION 0xFFu
static uint8_t  question = NO_QUESTION;
static uint64_t paired;                 /* devices that have paired and have no zone yet */
static uint16_t made;                   /* zone slots of zones made for those: new to the owner */
static bool     question_unsaved;       /* one of these three is not in the record */
static uint64_t due;                    /* devices that have not read the newest yet ... */
static uint64_t own_read;               /* ... but for the documents that follow their own */
static uint32_t to_follow[CONTROLLERS]; /* and those a controller still has to read: zone
                                         * slots, HOT_BIT */
#define HOT_BIT ((uint32_t)1 << BRIDGE_ZONES_MAX)
static uint64_t served; /* devices reading ours: a later block is ours too */
static uint64_t fresh;  /* told their zone, and it has not run yet: they need its state */
static uint8_t  told[BRIDGE_DEVICES_MAX];
static uint32_t tell_ms;
static uint32_t look_ms; /* the last look for one to tell */
static bool     tell_timed, looked, dirty;
static uint8_t  tell_next;

/* The home's wall thermostats and wireless receivers: those that control the heating are its
 * zone controllers. One stays here while it is not in the network, until its owner removes it. */
#define ID_NOT_SET 0xFFu /* every byte: a free place, or a setting not made; 0 for no device */
static struct {
    uint8_t  iid[8];
    uint16_t interface; /* 015d, 0 not known */
    uint8_t  water_c;   /* 0 not set, or WATER_NONE */
    uint8_t  circuit;   /* 0 none yet */
    uint8_t  flags;
    uint8_t  at;   /* the slot it was last in, BRIDGE_DEVICE_NONE once that is not its own */
    uint8_t  kind; /* also while it is not in the network */
} controllers[CONTROLLERS];
/* Whether it controls the heating: the owner says so, or it was set up here as if it does. */
#define SET_CONTROLS  0x01u
#define SET_MEASURES  0x02u
#define SEEN_CONTROLS 0x04u
#define HAD_OURS      0x08u /* it was given a controller's document of this file's */
/* A change it is to hear of once it is back. One that controls no more: it has not read so. */
#define OWED         0x10u
#define NO_HOT       0x40u /* it switches no hot water */
#define NO_INTERFACE 0x80u /* it had none as it got a document of this file's */

/* The home's one device that switches the hot water. */
enum { HOT_NOT_SET, HOT_NONE, HOT_FIRST /* and the controller's place */ };
static uint8_t hot;
static uint8_t control[DEVICE_SLOT_ID_LEN]; /* the one to control it from */
static uint8_t control_at;                  /* the slot it was last in */
static uint8_t last_zone;                   /* the number that a new zone's comes after */
static char    hot_name[BRIDGE_ZONE_NAME_MAX];
static uint8_t others_n, other; /* devices that could control, and are not above */
static bool    due_unsaved;     /* one has read all, and the record does not say so */
static bool refused; /* one that spoke of the hot water was told at refused_ms that there is none */
static uint32_t refused_ms;

static uint64_t bit(uint8_t dev) {
    return (uint64_t)1 << dev;
}

/* --- What the devices reported ----------------------------------------------------- */
static bool live(uint8_t dev, uint8_t iid[8]) {
    return dev < BRIDGE_DEVICES_MAX && device_slot_iid_get(dev, iid);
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

/* The device's place, whether it controls or not; CONTROLLERS for none. */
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

/* Whether the slot's device is, or was before it left, that one. Its slot can be another's
 * already, and then only the slot tells. */
static bool is_control(uint8_t dev) {
    uint8_t id[DEVICE_SLOT_ID_LEN];
    device_slot_id_get(dev, id);
    return control_is_set()
           && (memcmp(id, control, sizeof id) == 0
               || (control_at == dev && all_are(id, sizeof id, 0)));
}

static bool is_wall(uint8_t c) {
    return is_used(c) && controllers[c].kind == BRIDGE_KIND_WALL;
}

static bool is_receiver(uint8_t c) {
    return is_used(c) && controllers[c].kind == BRIDGE_KIND_RECEIVER;
}

static bool has_receiver(void) {
    uint8_t c = 0;
    while (c < CONTROLLERS && !is_receiver(c)) {
        c++;
    }
    return c < CONTROLLERS;
}

/* Whether it controls the heating. A receiver always does. A wall thermostat, the first that
 * applies: as was set; as was seen of a server's set-up; else it does if the home has no receiver.
 * It is settled (settle()) once the owner sets it up as a controller, or it has read a document by
 * it, so that a receiver that joins later, or leaves, changes nothing by itself. */
static bool controls(uint8_t c) {
    const uint8_t f = is_used(c) ? controllers[c].flags : 0u;
    bool          seen;
    if (!is_used(c) || is_receiver(c)) {
        return is_used(c);
    }
    if (f & (SET_CONTROLS | SET_MEASURES)) {
        return f & SET_CONTROLS;
    }
    if (f & (SEEN_CONTROLS | HAD_OURS)) {
        return true;
    }
    if (controllers[c].at < BRIDGE_DEVICES_MAX && system_controls_get(controllers[c].at, &seen)) {
        return seen;
    }
    return !has_receiver();
}

static void settle(uint8_t c) {
    if (is_wall(c) && !(controllers[c].flags & (SET_CONTROLS | SET_MEASURES))) {
        controllers[c].flags |= controls(c) ? SET_CONTROLS : SET_MEASURES;
        dirty = true;
    }
}

/* The device's place if it controls the heating, else CONTROLLERS. */
static uint8_t controller_of(uint8_t dev) {
    const uint8_t c = place_of(dev);
    return c < CONTROLLERS && controls(c) ? c : CONTROLLERS;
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

static void made_set(uint16_t zones) {
    if (made != zones) {
        made             = zones;
        question_unsaved = dirty = true;
    }
}

static void paired_set(uint64_t devs) {
    if (paired != devs) {
        paired           = devs;
        question_unsaved = dirty = true;
    }
}

/* The slot's zone goes, so what is held of it does. */
static void slot_clear(size_t slot) {
    const uint16_t keep = (uint16_t) ~(1u << slot);
    here &= keep;
    untold &= keep;
    unread &= keep;
    was_unknown &= keep;
    emptied &= keep;
    made_set(made & keep);
    link_set[slot] = LINK_AUTO;
}

/* The model gives a zone that is new on the air the slot of one with no devices. */
static void controller_tell(uint8_t c);
static void slots_check(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(i);
        const uint8_t             zone = r->used ? r->zone : 0;
        if (slot_zone[i] != zone) {
            dirty = dirty || slot_zone[i] != 0;
            /* It was still to be told that nobody is left. */
            const bool    tell_it = slot_zone[i] != 0 && (untold >> i & 1u);
            const uint8_t had     = link_set[i];
            slot_zone[i]          = zone;
            slot_clear(i);
            for (uint8_t c = 0; tell_it && c < CONTROLLERS; c++) {
                if (c == had || (had == LINK_AUTO && controls(c))) {
                    controller_tell(c);
                }
            }
        }
    }
}

/* A free place, else that of one that is lost and that no zone names; CONTROLLERS for none. */
static void    settle_beside(uint8_t c);
static uint8_t place_free(void) {
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (!is_used(c)) {
            return c;
        }
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (controllers[c].at == BRIDGE_DEVICE_NONE && hot != HOT_FIRST + c
            && memchr(link_set, c, sizeof link_set) == NULL) {
            settle_beside(c);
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

/* The numbers that are left once each controller has one: those with none yet get theirs in the
 * order of their places, circuit(). Below 0 as many have to do without. */
static int circuits_left(void) {
    int left = 0;
    for (uint8_t n = 1; n <= ZONE_CONFIG_CIRCUITS; n++) {
        left += !circuit_taken(n);
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        left -= controls(c) && controllers[c].circuit == 0;
    }
    return left;
}

/* The controller has a number for its circuit, or gets one. Else it is one too many: it goes on
 * with the set-up it has, and no zone can be set to call it. */
static bool has_circuit(uint8_t c) {
    if (controllers[c].circuit != 0) {
        return true;
    }
    int left = circuits_left();
    for (uint8_t i = (uint8_t)(c + 1u); i < CONTROLLERS; i++) {
        left += controls(i) && controllers[i].circuit == 0; /* after it */
    }
    return left >= 0;
}

/* One that drives something: a thermostat can have INTERFACE_NONE. */
static bool has_interface(uint8_t c) {
    return controllers[c].interface != 0
           && !(is_wall(c) && controllers[c].interface == INTERFACE_NONE);
}

/* What the document of its circuit has, whole degrees or WATER_NONE; 0 if that was not seen. */
static uint8_t water_seen(uint8_t dev) {
    const uint8_t *doc, *v;
    size_t         n, vl;
    if (bridge_device_circuit_get(dev, &doc, &n) == 0) {
        return 0;
    }
    if (!tlv_find(doc, n, TAG_WATER_MAX, &v, &vl)) {
        return WATER_NONE;
    }
    if (vl != 2u) {
        return 0;
    }
    const unsigned whole = (unsigned)(v[0] << 8 | v[1]) / 100u;
    return (uint8_t)(whole < WATER_SEEN_MAX_C ? whole : WATER_SEEN_MAX_C);
}

/* What was seen gives a setting that is missing its first value. */
static void first_values_take(uint8_t c) {
    const uint8_t dev   = controllers[c].at;
    uint8_t       flags = controllers[c].flags;
    uint16_t      id;
    bool          is;
    if (is_relay(dev) && controllers[c].kind != bridge_device_get(dev)->kind) {
        controllers[c].kind = bridge_device_get(dev)->kind;
        dirty               = true;
    }
    flags |= system_controls_get(dev, &is) && is ? SEEN_CONTROLS : 0u;
    flags |= system_has_no_hot_water(dev) ? NO_HOT : 0u;
    const bool is_seen = bridge_device_interface_get(dev, &id);
    if (controllers[c].water_c == 0) {
        /* A new one has none. One that was reset had an interface, and maybe a limit too. */
        const uint8_t t        = water_seen(dev);
        const bool    is_new   = system_is_blank(dev) && !is_seen && controllers[c].interface == 0;
        controllers[c].water_c = t == 0 && is_new ? WATER_NONE : t;
        dirty                  = dirty || controllers[c].water_c != 0;
    }
    /* With 200 the owner said that it drives nothing, once the rest is set too. */
    const bool open = !has_interface(c) && !(flags & SET_MEASURES);
    const bool newly =
        is_seen && id != controllers[c].interface && (controllers[c].interface == 0 || open);
    if (newly) {
        controllers[c].interface = id;
        dirty                    = true;
    }
    system_measures_only_set(dev, !controls(c));
    if (flags != controllers[c].flags) {
        controllers[c].flags = flags;
        dirty                = true;
    }
    /* Not one that another has by this bridge's documents: then it gets one of its own, circuit().
     */
    const uint8_t n = system_circuit_number_get(dev);
    if (controls(c) ? controllers[c].circuit == 0 && n != 0 && !circuit_taken(n)
                    : controllers[c].circuit != 0) {
        controllers[c].circuit = controls(c) ? n : 0u; /* one that controls none leaves it */
        dirty                  = true;
    }
}

/* Every wall thermostat and wireless receiver of the network has its place, and what was seen
 * of it. */
static void home_number_make(void);
static void receiver_joined(uint8_t c);
static void controller_joined(uint8_t c);
static void begin(void) {
    uint8_t iid[8], dev;
    if (!snapshot_is_checked()) {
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
        const bool is_new = c == CONTROLLERS;
        if (is_new && is_relay(i) && (c = place_free()) < CONTROLLERS) {
            memset(&controllers[c], 0, sizeof controllers[c]);
            memcpy(controllers[c].iid, iid, sizeof iid);
            controllers[c].at = BRIDGE_DEVICE_NONE;
        }
        if (c < CONTROLLERS) {
            const bool was    = is_receiver(c);
            dirty             = dirty || controllers[c].at != i;
            controllers[c].at = i;
            first_values_take(c);
            if (!was && is_receiver(c)) {
                receiver_joined(c);
            }
            if (is_new) {
                controller_joined(c);
            }
        } else if (is_relay(i) || is_kind(i, BRIDGE_KIND_NONE)) {
            others_n++;
            other = i;
        }
    }
    /* A lost thermostat that was only assumed to control, until a receiver joined: the owner cannot
     * remove it, so its number is free. One that comes back gets another. */
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (is_used(c) && !controls(c) && controllers[c].circuit != 0) {
            controllers[c].circuit = 0;
            dirty                  = true;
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
    if (ours != 0) {
        home_number_make();
    }
}

/* What the documents of a server that ran the home before say of the zone: the one that heats
 * it, none, or LINK_UNKNOWN as they were not all seen. */
static uint8_t link_seen(size_t slot) {
    uint8_t by  = LINK_NONE;
    bool    any = false, all = others_n == 0;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        uint32_t zones = 0;
        if (!controls(c)) {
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

/* A controller that was removed, or controls no more, is none: its zones go on by themselves. */
static uint8_t link_left(uint8_t link) {
    return link < CONTROLLERS && !controls(link) ? LINK_NONE : link;
}

/* The zone's controller but for a thermostat in it: what was set; what a server had; the home's
 * only one. */
static uint8_t link_base(size_t slot) {
    const uint8_t set   = link_set[slot];
    uint8_t       found = LINK_NONE, link;
    unsigned      n     = others_n;
    link = set == LINK_AUTO ? here >> slot & 1u ? LINK_UNKNOWN : link_seen(slot) : set;
    if (link == LINK_UNKNOWN) {
        for (uint8_t c = 0; c < CONTROLLERS; c++) {
            if (controls(c)) {
                found = c;
                n++;
            }
        }
        link = n == 0 ? LINK_NONE : n == 1u && found != LINK_NONE ? found : LINK_UNKNOWN;
    }
    return link_left(link);
}

/* The zone's controller: its place, LINK_NONE or LINK_UNKNOWN. A thermostat in the zone that
 * controls the heating is it. */
static uint8_t zone_link(size_t slot) {
    const uint8_t zone  = bridge_zone_slot_get(slot)->zone;
    uint8_t       found = LINK_NONE;
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        const uint8_t at = is_used(c) ? controllers[c].at : BRIDGE_DEVICE_NONE;
        if (at >= BRIDGE_DEVICES_MAX || !is_kind(at, BRIDGE_KIND_WALL)
            || bridge_device_get(at)->zone != zone || !controls(c)) {
            continue;
        }
        if (found != LINK_NONE) {
            return LINK_UNKNOWN; /* two, which a server would not have */
        }
        found = c;
    }
    return found != LINK_NONE ? found : link_base(slot);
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

/* A receiver came to the home. The zones of a thermostat that was only taken to control them are
 * its own from now on: that one has no document that says so. */
static void receiver_joined(uint8_t c) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (link_set[i] < CONTROLLERS && is_wall(link_set[i]) && !controls(link_set[i])) {
            choose(i, c);
            untold |= (uint16_t)(1u << i);
        }
    }
}

/* How many zones call this controller. */
static unsigned zones_of(uint8_t c) {
    unsigned n = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        n += bridge_zone_slot_get(i)->used && zone_link(i) == c;
    }
    return n;
}

/* The zones, a bit per slot, that were set to call no controller and that this one can take. Not
 * those that a server had so, until the owner changes them. */
static uint16_t zones_for(uint8_t c) {
    unsigned served_n = zones_of(c);
    uint16_t zones    = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX && served_n < ZONE_CONFIG_CONTROLLER_ZONES; i++) {
        if (bridge_zone_slot_get(i)->used && link_set[i] == LINK_NONE
            && zone_link(i) == LINK_NONE) {
            zones |= (uint16_t)(1u << i);
            served_n++;
        }
    }
    return zones;
}

static void question_set(uint8_t c) {
    if (question != c) {
        question         = c;
        question_unsaved = dirty = true;
    }
}

/* It may take the place of one that was removed. Zones that were set to none, by that or by the
 * owner, stay so by themselves. One that is asked about already stays so while it is there. */
static void controller_joined(uint8_t c) {
    const bool asked = controls(question) && controllers[question].at < BRIDGE_DEVICES_MAX;
    if (!asked && controls(c) && zones_for(c) != 0) {
        question_set(c);
    }
}

/* c controls nothing any more. If one other is in the network, that may be what replaced it. */
static void question_after(uint8_t c) {
    if (question == c) {
        question_set(NO_QUESTION);
    }
    uint8_t next = NO_QUESTION;
    for (uint8_t i = 0; i < CONTROLLERS; i++) {
        if (i != c && controls(i) && controllers[i].at < BRIDGE_DEVICES_MAX) {
            if (next != NO_QUESTION) {
                return;
            }
            next = i;
        }
    }
    controller_joined(next);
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

/* An interface that is a relay (freedo docs/PROTOCOL.md:680). What a receiver's say is not known,
 * so any other may have a limit. */
static bool is_switch(uint16_t id) {
    return id == 1u || (id >= 5u && id <= 7u) || id == 9u;
}

/* None is fine: the boiler's own limit counts then (freedo docs/PROTOCOL.md:1892-1896). But a
 * server may have set one that was not seen, for underfloor heating say, and a document without
 * it would lift that. One that only switches cannot tell a temperature. */
static bool water_is_known(uint8_t c) {
    return controllers[c].water_c != 0 || (has_interface(c) && is_switch(controllers[c].interface));
}

static bool has_water_max(uint8_t c) {
    return controllers[c].water_c != 0 && controllers[c].water_c != WATER_NONE;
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

/* A device gets its zone first, then its settings. A receiver is in none. */
static bool needs_zone(uint8_t dev) {
    return !is_kind(dev, BRIDGE_KIND_RECEIVER) && bridge_device_get(dev)->zone == 0;
}

/* A device of a home that a server ran has not said yet which zone it is in, or what it is. Not one
 * that waits here for a zone, nor one that holds no document: if it was lost that a device paired
 * here, that shows it, once it asks. Nor a thermostat whose document was seen: it is in none. The
 * one that the hot water is controlled from counts: it is in a zone as well (heating-setup.md). */
static bool is_unplaced(uint8_t dev) {
    uint8_t  iid[8];
    uint32_t zones;
    return needs_zone(dev) && !(paired & bit(dev)) && !system_is_blank(dev) && live(dev, iid)
           && !(is_kind(dev, BRIDGE_KIND_WALL) && bridge_device_zones_heated_get(dev, &zones));
}

static bool has_unplaced(void) {
    uint8_t i = 0;
    while (i < BRIDGE_DEVICES_MAX && !is_unplaced(i)) {
        i++;
    }
    return i < BRIDGE_DEVICES_MAX;
}

/* The controller heats a zone by a server's document that nobody here is known to be in, and one
 * that may be is still to say so. A document of this bridge's would not have that zone. */
static bool may_lose_zone(uint8_t c) {
    const uint8_t at = controllers[c].at;
    if ((controllers[c].flags & HAD_OURS) || at >= BRIDGE_DEVICES_MAX || system_is_blank(at)
        || !has_unplaced()) {
        return false;
    }
    uint8_t z = 1;
    while (z <= BRIDGE_ZONE_NUMBER_MAX && !(system_heats_zone(at, z) && members(z) == 0)) {
        z++;
    }
    return z <= BRIDGE_ZONE_NUMBER_MAX;
}

/* The controller has a record of the zone, or may have one, and would go on with its last call
 * for heat once the zone has another. had: the zone's controller before. */
static bool holds(uint8_t c, size_t slot, uint8_t had) {
    uint32_t zones = 0;
    if (c == had) {
        return true;
    }
    if (!controls(c)) {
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

#define NEEDS_DEVICE 0x80u /* it is not in the network */
/* It is known which device measures the zone. */
static bool is_measured(const struct bridge_zone *r) {
    return in_zone(r->measuring, r->zone);
}

/* A wall thermostat in the zone that controls the heating, but for one device. */
static bool has_controller_in(uint8_t zone, uint8_t but) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (i != but && is_kind(i, BRIDGE_KIND_WALL) && in_zone(i, zone)
            && controller_of(i) < CONTROLLERS) {
            return true;
        }
    }
    return false;
}

/* A thermostat that controls no heating has an interface all the same, and rewrites its own
 * firmware if a document has another, or none (PROTOCOL.md:626-662). So it must be handed back,
 * unless it has none. */
static bool lacks_interface(uint8_t dev) {
    const uint8_t c = place_of(dev);
    return c < CONTROLLERS && controllers[c].interface == 0
           && !(controllers[c].flags & NO_INTERFACE) && !system_is_blank(dev);
}

/* What is missing for a device's documents as one of a zone: its own, or its zone's. A new document
 * first empties its store, so it must hold all that the device had. */
static uint8_t zone_needs(uint8_t dev, uint8_t zone) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    uint8_t n = !system_home_get(NULL) || !offset_known(dev) || r == NULL || !is_measured(r)
                    ? BRIDGE_DEVICE_NEEDS_REPORTS
                    : 0u;
    n |= lacks_interface(dev) ? BRIDGE_DEVICE_NEEDS_INTERFACE : 0u;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            n |= is_kind(i, BRIDGE_KIND_NONE) ? BRIDGE_DEVICE_NEEDS_REPORTS : 0u;
            n |= is_kind(i, BRIDGE_KIND_WALL) && place_of(i) == CONTROLLERS
                     ? BRIDGE_DEVICE_NEEDS_PLACE
                     : 0u;
        }
    }
    const uint8_t link = link_of(zone);
    if (!(n & BRIDGE_DEVICE_NEEDS_PLACE) && link == LINK_UNKNOWN) {
        n |= BRIDGE_DEVICE_NEEDS_CONTROLLER;
    }
    if (link < CONTROLLERS && !has_circuit(link)) {
        n |= BRIDGE_DEVICE_NEEDS_CIRCUIT;
    }
    return n;
}

/* What is missing for a controller's documents: a record for each zone names its measuring
 * device too. but: a zone whose measuring device is about to be set, or 0. */
static uint8_t needs(uint8_t c, uint8_t but) {
    const uint8_t dev = controller_dev(c);
    uint8_t       n   = 0;
    if (dev == BRIDGE_DEVICE_NONE) {
        return NEEDS_DEVICE;
    }
    n |= !has_circuit(c) ? BRIDGE_DEVICE_NEEDS_CIRCUIT : 0u;
    n |= !has_interface(c) ? BRIDGE_DEVICE_NEEDS_INTERFACE : 0u;
    n |= !water_is_known(c) ? BRIDGE_DEVICE_NEEDS_WATER_MAX : 0u;
    n |=
        hot == HOT_NOT_SET && !(controllers[c].flags & NO_HOT) ? BRIDGE_DEVICE_NEEDS_HOT_WATER : 0u;
    n |= !system_home_get(NULL) || !offset_known(dev) || may_lose_zone(c)
             ? BRIDGE_DEVICE_NEEDS_REPORTS
             : 0u;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used || members(r->zone) == 0) {
            continue;
        }
        const uint8_t link = zone_link(i);
        if (link == c && r->zone != but && !is_measured(r)) {
            n |= BRIDGE_DEVICE_NEEDS_REPORTS;
        } else if (link == c && r->zone != but && (unread >> i & 1u) && knows[i] != r->measuring) {
            /* Else it would ask a device that does not know yet that it measures. */
            n |= zone_needs(r->measuring, r->zone);
        }
        if (link == LINK_UNKNOWN && may_hold_others(c)) {
            n |= BRIDGE_DEVICE_NEEDS_CONTROLLER;
        }
    }
    return n;
}

/* What is missing for the device's documents, BRIDGE_DEVICE_NEEDS_*. Until nothing is it keeps what
 * it has: a change is saved in any case, and read then. */
static uint8_t waits(uint8_t dev) {
    const uint8_t c = controller_of(dev), zone = bridge_device_get(dev)->zone;
    return (uint8_t)((c < CONTROLLERS ? needs(c, 0) : 0u)
                     | (zone != 0 ? zone_needs(dev, zone) : 0u));
}

/* The home needs a number. One that a server ran has its own, which a thermostat or a receiver
 * soon tells, once it has said what it is. In any other it is this bridge's to choose: any but
 * 0. */
static void home_number_make(void) {
    uint8_t iid[8];
    if (system_home_get(NULL)) {
        return;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (live(i, iid)
            && (is_kind(i, BRIDGE_KIND_NONE) || (is_relay(i) && !system_is_blank(i)))) {
            return;
        }
    }
    char     t[12];
    uint32_t r;
    board_random_get((uint8_t *)&r, sizeof r);
    snprintf(t, sizeof t, "%lu", (unsigned long)(1u + r % 9999999u));
    system_home_read(t);
}

enum zone_config_rc zone_config_check(void) {
    return snapshot_is_checked() ? ZONE_CONFIG_OK : ZONE_CONFIG_NO_NETWORK;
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

/* It is what the hot water is controlled from. */
static bool controls_hot_water(uint8_t dev) {
    return hot >= HOT_FIRST && dev != BRIDGE_DEVICE_NONE && control_dev() == dev;
}

/* The number of its circuit, which its zones' documents name and it asks with. One that was
 * not seen gets the lowest that no other has. 0 if none is left. */
static uint8_t circuit(uint8_t c) {
    const bool has = has_circuit(c);
    for (uint8_t n = 1; has && controllers[c].circuit == 0; n++) {
        if (!circuit_taken(n)) {
            controllers[c].circuit = n;
            dirty                  = true;
        }
    }
    return controllers[c].circuit;
}

/* A zone or the hot water is to call it, so its number is its own from now on, whoever pairs before
 * it is told. Not while it may have one of a server's that was not seen yet. */
static void circuit_keep(uint8_t c) {
    const uint8_t dev = controllers[c].at;
    if ((controllers[c].flags & HAD_OURS) || system_is_blank(dev)
        || system_circuit_number_get(dev) != 0) {
        (void)circuit(c);
    }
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
    const struct bridge_device *d               = bridge_device_get(dev);
    const struct bridge_zone   *r               = bridge_zone_get(d->zone);
    const bool                  valve           = d->kind == BRIDGE_KIND_VALVE;
    const uint8_t               c               = controller_of(dev);
    const uint8_t               place           = place_of(dev);
    const bool                  valve_or_sensor = place == CONTROLLERS;
    uint32_t                    number          = 0;
    int16_t                     offset;
    (void)system_home_get(&number);
    put_u8(s, 0x0143, 0);
    if (d->kind != BRIDGE_KIND_RECEIVER) {
        put_u16(s, 0x0140, bridge_device_offset_get(dev, &offset) ? (uint16_t)offset : 0u);
    }
    if (valve) {
        put_u16(s, 0x015D, VALVE_ID);
    } else if (place < CONTROLLERS && controllers[place].interface != 0) {
        put_u16(s, 0x015D, controllers[place].interface);
    }
    const uint8_t h[4] = {
        (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number};
    put_tlv(s, 0x015C, h, sizeof h);
    put_u8(s, 0x02B3, 0);
    if (valve) {
        put_u16(s, 0x021A, 0);
        put_u8(s, 0x0149, 0);
    }
    const bool owner = r && r->measuring == dev;
    /* A record for the hot water and one for its zone, as a controller has. No capture shows what
     * such a device gets (docs/heating-setup.md, H4). */
    if (controls_hot_water(dev)) {
        put_record(s, ROLE_MEMBER, 0);
    }
    if (c < CONTROLLERS) {
        put_controller_records(s, c, dev);
    } else if (valve_or_sensor) {
        put_record(s, owner ? ROLE_OWNER : ROLE_MEMBER, d->zone);
    } else {
        put_record(s, owner ? ROLE_WALL_OWNER : ROLE_WALL_MEMBER, d->zone);
    }
    put_u16(s, 0x0158, valve_or_sensor ? 0x0200u : 0u);
}

/* As it was seen, as not all its tags are known, with the owner's 2040 for its own. */
static void circuit_document(struct sink *s, uint8_t c) {
    const uint8_t *doc;
    size_t         n;
    (void)bridge_device_circuit_get(controller_dev(c), &doc, &n);
    if (has_water_max(c)) {
        put_u16(s, TAG_WATER_MAX, (uint16_t)(controllers[c].water_c * 100u));
    }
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

/* The hot water's, whose device the cloud names twice, also while that is lost. With a second
 * device to control it from no document was captured: that one is named as the
 * member of a zone is, and reads this one too. */
static void hot_water_document(struct sink *s) {
    const uint8_t *iid = controllers[hot - HOT_FIRST].iid;
    put_u8(s, 0x6020, 2);
    put_u8(s, 0x63E0, 1);
    put_iid_uri(s, 0x63A0, iid, "s");
    put_iid_uri(s, 0x8400, iid, "p");
    put_iid_uri(s, 0x8400, iid, "p");
    put_iid_uri(s, 0x8000, iid, "s");
    const uint8_t from = control_dev();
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
            if (what == DOC_DEVICE && controls_hot_water(dev)) {
                /* So that it reads the hot water's. */
                put_iid_uri(&s, 0x8000, controllers[hot - HOT_FIRST].iid, "s");
            }
            for (unsigned i = 0; i < ETAG_LEN; i++) {
                etag[i] = (uint8_t)(s.hash >> (56u - 8u * i));
            }
            s = (struct sink){.from = from, .cap = cap, .out = out};
        }
        if (what == DOC_CIRCUIT) {
            circuit_document(&s, controller_of(dev));
        } else if (what == EXCHANGE_HOT_WATER) {
            hot_water_document(&s);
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
 * NO_ZONE. With what NULL it can be any. */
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
            ok = what == NULL || (vl == strlen(what) && memcmp(v, what, vl) == 0);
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
        return switches_hot_water(place_of(dev)) || controls_hot_water(dev);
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

static void forget_measuring(uint8_t dev) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        knows[i] = knows[i] == dev ? BRIDGE_DEVICE_NONE : knows[i];
    }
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
        forget_measuring(dev); /* it says what it measures now */
        if (c < CONTROLLERS) {
            to_follow[c] = has_zone(dev, EXCHANGE_HOT_WATER) ? HOT_BIT : 0u;
            for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
                const struct bridge_zone *r = bridge_zone_slot_get(i);
                to_follow[c] |= r->used && has_zone(dev, r->zone) ? (uint32_t)1 << i : 0u;
            }
        }
        return;
    }
    if (!(own_read & bit(dev)) || (c == CONTROLLERS && what == EXCHANGE_HOT_WATER)) {
        return; /* its zone's is the one that counts */
    }
    if (c < CONTROLLERS && what != DOC_CIRCUIT) {
        to_follow[c] &= ~(what == EXCHANGE_HOT_WATER ? HOT_BIT : (uint32_t)1 << slot_of(what));
    }
    if (c == CONTROLLERS || to_follow[c] == 0) {
        const size_t slot = slot_of(bridge_device_get(dev)->zone);
        if (slot < BRIDGE_ZONES_MAX && bridge_zone_slot_get(slot)->measuring == dev) {
            unread &= (uint16_t) ~(1u << slot);
        }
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
    }
    const uint8_t c = place_of(dev);
    if (what == DOC_DEVICE && c < CONTROLLERS) {
        settle(c);
        uint8_t f = controllers[c].flags;
        if (controls(c)) {
            if (!same) {
                f = (uint8_t)((f | HAD_OURS) & ~NO_INTERFACE);
                links_keep(c);
            }
        } else {
            f &= (uint8_t) ~(HAD_OURS | OWED);
            f |= controllers[c].interface == 0 ? NO_INTERFACE : 0u;
        }
        dirty                = dirty || controllers[c].flags != f;
        controllers[c].flags = f;
    }
    if (same || !more) {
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
         * its own document came from, or its zones' (PROTOCOL.md:639-645). So one with nothing in
         * it waits for the interface, or it would start with none. */
        const uint8_t n = number_path(m, 'c', "config");
        if (n != NO_ZONE && n != EXCHANGE_HOT_WATER && water_is_known(c)
            && (has_interface(c) || has_water_max(c))
            && (n == circuit(c) || n == system_circuit_number_get(dev))) {
            return answer_document(dev, DOC_CIRCUIT, m, out, len);
        }
    }
    if ((d->zone == 0 && c == CONTROLLERS) || waits(dev) != 0) {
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
/* The length of the UTF-8 character at s, 0 if it is none. HomeKit stops the bridge for a name that
 * has one of those. */
static size_t character_length(const uint8_t *s) {
    static const uint32_t FIRST[] = {0, 0, 0x80, 0x800, 0x10000}; /* the first of each length */
    const size_t          n       = s[0] < 0x80u              ? 1u
                                    : (s[0] & 0xE0u) == 0xC0u ? 2u
                                    : (s[0] & 0xF0u) == 0xE0u ? 3u
                                    : (s[0] & 0xF8u) == 0xF0u ? 4u
                                                              : 0u;
    uint32_t              c       = n > 1u ? s[0] & (0x7Fu >> n) : s[0];
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xC0u) != 0x80u) { /* its NUL too */
            return 0;
        }
        c = c << 6 | (s[i] & 0x3Fu);
    }
    return n != 0 && c >= FIRST[n] && c <= 0x10FFFFu && (c < 0xD800u || c > 0xDFFFu) ? n : 0u;
}

static bool name_good(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= BRIDGE_ZONE_NAME_MAX) {
        return false;
    }
    while (*s) {
        n = character_length((const uint8_t *)s);
        if (n == 0 || (unsigned char)*s < 0x20u || *s == 0x7F) {
            return false;
        }
        s += n;
    }
    return true;
}

/* The exchange takes these devices' zones from here, not from their reports. */
static void placed_tell(void) {
    uint64_t devs = ours;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        /* A thermostat in no zone was lost, and says itself which is its own. */
        const bool lost = bridge_device_get(i)->zone == 0 && is_kind(i, BRIDGE_KIND_WALL);
        devs &= !lost ? ~(uint64_t)0 : ~bit(i);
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

/* What the hot water is controlled from has a record of it: its zone is to hear of a change, with
 * the next pass. */
static void control_tell(void) {
    const uint8_t dev = control_dev();
    const size_t  slot =
        dev == BRIDGE_DEVICE_NONE ? BRIDGE_ZONES_MAX : slot_of(bridge_device_get(dev)->zone);
    if (slot < BRIDGE_ZONES_MAX) {
        untold |= (uint16_t)(1u << slot);
        dirty = true;
    }
}

static void controller_edited(uint8_t c) {
    if (controller_dev(c) != BRIDGE_DEVICE_NONE) {
        links_keep(c);
    }
    controller_tell(c);
}

/* The zone has gone to the controller want, or none: the others that hold it hear of it. */
static void others_let_go(size_t slot, uint8_t want, uint8_t had) {
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (c != want && holds(c, slot, had)) {
            controller_tell(c);
        }
    }
}

/* The zone goes from whoever had it, to the controller link or to none. c is the one that knows of
 * it anyway: the new controller, or one that leaves. Every change of a zone in use goes this way,
 * as whoever had it is not known any more once another is set. */
static void hand_over(size_t slot, uint8_t link, uint8_t c) {
    const uint8_t had = link_base(slot);
    choose(slot, link);
    if (had != c) {
        others_let_go(slot, c, had);
    }
}

static void take(size_t slot, uint8_t c) {
    hand_over(slot, c, c);
}

static void measuring_choose(uint8_t zone, uint8_t dev) {
    const size_t   slot = slot_of(zone);
    const uint16_t b    = (uint16_t)(1u << slot);
    const uint8_t  was  = bridge_zone_get(zone)->measuring;
    if (was != dev) {
        knows[slot] = unread & b ? knows[slot] : was;
        /* The one before, chosen again, has read of nothing else. */
        unread =
            (uint16_t)(knows[slot] == dev && dev != BRIDGE_DEVICE_NONE ? unread & ~b : unread | b);
        (void)zone_measuring_set(zone, dev);
    }
}

/* The zone was edited: its measuring device is settled, and its devices' documents are
 * this file's from now on, as are its controller's. */
static void edited(uint8_t zone) {
    const size_t  slot = slot_of(zone);
    const uint8_t c    = zone_link(slot);
    measuring_choose(zone, elect(zone));
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            ours |= bit(i);
            due_add(i);
        }
    }
    /* Nobody is there to hear, and who heated it is not known yet. */
    const bool later = c == LINK_UNKNOWN && members(zone) == 0;
    untold           = (uint16_t)(later ? untold | 1u << slot : untold & ~(1u << slot));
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

/* What keeps the device out of any zone, or ZONE_CONFIG_OK. */
static enum zone_config_rc device_check(uint8_t dev) {
    uint8_t iid[8];
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    if (is_kind(dev, BRIDGE_KIND_NONE)) {
        return ZONE_CONFIG_UNKNOWN_KIND; /* it may be a receiver */
    }
    if (is_kind(dev, BRIDGE_KIND_RECEIVER)) {
        return ZONE_CONFIG_NOT_FOR_ZONE;
    }
    return is_kind(dev, BRIDGE_KIND_WALL) && place_of(dev) == CONTROLLERS ? ZONE_CONFIG_FULL
                                                                          : ZONE_CONFIG_OK;
}

static unsigned zones_used(void) {
    unsigned n = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        n += bridge_zone_slot_get(i)->used;
    }
    return n;
}

/* A controller's document has the zone: its device may only not have said so yet. */
static bool is_heated(uint8_t zone) {
    uint8_t c = 0;
    while (c < CONTROLLERS && !(is_used(c) && system_heats_zone(controllers[c].at, zone))) {
        c++;
    }
    return c < CONTROLLERS;
}

/* link: the zone's controller, unless the device is one itself. LINK_AUTO: nothing is set. */
static enum zone_config_rc create(const char *name, uint8_t dev, uint8_t link, uint8_t *zone) {
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    const enum zone_config_rc rc = device_check(dev);
    if (rc != ZONE_CONFIG_OK || zones_used() == BRIDGE_ZONES_MAX) {
        return rc != ZONE_CONFIG_OK ? rc : ZONE_CONFIG_FULL;
    }
    /* Not the number of one that is gone, for long: a device that was lost comes back with it. */
    for (uint8_t i = 0; i < BRIDGE_ZONE_NUMBER_MAX; i++) {
        const uint8_t z = (uint8_t)((last_zone + i) % BRIDGE_ZONE_NUMBER_MAX + 1u);
        if (bridge_zone_get(z) == NULL && members(z) == 0 && !is_heated(z)
            && exchange_state_create(z)) {
            if (zone_add(z, name) == NULL) {
                return ZONE_CONFIG_FULL;
            }
            slots_check();
            last_zone = z;
            here |= (uint16_t)(1u << slot_of(z));
            /* No other has it, or is to hear of it. */
            choose(slot_of(z), controller_of(dev) < CONTROLLERS ? controller_of(dev) : link);
            (void)schedule_clear(z); /* another zone had this number */
            *zone = z;
            dirty = true;
            return zone_config_device_set(dev, z);
        }
    }
    return ZONE_CONFIG_FULL;
}

enum zone_config_rc zone_config_create(const char *name, uint8_t dev, uint8_t *zone) {
    return create(name, dev, LINK_AUTO, zone);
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

/* A zone with no devices goes, and its schedule with it. */
static void remove_empty(uint8_t zone) {
    const size_t  slot = slot_of(zone);
    const uint8_t had  = zone_link(slot);
    if (had != LINK_UNKNOWN) {
        choose(slot, had); /* the one that hears of it, if one is still to */
    }
    last_zone = zone > last_zone ? zone : last_zone;
    zone_remove(zone);
    slots_check();
    system_zone_forget(zone); /* else may_lose_zone() could keep this from the controller */
    exchange_state_delete(zone);
    (void)schedule_clear(zone);
    dirty = true;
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
    remove_empty(zone);
    return ZONE_CONFIG_OK;
}

/* A wall thermostat or a wireless sensor. A zone takes one of them. */
static bool is_thermostat(uint8_t dev) {
    return is_kind(dev, BRIDGE_KIND_WALL) || is_kind(dev, BRIDGE_KIND_SENSOR);
}

static bool has_thermostat(uint8_t zone) {
    uint8_t i = 0;
    while (i < BRIDGE_DEVICES_MAX && !(is_thermostat(i) && in_zone(i, zone))) {
        i++;
    }
    return i < BRIDGE_DEVICES_MAX;
}

enum zone_config_rc zone_config_device_set(uint8_t dev, uint8_t zone) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    begin();
    const enum zone_config_rc rc = device_check(dev);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    const struct bridge_device *d   = bridge_device_get(dev);
    const uint8_t               was = d->zone;
    const uint8_t               c   = controller_of(dev);
    if (was == zone) {
        return ZONE_CONFIG_OK;
    }
    if (is_thermostat(dev) && has_thermostat(zone)) {
        return ZONE_CONFIG_HAS_THERMOSTAT;
    }
    if (members(zone) >= ZONE_CONFIG_MEMBERS_MAX) {
        return ZONE_CONFIG_FULL;
    }
    if (c < CONTROLLERS && !has_circuit(c) && members(zone) != 0 && link_of(zone) != LINK_NONE
        && link_of(zone) != c) {
        return ZONE_CONFIG_CONTROLLERS_FULL; /* one that heats the zone would let go of it */
    }
    if (c < CONTROLLERS) { /* it goes on heating the zone it leaves */
        circuit_keep(c);
        if (slot_of(was) < BRIDGE_ZONES_MAX) {
            take(slot_of(was), c);
        }
        take(slot_of(zone), c);
    }
    device_zone_set(dev, zone, (enum bridge_device_kind)d->kind);
    paired_set(paired & ~bit(dev));
    if (slot_of(was) < BRIDGE_ZONES_MAX) {
        edited(was);
        if (members(was) == 0) {
            remove_empty(was);
        }
    }
    edited(zone);
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_measuring_set(uint8_t zone, uint8_t dev) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    if (r == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!in_zone(dev, zone)) {
        return ZONE_CONFIG_NOT_IN_ZONE;
    }
    /* Also if it does already, but by a server's documents: they may not say so. */
    if (r->measuring != dev || !(ours & bit(dev))) {
        measuring_choose(zone, dev);
        edited(zone);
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

/* The place of a device that is to control the heating. */
static enum zone_config_rc controller_place(uint8_t dev, uint8_t *c) {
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
    return *c == CONTROLLERS ? ZONE_CONFIG_FULL
           : !controls(*c)   ? ZONE_CONFIG_CONTROLLER
                             : ZONE_CONFIG_OK;
}

/* The same for a setting of it. */
static enum zone_config_rc setting_place(uint8_t dev, uint8_t *c) {
    const enum zone_config_rc rc = controller_place(dev, c);
    if (*c == CONTROLLERS || !needs_zone(dev)) {
        return rc;
    }
    *c = CONTROLLERS;
    return ZONE_CONFIG_NEEDS_ZONE;
}

/* The same for one that zones, or the hot water, are to call. */
static enum zone_config_rc called_place(uint8_t dev, uint8_t *c) {
    const enum zone_config_rc rc = setting_place(dev, c);
    return rc == ZONE_CONFIG_OK && !has_circuit(*c) ? ZONE_CONFIG_CONTROLLERS_FULL : rc;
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
        rc = called_place(dev, &want);
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    begin();
    if (want < CONTROLLERS) {
        settle(want);
        circuit_keep(want);
    }
    const size_t  slot = slot_of(zone);
    const uint8_t now = zone_link(slot), was = link_set[slot];
    const uint8_t had = link_base(slot); /* not now's yet, if its thermostat only just showed */
    if (now < CONTROLLERS && now != want && is_kind(controller_dev(now), BRIDGE_KIND_WALL)
        && in_zone(controller_dev(now), zone)) {
        return ZONE_CONFIG_CONTROLLER; /* the thermostat in the zone that controls has it */
    }
    if (members(zone) == 0) {
        take(slot, want);
        return ZONE_CONFIG_OK;
    }
    /* The documents say so already: by one made here, or a server's. */
    if ((now == want && had == want
         && (was != LINK_AUTO || (!(here >> slot & 1u) && link_seen(slot) == want)))) {
        choose(slot, want);
        return ZONE_CONFIG_OK;
    }
    take(slot, want);
    edited(zone);
    return ZONE_CONFIG_OK;
}

uint16_t zone_config_question_get(uint8_t *dev) {
    uint8_t c;
    *dev = BRIDGE_DEVICE_NONE;
    if (!snapshot_is_checked()) {
        return 0;
    }
    begin();
    const uint8_t  at    = question < CONTROLLERS ? controller_dev(question) : BRIDGE_DEVICE_NONE;
    const uint16_t zones = called_place(at, &c) == ZONE_CONFIG_OK ? zones_for(c) : 0u;
    *dev                 = zones != 0 ? at : BRIDGE_DEVICE_NONE;
    return zones;
}

enum zone_config_rc zone_config_question_answer(uint8_t dev, bool yes) {
    uint8_t        asked;
    const uint16_t zones = zone_config_question_get(&asked);
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (zones == 0 || asked != dev) {
        return ZONE_CONFIG_INVALID; /* answered already, or there is nothing to ask any more */
    }
    for (size_t i = 0; yes && i < BRIDGE_ZONES_MAX; i++) {
        const enum zone_config_rc rc =
            zones >> i & 1u ? zone_config_controller_set(bridge_zone_slot_get(i)->zone, dev)
                            : ZONE_CONFIG_OK;
        if (rc != ZONE_CONFIG_OK) {
            return rc;
        }
    }
    question_set(NO_QUESTION);
    return ZONE_CONFIG_OK;
}

/* --- A zone at pairing ------------------------------------------------------------ */
void zone_config_device_paired(uint8_t dev) {
    if (dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->zone == 0) {
        paired_set(paired | bit(dev));
    }
}

/* It is still to get a zone: not a receiver, nor one that has a zone since an older image ran, nor
 * one that the board's list does not have now. */
static bool wants_zone(uint8_t dev) {
    uint8_t iid[8];
    return (paired & bit(dev)) && live(dev, iid) && needs_zone(dev);
}

/* Whether the home has a wall thermostat or receiver with no place here: that may be a zone's
 * controller too. */
static bool has_more_relays(void) {
    uint8_t iid[8], i = 0;
    while (i < BRIDGE_DEVICES_MAX && !(is_relay(i) && live(i, iid) && place_of(i) == CONTROLLERS)) {
        i++;
    }
    return i < BRIDGE_DEVICES_MAX;
}

/* What keeps a zone of its own from the device, and else the controller that this one is to call,
 * LINK_AUTO with none in the home: it then gets the first that comes. */
static enum bridge_wait wait_of(uint8_t dev, uint8_t *link) {
    const enum zone_config_rc rc = device_check(dev);
    unsigned                  n  = 0;
    *link                        = LINK_AUTO;
    if (rc == ZONE_CONFIG_UNKNOWN_KIND) {
        return BRIDGE_WAIT_NOT_KNOWN;
    }
    if (rc != ZONE_CONFIG_OK || zones_used() == BRIDGE_ZONES_MAX) {
        return BRIDGE_WAIT_NO_ZONE;
    }
    if (has_unplaced()) {
        return BRIDGE_WAIT_HOME_NOT_KNOWN;
    }
    if (controller_of(dev) < CONTROLLERS) {
        return BRIDGE_WAIT_NONE; /* it calls itself */
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (controls(c)) {
            *link = c;
            n++;
        }
    }
    /* A zone whose controller is not known can turn out to be its own. */
    return n > 1u || has_more_relays() ? BRIDGE_WAIT_CONTROLLERS
           : n == 1u && zones_of(*link) + zones_of(LINK_UNKNOWN) >= ZONE_CONFIG_CONTROLLER_ZONES
               ? BRIDGE_WAIT_CONTROLLER_FULL
               : BRIDGE_WAIT_NONE;
}

/* "Zone 3" beside two others, or by the next number that no zone has as its name. */
static void new_name_get(char name[BRIDGE_ZONE_NAME_MAX]) {
    unsigned n = zones_used();
    size_t   i;
    do {
        snprintf(name, BRIDGE_ZONE_NAME_MAX, "Zone %u", ++n);
        for (i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *r = bridge_zone_slot_get(i);
            if (r->used && strcmp(r->name, name) == 0) {
                break;
            }
        }
    } while (i < BRIDGE_ZONES_MAX);
}

/* Those that nothing keeps from it any more get their zones. The controllers come first, so that
 * the others leave them room for their own. One that the board's list does not have stays: that can
 * be for a moment, and one that left goes with zone_config_device_drop(). */
static void look_for_paired(void) {
    for (uint8_t i = 0; paired != 0 && i < 2u * BRIDGE_DEVICES_MAX; i++) {
        const uint8_t dev = i % BRIDGE_DEVICES_MAX;
        uint8_t       iid[8], link, zone;
        char          name[BRIDGE_ZONE_NAME_MAX];
        if (live(dev, iid) && !needs_zone(dev)) {
            paired_set(paired & ~bit(dev));
        } else if (wants_zone(dev) && (i >= BRIDGE_DEVICES_MAX || controller_of(dev) < CONTROLLERS)
                   && wait_of(dev, &link) == BRIDGE_WAIT_NONE) {
            new_name_get(name);
            if (create(name, dev, link, &zone) == ZONE_CONFIG_OK) {
                made_set((uint16_t)(made | 1u << slot_of(zone)));
            }
        }
    }
}

enum bridge_wait zone_config_device_wait_get(uint8_t dev) {
    uint8_t link;
    begin();
    return snapshot_is_checked() && dev < BRIDGE_DEVICES_MAX && wants_zone(dev)
               ? wait_of(dev, &link)
               : BRIDGE_WAIT_NONE;
}

bool zone_config_is_unplaced(uint8_t dev) {
    begin();
    return snapshot_is_checked() && dev < BRIDGE_DEVICES_MAX && is_unplaced(dev);
}

bool zone_config_is_new(uint8_t zone) {
    begin();
    const size_t slot = slot_of(zone);
    return snapshot_is_checked() && slot < BRIDGE_ZONES_MAX && (made >> slot & 1u);
}

enum zone_config_rc zone_config_new_clear(uint8_t zone) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    begin();
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    made_set((uint16_t)(made & ~(1u << slot_of(zone))));
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_controls_get(uint8_t dev, bool *is) {
    uint8_t                   c;
    const enum zone_config_rc rc = controller_place(dev, &c);
    *is                          = rc == ZONE_CONFIG_OK;
    return rc == ZONE_CONFIG_CONTROLLER && c < CONTROLLERS ? ZONE_CONFIG_OK : rc;
}

/* What the zones of a controller get that is none any more: the home's only other one, else none.
 */
static uint8_t link_after(uint8_t c) {
    uint8_t found = LINK_NONE;
    for (uint8_t i = 0; i < CONTROLLERS; i++) {
        if (i != c && controls(i)) {
            if (found != LINK_NONE) {
                return LINK_NONE;
            }
            found = i;
        }
    }
    return found;
}

/* It switches the hot water no more, and none of the others did. */
static void hot_water_leaves(void) {
    control_tell();
    hot = HOT_NOT_SET;
    for (uint8_t i = 0; i < CONTROLLERS; i++) {
        controllers[i].flags |= is_used(i) ? NO_HOT : 0u;
    }
}

enum zone_config_rc zone_config_controls_set(uint8_t dev, bool is) {
    uint8_t                   c;
    bool                      seen;
    const enum zone_config_rc rc = setting_place(dev, &c);
    if (c == CONTROLLERS) {
        return rc;
    }
    if (is_kind(dev, BRIDGE_KIND_RECEIVER)) {
        return is ? ZONE_CONFIG_OK : ZONE_CONFIG_CONTROLLER;
    }
    const uint8_t zone = bridge_device_get(dev)->zone;
    const size_t  slot = slot_of(zone);
    if (is == controls(c)) {
        settle(c);
        if (!is && !(ours & bit(dev)) && (!system_controls_get(dev, &seen) || seen)) {
            controllers[c].flags |= OWED; /* only assumed until now, so never told */
            dirty = true;
        }
        return ZONE_CONFIG_OK;
    }
    const uint8_t flags = controllers[c].flags;
    if (is) {
        const uint8_t had = slot < BRIDGE_ZONES_MAX ? link_base(slot) : LINK_NONE;
        if (has_controller_in(zone, dev)) {
            return ZONE_CONFIG_HAS_THERMOSTAT; /* and that one controls */
        }
        if (circuits_left() <= 0) {
            return ZONE_CONFIG_CONTROLLERS_FULL;
        }
        if (controls_hot_water(dev)) {
            (void)zone_config_hot_water_control_set(BRIDGE_DEVICE_NONE);
        }
        controllers[c].flags = (uint8_t)((flags & ~(SET_MEASURES | OWED)) | SET_CONTROLS);
        circuit_keep(c);
        if (flags & OWED) {
            controller_tell(c); /* it has read nothing since, and may name zones it lost */
        }
        dirty = true;
        if (slot < BRIDGE_ZONES_MAX) {
            choose(slot, c); /* the zone is its own */
            others_let_go(slot, c, had);
            untold |= (uint16_t)(1u << slot);
        }
        controller_joined(c);
        return ZONE_CONFIG_OK;
    }
    const uint8_t next = link_after(c);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && zone_link(i) == c) {
            hand_over(i, next, c);
            untold |= (uint16_t)(members(r->zone) != 0 ? 1u << i : 0u);
        }
    }
    if (switches_hot_water(c)) {
        exchange_hot_water_drop();
        system_hot_water_none();
        hot_water_leaves();
    }
    controllers[c].flags = (uint8_t)((flags & ~SET_CONTROLS) | SET_MEASURES | NO_HOT | OWED);
    untold |= (uint16_t)(slot < BRIDGE_ZONES_MAX ? 1u << slot : 0u); /* its zone's tells it */
    if (question == c) {
        question_after(c);
    }
    placed_tell();
    dirty = true;
    return ZONE_CONFIG_OK;
}

uint8_t zone_config_device_needs_get(uint8_t dev) {
    uint8_t iid[8];
    begin();
    if (!snapshot_is_checked() || !live(dev, iid)) {
        return 0;
    }
    /* In no zone it has no document to wait for, so only here. */
    const bool no_place =
        bridge_device_get(dev)->zone == 0 && is_relay(dev) && place_of(dev) == CONTROLLERS;
    return (uint8_t)(waits(dev) | (no_place ? BRIDGE_DEVICE_NEEDS_PLACE : 0u));
}

/* The interfaces that drive a boiler (PROTOCOL.md, "The ids and what they select"). */
static bool is_interface(uint16_t id) {
    static const uint8_t ids[] = {1,  3,  4,  5,  6,   7,   9,   10,  11,  12,  20, 22,
                                  23, 24, 30, 31, 32,  40,  41,  42,  43,  44,  50, 60,
                                  61, 71, 80, 83, 100, 110, 111, 120, 121, 122, 123};
    return id < 256u && memchr(ids, (int)id, sizeof ids) != NULL;
}

enum zone_config_rc zone_config_interface_set(uint8_t dev, uint16_t id) {
    uint8_t             c;
    uint16_t            seen;
    enum zone_config_rc rc       = setting_place(dev, &c);
    const bool          measures = rc == ZONE_CONFIG_CONTROLLER && c < CONTROLLERS;
    if (rc != ZONE_CONFIG_OK && !measures) {
        return rc;
    }
    if (!is_interface(id) && !(measures && id == INTERFACE_NONE)
        && !(bridge_device_interface_get(dev, &seen) && seen == id)) {
        return ZONE_CONFIG_INVALID;
    }
    settle(c);
    if (controllers[c].interface != id) {
        /* Else it is what the device has already. */
        const bool first = controllers[c].interface == 0 && !(controllers[c].flags & NO_INTERFACE);
        controllers[c].interface = id;
        dirty                    = true;
        if (!first && !measures) {
            controller_edited(c);
        } else if (!first && (ours & bit(dev))) {
            due_add(dev);
        }
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_interface_get(uint8_t dev, uint16_t *id) {
    begin();
    const uint8_t c = place_of(dev);
    *id             = c < CONTROLLERS ? controllers[c].interface : 0u;
    return *id != 0;
}

enum zone_config_rc zone_config_water_max_set(uint8_t dev, uint8_t t) {
    uint8_t                   c, now;
    const enum zone_config_rc rc = setting_place(dev, &c);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (t != BRIDGE_WATER_MAX_NONE && (t < BRIDGE_WATER_MAX_C_MIN || t > BRIDGE_WATER_MAX_C_MAX)) {
        return ZONE_CONFIG_INVALID;
    }
    settle(c);
    const bool same        = zone_config_water_max_get(dev, &now) && now == t;
    controllers[c].water_c = t != BRIDGE_WATER_MAX_NONE ? t : WATER_NONE;
    dirty                  = true;
    if (!same) {
        controller_edited(c);
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_water_max_get(uint8_t dev, uint8_t *t) {
    begin();
    const uint8_t c = controller_of(dev);
    *t              = BRIDGE_WATER_MAX_NONE;
    if (c == CONTROLLERS || !water_is_known(c)) {
        return false;
    }
    if (has_water_max(c)) {
        *t = controllers[c].water_c;
    }
    return true;
}

/* --- The hot water ------------------------------------------------------------------ */
enum zone_config_rc zone_config_hot_water_set(uint8_t dev) {
    uint8_t             c  = CONTROLLERS;
    enum zone_config_rc rc = !snapshot_is_checked() ? ZONE_CONFIG_NO_NETWORK : ZONE_CONFIG_OK;
    if (dev != BRIDGE_DEVICE_NONE) {
        rc = called_place(dev, &c);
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
    if (c < CONTROLLERS && controls_hot_water(dev)) {
        (void)zone_config_hot_water_control_set(BRIDGE_DEVICE_NONE); /* it does both itself */
    }
    /* The first says what it does already, unless it was seen that it does not. */
    const bool tell_it = c < CONTROLLERS && (hot != HOT_NOT_SET || (controllers[c].flags & NO_HOT));
    hot                = want;
    dirty              = true;
    control_tell();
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
        settle(c);
        circuit_keep(c);
        if (tell_it) {
            controller_edited(c);
        }
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_hot_water_refuse(uint8_t dev, const struct coap_msg *m, uint32_t now_ms) {
    if (number_path(m, 'z', NULL) != EXCHANGE_HOT_WATER) {
        return false;
    }
    begin();
    if (hot != HOT_NONE) {
        return false;
    }
    /* One that is still to read its documents hears it anyway. One with documents of a server's
     * keeps them until the owner makes a change that concerns it: new ones could take the boiler
     * from a thermostat that was not seen to drive it yet. */
    const uint8_t c = place_of(dev);
    if (c < CONTROLLERS && (ours & bit(dev)) && !(due & bit(dev))
        && (!refused || now_ms - refused_ms >= ZONE_CONFIG_REFUSE_MS)) {
        refused    = true;
        refused_ms = now_ms;
        controller_edited(c);
    }
    return true;
}

bool zone_config_hot_water_get(uint8_t *dev) {
    begin();
    *dev = hot >= HOT_FIRST ? controller_dev((uint8_t)(hot - HOT_FIRST)) : BRIDGE_DEVICE_NONE;
    if (hot != HOT_NOT_SET) {
        return true;
    }
    for (uint8_t c = 0; c < CONTROLLERS; c++) {
        if (controls(c) && !(controllers[c].flags & NO_HOT)) {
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
        if (hot < HOT_FIRST || controller_of(dev) < CONTROLLERS || !is_thermostat(dev)) {
            return ZONE_CONFIG_INVALID;
        }
        if (needs_zone(dev)) {
            return ZONE_CONFIG_NEEDS_ZONE;
        }
        device_slot_id_get(dev, id);
    }
    if (memcmp(id, control, sizeof id) != 0) {
        const bool named = control_is_set() || dev != BRIDGE_DEVICE_NONE;
        control_tell(); /* the one before */
        memcpy(control, id, sizeof id);
        control_at = dev;
        control_tell();
        dirty = true;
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

enum zone_config_rc zone_config_hot_water_name_set(const char *name) {
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    memset(hot_name, 0, sizeof hot_name);
    memcpy(hot_name, name, strlen(name));
    dirty = true;
    return ZONE_CONFIG_OK;
}

const char *zone_config_hot_water_name_get(void) {
    return hot_name[0] != 0 ? hot_name : "Hot water";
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
    if (needs_zone(dev)) {
        return ZONE_CONFIG_NEEDS_ZONE;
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
#define SAVE_CONTROLLER 0x08u /* ... or to the one at the place in the three bits above, */
#define SAVE_PLACE      4u
#define SAVE_UNREAD     0x80u
/* and in the two above the length of its name, which has 6. An image that knows 8 places takes a
 * record with a higher one for damaged, as the name is too long. */
#define SAVE_NAME  0x3Fu
#define SAVE_ABOVE 6u
_Static_assert(CONTROLLERS <= 32u && BRIDGE_ZONE_NAME_MAX <= SAVE_NAME, "five bits, and six");

static uint8_t link_flags(uint8_t link) {
    if (link < CONTROLLERS) {
        return (uint8_t)(SAVE_CONTROLLER | (link & 7u) << SAVE_PLACE);
    }
    return link == LINK_NONE ? SAVE_NONE : 0u;
}

static uint8_t name_len_byte(uint8_t link, size_t nl) {
    return (uint8_t)(nl | (link < CONTROLLERS ? (unsigned)link >> 3 << SAVE_ABOVE : 0u));
}

/* z: a zone in the record. */
static uint8_t saved_link(const uint8_t *z) {
    return z[2] & SAVE_CONTROLLER
               ? (uint8_t)((z[2] >> SAVE_PLACE & 7u) | (unsigned)z[3] >> SAVE_ABOVE << 3)
           : z[2] & SAVE_NONE ? LINK_NONE
                              : LINK_AUTO;
}

static size_t saved_zone_len(const uint8_t *z) {
    return ZONE_CONFIG_SAVE_ZONE + (z[3] & SAVE_NAME);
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
    record[n++] = last_zone;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used) {
            continue;
        }
        size_t nl   = strlen(r->name);
        record[n++] = r->zone;
        record[n++] = r->measuring;
        record[n++] =
            (uint8_t)((untold >> i & 1u ? SAVE_UNTOLD : 0u) | (unread >> i & 1u ? SAVE_UNREAD : 0u)
                      | (here >> i & 1u ? SAVE_HERE : 0u) | link_flags(link_set[i]));
        record[n++] = name_len_byte(link_set[i], nl);
        memcpy(record + n, r->name, nl);
        n += nl;
    }
    if (hot_name[0] != 0) {
        const size_t nl = strlen(hot_name);
        memset(record + n, 0, SAVE_ZONE);
        record[n + 3u] = (uint8_t)nl;
        memcpy(record + n + SAVE_ZONE, hot_name, nl);
        n += SAVE_ZONE + nl;
    }
    snapshot_save(now_ms); /* the devices' zones: one without the other is wrong */
    (void)bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY, record, n, now_ms);
    uint8_t places = CONTROLLERS;
    while (places > ZONE_CONFIG_CONTROLLERS_MIN && !is_used((uint8_t)(places - 1u))) {
        places--;
    }
    n           = 0;
    record[n++] = ZONE_CONFIG_SAVE_VERSION;
    for (uint8_t c = 0; c < places; c++) {
        memcpy(record + n, controllers[c].iid, 8);
        n += 8u;
        record[n++] = (uint8_t)controllers[c].interface;
        record[n++] = (uint8_t)(controllers[c].interface >> 8);
        record[n++] = controllers[c].water_c;
        record[n++] = controllers[c].circuit;
        record[n++] = controllers[c].flags;
        record[n++] = controllers[c].at;
        record[n++] = controllers[c].kind;
    }
    (void)bridge_kvs_set(
        BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_CONTROLLERS_KEY, record, n, now_ms);
    if (question_unsaved) {
        question_unsaved = false;
        n                = 0;
        record[n++]      = ZONE_CONFIG_QUESTION_VERSION;
        record[n++]      = question;
        save_bits(&n, paired);
        record[n++] = (uint8_t)made;
        record[n++] = (uint8_t)(made >> 8);
        (void)bridge_kvs_set(
            BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY, record, n, now_ms);
    }
}

static bool saved_get(uint8_t key, size_t *len) {
    bool found = false;
    return bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK, key, record, sizeof record, len, &found)
           && found && *len <= sizeof record && *len != 0 && record[0] == ZONE_CONFIG_SAVE_VERSION;
}

/* After the controllers and the zones, as it names places of theirs. home: those were good. Without
 * a good one nothing is asked, as each zone still shows that it has no controller, and nobody
 * waits: the owner gives those devices their zones. One that is not taken is written over at the
 * next save, so that it is never read with the controllers of another set-up. */
static void question_load(bool home) {
    size_t     len   = 0;
    bool       found = false;
    const bool read  = bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK,
                                     ZONE_CONFIG_QUESTION_KEY,
                                     record,
                                     sizeof record,
                                     &len,
                                     &found)
                      && found;
    const bool whole =
        read && len == ZONE_CONFIG_QUESTION_LEN && record[0] == ZONE_CONFIG_QUESTION_VERSION;
    const bool good =
        home && (whole || (read && len == ZONE_CONFIG_QUESTION_LEN_1 && record[0] == 1u));
    question         = good && is_used(record[1]) ? record[1] : NO_QUESTION;
    question_unsaved = read && (!good || record[1] != question);
    if (!good || !whole) {
        return;
    }
    paired = saved_bits(2);
    made   = (uint16_t)(record[10] | record[11] << 8);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        made &= (uint16_t)(slot_zone[i] != 0 ? 0xFFFFu : ~(1u << i));
    }
}

/* Into controllers[]. False if they do not hold together. */
static bool controllers_load(void) {
    size_t len = 0;
    if (!saved_get(ZONE_CONFIG_CONTROLLERS_KEY, &len) || len > ZONE_CONFIG_CONTROLLERS_LEN
        || len < 1u + ZONE_CONFIG_CONTROLLERS_MIN * ZONE_CONFIG_CONTROLLER_LEN
        || (len - 1u) % ZONE_CONFIG_CONTROLLER_LEN != 0) {
        return false;
    }
    for (uint8_t c = 0; c < (len - 1u) / ZONE_CONFIG_CONTROLLER_LEN; c++) {
        const uint8_t *p = record + 1u + c * ZONE_CONFIG_CONTROLLER_LEN;
        if (all_are(p, 8, ID_NOT_SET)) {
            continue;
        }
        const uint8_t kind = p[14];
        if ((p[10] > WATER_SEEN_MAX_C && p[10] != WATER_NONE)
            || (kind != 0 && kind != BRIDGE_KIND_WALL && kind != BRIDGE_KIND_RECEIVER)
            || (p[13] >= BRIDGE_DEVICES_MAX && p[13] != BRIDGE_DEVICE_NONE)) {
            return false;
        }
        memcpy(controllers[c].iid, p, 8);
        controllers[c].interface = (uint16_t)(p[8] | p[9] << 8);
        controllers[c].water_c   = p[10];
        controllers[c].circuit   = p[11];
        controllers[c].flags     = p[12];
        controllers[c].at        = p[13];
        controllers[c].kind      = kind;
    }
    return true;
}

/* The zones' record holds together, in itself and with controllers[]. */
static bool saved_is_good(size_t len) {
    if (len < SAVE_HEAD || record[24] > BRIDGE_ZONE_NUMBER_MAX
        || record[17] >= HOT_FIRST + CONTROLLERS
        || (record[17] >= HOT_FIRST && !is_used((uint8_t)(record[17] - HOT_FIRST)))) {
        return false;
    }
    for (size_t at = SAVE_HEAD; at < len; at += saved_zone_len(record + at)) {
        if (len - at < SAVE_ZONE || record[at] > BRIDGE_ZONE_NUMBER_MAX
            || (record[at + 3u] & SAVE_NAME) == 0
            || (record[at + 3u] & SAVE_NAME) >= BRIDGE_ZONE_NAME_MAX
            || saved_zone_len(record + at) > len - at
            || (record[at + 3u] >> SAVE_ABOVE != 0 && !(record[at + 2u] & SAVE_CONTROLLER))) {
            return false;
        }
        const uint8_t link = saved_link(record + at);
        if (link < LINK_UNKNOWN && !is_used(link)) {
            return false;
        }
    }
    return true;
}

void zone_config_boot(void) {
    size_t len = 0;
    ours = due = served = fresh = own_read = 0;
    untold = unread = here = was_unknown = emptied = 0;
    memset(hot_name, 0, sizeof hot_name);
    memset(link_set, LINK_AUTO, sizeof link_set);
    memset(knows, BRIDGE_DEVICE_NONE, sizeof knows);
    memset(to_follow, 0, sizeof to_follow);
    memset(controllers, ID_NOT_SET, sizeof controllers);
    memset(control, ID_NOT_SET, sizeof control);
    hot              = HOT_NOT_SET;
    control_at       = BRIDGE_DEVICE_NONE;
    last_zone        = 0;
    others_n         = 0;
    question         = NO_QUESTION;
    paired           = 0;
    made             = 0;
    question_unsaved = false;
    memset(slot_zone, 0, sizeof slot_zone);
    memset(told, 0, sizeof told);
    tell_timed = looked = dirty = due_unsaved = refused = false;
    tell_next                                           = 0;
    /* All of it, or nothing. */
    if (!controllers_load() || !saved_get(ZONE_CONFIG_KEY, &len) || !saved_is_good(len)) {
        memset(controllers, ID_NOT_SET, sizeof controllers);
        question_load(false);
        return;
    }
    ours = saved_bits(1);
    due  = saved_bits(9);
    hot  = record[17];
    memcpy(control, record + 18, sizeof control);
    control_at = record[23];
    last_zone  = record[24];
    for (size_t at = SAVE_HEAD; at < len; at += saved_zone_len(record + at)) {
        char          name[BRIDGE_ZONE_NAME_MAX] = {0};
        const uint8_t zone = record[at], dev = record[at + 1u], flags = record[at + 2u];
        memcpy(name, record + at + SAVE_ZONE, record[at + 3u] & SAVE_NAME);
        if (zone == 0) {
            memcpy(hot_name, name, sizeof hot_name);
            continue;
        }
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
        unread |= flags & SAVE_UNREAD ? b : 0u;
        here |= flags & SAVE_HERE ? b : 0u;
        link_set[slot] = saved_link(record + at);
    }
    question_load(true); /* the last: it is read to where the zones' record was */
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
    if (!live(dev, iid)) {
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
    for (size_t k = 0; untold != 0 && k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r = bridge_zone_slot_get(k);
        if ((emptied >> k & 1u) && r->used && members(r->zone) == 0) {
            remove_empty(r->zone);
            continue;
        }
        if (!(untold >> k & 1u)
            || (r->used && members(r->zone) == 0 && zone_link(k) == LINK_UNKNOWN)) {
            continue;
        }
        untold &= (uint16_t) ~(1u << k);
        dirty = true;
        if (r->used) {
            edited(r->zone);
        }
    }
    emptied = 0;
}

/* A zone made here has a device and nobody who measures, as the board's list could not be read when
 * that was chosen. */
static void look_for_measuring(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && (here >> i & 1u) && r->measuring == BRIDGE_DEVICE_NONE
            && members(r->zone) != 0) {
            untold |= (uint16_t)(1u << i);
        }
    }
}

/* A zone that this bridge set up with no controller, as there was none, gets the home's first.
 * And one whose thermostat turns out to control the heating has that one, whatever was set. */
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

/* A wall thermostat or wireless receiver leaves its slot. Removed by its owner, its zones go on
 * by themselves, and no other takes its place in them. Else it is lost: they stay its own, and
 * it is to hear of what it missed. */
/* A receiver gives up its place: the thermostats do not take over by themselves. */
static void settle_beside(uint8_t c) {
    for (uint8_t i = 0; is_receiver(c) && i < CONTROLLERS; i++) {
        settle(i);
    }
}

static void controller_drop(uint8_t c, bool by_owner) {
    const uint8_t dev = controllers[c].at;
    uint16_t      own = 0, left = 0; /* left: with none, and not gone with this device */
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        own |= (uint16_t)(bridge_zone_slot_get(i)->used && zone_link(i) == c ? 1u << i : 0u);
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (own >> i & 1u) {
            hand_over(i, by_owner ? LINK_NONE : c, c);
            left |=
                (uint16_t)(by_owner && members(bridge_zone_slot_get(i)->zone) != 0 ? 1u << i : 0u);
        }
    }
    untold |= left;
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
        if (!controls(c) && (controllers[c].interface == INTERFACE_NONE || !may_hold_others(c))) {
            settle(c); /* else it was only assumed, and what it shows later counts */
        }
        controllers[c].at = BRIDGE_DEVICE_NONE;
        return;
    }
    if (switches_hot_water(c)) {
        hot_water_leaves();
    }
    settle_beside(c);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        link_set[i] = link_set[i] == c ? LINK_NONE : link_set[i];
    }
    memset(&controllers[c], ID_NOT_SET, sizeof controllers[c]);
    if (left != 0 || question == c) { /* else what was answered before would be asked again */
        question_after(c);
    }
}

void zone_config_device_drop(uint8_t dev, bool by_owner) {
    const uint8_t zone    = bridge_device_get(dev)->zone;
    uint16_t      unknown = 0;
    slots_check();
    paired_set(paired & ~bit(dev));
    forget_measuring(dev);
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
        if (!r->used || r->zone != zone) {
            continue;
        }
        if (by_owner && r->measuring == dev) {
            measuring_choose(r->zone, elect(r->zone));
        }
        /* Not at once, though its own documents may be this bridge's: a controller's can be
         * so alone in its zone. */
        const bool last = members(zone) == (in_zone(dev, zone) ? 1u : 0u);
        if (by_owner || (ours & bit(dev)) || any_ours(zone) || last) {
            untold |= (uint16_t)(1u << k);
            dirty = true;
        }
        emptied |= (uint16_t)(by_owner && last ? 1u << k : 0u);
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
        if (dev == BRIDGE_DEVICE_NONE || (ours & bit(dev))) {
            continue;
        }
        if (!controls(c)) { /* it is to read its zone's documents, in place of a controller's */
            if (bridge_device_get(dev)->zone != 0 && (controllers[c].flags & OWED)) {
                edited(bridge_device_get(dev)->zone);
            }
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
        look_for_measuring();
        look_for_gone();
        look_for_controllers();
        look_for_paired();
        placed_tell();
        if (question < CONTROLLERS && zones_for(question) == 0) {
            question_set(NO_QUESTION); /* one set to none later is no reason to ask again */
        }
    }
    if (dirty) {
        dirty = false;
        save(now_ms);
    }
    if (due == 0 && due_unsaved) {
        save(now_ms);
    }
    if (due == 0 || (tell_timed && now_ms - tell_ms < ZONE_CONFIG_TELL_MS)
        || (looked && now_ms - look_ms < 1000u)) {
        return;
    }
    looked  = true;
    look_ms = now_ms;
    /* The controllers first: a zone that one no longer heats must not leave it with the
     * zone's last call for heat. */
    for (uint8_t c = CONTROLLERS; c-- > 0;) {
        const uint8_t dev = controller_dev(c);
        if (dev != BRIDGE_DEVICE_NONE && (due & bit(dev)) && told[dev] == 0 && waits(dev) == 0) {
            tell_next = dev;
        }
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t dev = (uint8_t)((tell_next + i) % BRIDGE_DEVICES_MAX);
        if (!(due & bit(dev)) || told[dev] >= ZONE_CONFIG_TELL_MAX || waits(dev) != 0) {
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
