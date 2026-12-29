/* Host test for bridge/coordinator/zone_config.c: a home changed at random. Edits by the owner,
 * devices that are lost, come back, are reset or removed, and restarts, in any order. After each
 * step this must hold: a change is refused only as it is not valid, never as something is not known
 * yet, and a controller that heats a zone which is not its own any more is to hear of it, once
 * nothing is missing for it. And once all is known and read, every device has what
 * was set and nothing is left.
 *
 * A device that has paired with this bridge gets a zone by itself, or waits, and no other does. In
 * some of the homes there are so many other zones that a controller can have its ten, or the home
 * all it can.
 *
 * It prints the seed and the steps of a run that fails. That run alone: test_zone_random <seed> 1
 */
#define ZONE_CONFIG_MAIN zone_config_main
int zone_config_main(void);
#include "test_zone_config.c"

#include <stdarg.h>
#include <stdlib.h>

typedef unsigned __int128 zone_bits; /* one for each zone number */

#define SEEDS   600u /* some seconds */
#define STEPS   30u
#define DEVICES 8u /* 1 to 3 valves and a sensor, 4 and 5 receivers, 6 and 7 wall thermostats */
#define FIRST_CONTROLLER 4u
#define FIRST_WALL       6u
#define FIRST_MORE       20u /* valves that nothing happens to, each alone in its zone */

static const char *const serials[DEVICES] = {
    NULL,           "VA1234567891", "VA1234567892", "SU1234567893",
    "BP1234567894", "BP1234567895", "RU1234567896", "RU1234567897"};

/* What each device is in truth, as against what the bridge knows. */
static struct {
    bool     here, known, removed; /* known: it was in the home at some time */
    bool     holds;                /* it has a document, whose ETag is tag */
    bool     read_ours;
    uint8_t  tag[8];
    uint8_t   measures; /* the zone that its document says it measures, else 0 */
    bool     says_no;  /* a thermostat whose owner said that it controls nothing */
    zone_bits heats;    /* the zones in the document it has, a bit for each number */
    uint16_t interface; /* of a thermostat, in its store: 0 none */
    uint8_t  water;    /* the highest water temperature that the owner set, plus 1: 0 not set */
    bool      paired;   /* and has had no zone since */
} devices[DEVICES];
static unsigned  more_n;
static bool     controls(uint8_t d);
static void     holds_true(bool ok, const char *what, unsigned dev, uint8_t zone);
static zone_bits told_zones; /* zones whose devices have a document of this bridge's */
static uint32_t now_ms;
static int      link_now(uint8_t zone);
static uint64_t seed, state;
static char     steps[4096];
static size_t   steps_len;

static uint32_t any(uint32_t n) { /* xorshift64 */
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 11) % n;
}

__attribute__((format(printf, 1, 2))) static void step(const char *f, ...) {
    va_list a;
    va_start(a, f);
    const int n = vsnprintf(steps + steps_len, sizeof steps - steps_len, f, a);
    va_end(a);
    steps_len += n > 0 && (size_t)n < sizeof steps - steps_len ? (size_t)n : 0u;
}

static void holds_true(bool ok, const char *what, unsigned dev, uint8_t zone) {
    t_checks++;
    if (!ok) {
        t_failed++;
        printf("FAIL seed %llu: %s, device %u, zone %u\n  %s\n",
               (unsigned long long)seed,
               what,
               dev,
               zone,
               steps);
    }
}

static bool in_use(uint8_t zone) {
    for (unsigned d = 1; d < DEVICES; d++) {
        if (devices[d].here && bridge_device_get((uint8_t)d)->zone == zone) {
            return true;
        }
    }
    return false;
}

/* The zone of a device that its owner moved or removed goes when nobody is left there. */
static void check_emptied(uint8_t zone) {
    bool left = false;
    for (uint8_t d = 1; d < BRIDGE_DEVICES_MAX; d++) {
        left = left || bridge_device_get(d)->zone == zone;
    }
    if (zone != 0 && !left) {
        holds_true(bridge_zone_get(zone) == NULL, "an empty zone is left", 0, zone);
        told_zones &= ~((zone_bits)1 << zone);
    }
}

static void ports(void) {
    port_gone = ~(uint64_t)0;
    for (unsigned d = 1; d < DEVICES; d++) {
        port_gone &= ~((uint64_t)devices[d].here << d);
    }
    for (unsigned i = 0; i < more_n; i++) {
        port_gone &= ~((uint64_t)1 << (FIRST_MORE + i));
    }
}

static unsigned zones_n(void) {
    unsigned n = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        n += bridge_zone_slot_get(i)->used;
    }
    return n;
}

static unsigned called_by(int dev) {
    unsigned n = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        n += bridge_zone_slot_get(i)->used && link_now(bridge_zone_slot_get(i)->zone) == dev;
    }
    return n;
}

static bool is_name(const char *name, uint8_t but) {
    size_t i = 0;
    while (i < BRIDGE_ZONES_MAX
           && !(bridge_zone_slot_get(i)->used && bridge_zone_slot_get(i)->zone != but
                && strcmp(bridge_zone_slot_get(i)->name, name) == 0)) {
        i++;
    }
    return i < BRIDGE_ZONES_MAX;
}

/* "Zone <n>" and no other's name, with every number from as many as there are now up to it taken.
 * The last holds for each of several of one pass too: theirs counted fewer. */
static bool is_new_name(uint8_t zone) {
    char     name[BRIDGE_ZONE_NAME_MAX];
    unsigned n = 0;
    if (sscanf(bridge_zone_get(zone)->name, "Zone %u", &n) != 1) {
        return false;
    }
    snprintf(name, sizeof name, "Zone %u", n);
    bool ok = strcmp(bridge_zone_get(zone)->name, name) == 0 && !is_name(name, zone);
    for (unsigned k = zones_n(); k < n; k++) {
        snprintf(name, sizeof name, "Zone %u", k);
        ok = ok && is_name(name, zone);
    }
    return ok;
}

/* A pass makes a zone for those that paired and wait, and for no other. */
static void pass_checked(void) {
    uint8_t was[DEVICES];
    for (uint8_t d = 1; d < DEVICES; d++) {
        was[d]            = bridge_device_get(d)->zone;
        devices[d].paired = devices[d].paired && devices[d].here && was[d] == 0;
        holds_true(devices[d].paired || zone_config_device_wait_get(d) == BRIDGE_WAIT_NONE,
                   "it waits, and has a zone or did not pair",
                   d,
                   was[d]);
    }
    zone_config_poll(now_ms);
    for (uint8_t d = 1; d < DEVICES; d++) {
        const uint8_t          z   = bridge_device_get(d)->zone;
        const enum bridge_wait why = zone_config_device_wait_get(d);
        holds_true(z == 0 || why == BRIDGE_WAIT_NONE, "it waits and has a zone", d, z);
        if (z != 0 && was[d] == 0) {
            const int  link = link_now(z);
            const bool own  = controls(d);
            step("own(%u,%u) ", d, z);
            holds_true(
                devices[d].paired && zone_config_is_new(z), "a zone that nobody asked for", d, z);
            holds_true(is_new_name(z), "not the name of a new zone", d, z);
            holds_true(own ? link == d
                           : link <= 0 || controls((uint8_t)link) || !devices[link].here,
                       "another's zone",
                       d,
                       z);
            holds_true(own || link <= 0 || called_by(link) <= 10u, "an eleventh by itself", d, z);
        } else if (devices[d].paired && z == 0) {
            const bool receiver = d >= FIRST_CONTROLLER && d < FIRST_WALL;
            const bool known    = bridge_device_get(d)->kind != BRIDGE_KIND_NONE;
            holds_true(
                (why == BRIDGE_WAIT_NONE) == (receiver && known), "it waits for nothing", d, 0);
            holds_true((why == BRIDGE_WAIT_NOT_KNOWN) == !known, "it is not known why", d, 0);
            holds_true((why == BRIDGE_WAIT_NO_ZONE)
                           == (known && !receiver && zones_n() == BRIDGE_ZONES_MAX),
                       "zones are free, or not",
                       d,
                       0);
            bool full = false;
            for (uint8_t c = FIRST_CONTROLLER; c < DEVICES; c++) {
                full = full || called_by(c) >= 10u;
            }
            /* One that is lost has its zones too, and cannot be asked for here. */
            bool lost = false;
            for (uint8_t c = FIRST_CONTROLLER; c < DEVICES; c++) {
                lost = lost || (devices[c].known && !devices[c].here && !devices[c].removed);
            }
            holds_true(why != BRIDGE_WAIT_CONTROLLER_FULL || full || lost, "it is not full", d, 0);
            step("waits(%u,%u) ", d, (unsigned)why);
        }
    }
}

static void passes(unsigned n) {
    while (n--) {
        now_ms += 1000u;
        pass_checked();
        snapshot_poll(now_ms);
    }
}

/* It asks for its own document, and for those that this one names. */
static void reads_all(uint8_t d) {
    char       p[40];
    const bool controller = d >= FIRST_CONTROLLER;
    if (!devices[d].here) {
        return;
    }
    snprintf(p, sizeof p, "d/%s/config", serials[d]);
    if (!read_doc(d, p, devices[d].holds ? devices[d].tag : NULL)) {
        return;
    }
    if (doc_len != 0) {
        devices[d].holds = devices[d].read_ours = true;
        memcpy(devices[d].tag, etag, sizeof etag);
        devices[d].heats = devices[d].measures = 0;
        const uint8_t *id;
        size_t         idl;
        uint16_t       interface = 0;
        if (tlv_find(doc, doc_len, 0x015D, &id, &idl) && idl == 2u) {
            interface = (uint16_t)(id[0] << 8 | id[1]);
        }
        /* Another, or none, and it would rewrite its firmware. */
        holds_true(d < FIRST_WALL || devices[d].interface == 0 || devices[d].interface == interface,
                   "it loses its interface", d, 0);
        devices[d].interface = interface;
        for (size_t i = 0; i + 5u <= doc_len; i += 3u + doc[i + 2u]) {
            if (doc[i] == 0x01 && doc[i + 1u] == 0x5E && doc[i + 4u] != 0) {
                devices[d].heats |= controller && controls(d) ? (zone_bits)1 << doc[i + 4u] : 0u;
                holds_true(d < FIRST_WALL || controls(d) || doc[i + 3u] == 0x09 || doc[i + 3u] == 0x03,
                           "a role of another kind", d, doc[i + 4u]);
                devices[d].measures = doc[i + 3u] & 8u ? doc[i + 4u] : devices[d].measures;
            }
        }
        told_zones |= controller ? 0u : (zone_bits)1 << bridge_device_get(d)->zone;
        step("reads(%u) ", d);
    }
    /* The hot water's for all: only those that have to do with it get it. */
    const zone_bits zones =
        1u
        | (controller && controls(d) ? devices[d].heats
                                     : (zone_bits)1 << bridge_device_get(d)->zone);
    uint32_t       home  = 0;
    (void)system_home_get(&home);
    for (unsigned z = 0; z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
        if (zones >> z & 1u) {
            snprintf(p, sizeof p, "h/%u/z/%u/config", (unsigned)home, z);
            (void)read_doc(d, p, NULL);
        }
    }
    for (unsigned n = 1; controller && n < DEVICES; n++) {
        snprintf(p, sizeof p, "h/%u/c/%u/config", (unsigned)home, n);
        (void)read_doc(d, p, NULL);
    }
}

static void reports(uint8_t d) { /* its interface, and its water */
    struct msg m = {0};
    char       p[32];
    if (any(2)) {
        number(d, 0x03, "h/7/hvac/codes", 0x015D, d >= FIRST_WALL ? 71 : 112);
    }
    if (any(2)) {
        snprintf(p, sizeof p, "h/7/c/%u/config", d - 3u);
        tlv(&m, 0x2040, 4800, 2);
        device_document(d, p, &m);
    }
}

static void comes(uint8_t d) {
    const bool blank = !devices[d].holds || devices[d].removed || any(3) == 0;
    devices[d].here = devices[d].known = true;
    devices[d].removed                 = false;
    ports();
    if (blank) {
        devices[d].holds = false;
        devices[d].heats = devices[d].measures = 0;
        devices[d].interface = 0;
        if (any(3)) { /* else it comes from a network that was taken over */
            zone_config_device_paired(d);
            devices[d].paired = true;
            step("pairs(%u) ", d);
            if (any(3) == 0) {
                passes(1u + any(2)); /* and has said nothing yet */
            }
        }
        is_new(d, serials[d]);
    } else {
        devices[d].interface = devices[d].interface == 0 && !devices[d].read_ours ? 71 : devices[d].interface;
        is_a(d, serials[d]);
    }
    if ((d < FIRST_CONTROLLER || d >= FIRST_WALL) && (blank || any(3))) {
        system_offset_set(d, 0);
    }
    if (blank && d >= FIRST_CONTROLLER && d < FIRST_WALL) {
        reports(d);
    }
    /* A valve goes on saying that it measures its old zone, by the document that it holds. */
    if (!blank && d < FIRST_CONTROLLER && devices[d].measures != 0 && any(2)) {
        char     p[32];
        uint32_t home = 7;
        (void)system_home_get(&home);
        snprintf(p, sizeof p, "h/%u/z/%u/act", (unsigned)home, devices[d].measures);
        acts(d, p, 1);
        step("says(%u) ", devices[d].measures);
    }
    step("%s(%u) ", blank ? "new" : "back", d);
}

static void restarts(void) {
    passes(1); /* restart() has one that nobody looks at */
    restart();
    now_ms = 200000;
    ports();
    for (uint8_t d = 1; d < DEVICES; d++) {
        if (devices[d].here) {
            is_a(d, serials[d]);
        }
    }
    for (unsigned i = 0; i < more_n; i++) {
        char serial[16];
        snprintf(serial, sizeof serial, "VA12345678%02u", FIRST_MORE + i);
        is_a((uint8_t)(FIRST_MORE + i), serial);
    }
    step("restart ");
}

/* A home of three devices, that a server may have run with one receiver, seen or not. */
static void home(void) {
    memset(devices, 0, sizeof devices);
    told_zones = 0;
    now_ms     = 0;
    steps_len  = 0;
    steps[0]   = 0;
    relayed    = true;
    more_n     = 0;
    start();
    for (unsigned d = 1; d < 4u; d++) {
        devices[d].here = devices[d].known = true;
    }
    const uint32_t server = any(4);
    for (uint8_t d = 1; d < 3u; d++) {
        if (server == 0 || any(2)) { /* else it is still to be learned */
            system_offset_set(d, 0);
        }
    }
    step("server %u ", (unsigned)server);
    if (server != 0) {
        system_home_read("7");
        cloud_zone_write(1, 2, 0);
        cloud_zone_write(2, 3, 0);
        devices[1].holds = devices[2].holds = devices[3].holds = true;
        is_a(1, serials[1]);
        is_a(2, serials[2]);
        devices[1].measures = 2;
        devices[2].measures = 3;
        devices[4].here = devices[4].known = devices[4].holds = true;
        devices[4].heats                                      = server == 1u ? 1u << 2 : 3u << 2;
        ports();
        is_a(4, serials[4]);
        if (server != 3u || any(2)) {
            static const uint8_t zones[] = {0x02, 2, 0x02, 3};
            source_document(4, zones, server == 1u ? 2u : 4u);
            step("seen(4) ");
        }
        reports(4);
        if (any(3)) { /* and a thermostat in a zone */
            const uint8_t z = (uint8_t)(2u + any(2));
            devices[6].here = devices[6].known = devices[6].holds = true;
            devices[6].interface                                  = 71;
            ports();
            is_a(6, serials[6]);
            if (any(2)) {
                system_offset_set(6, 0);
            }
            cloud_zone_write(6, z, 0);
            devices[6].measures = bridge_zone_get(z)->measuring == 6 ? z : 0;
            step("in %u ", z);
        }
    } else if (any(2)) {
        comes(4);
    }
    passes(2);
    if (any(3) == 0) { /* many zones: a controller has nearly ten, or the home nearly all */
        more_n = any(2) ? 8u : 13u;
        ports();
        for (unsigned i = 0; i < more_n; i++) {
            char    serial[16];
            uint8_t z = 0;
            snprintf(serial, sizeof serial, "VA12345678%02u", FIRST_MORE + i);
            is_new((uint8_t)(FIRST_MORE + i), serial);
            system_offset_set((uint8_t)(FIRST_MORE + i), 0);
            holds_true(zone_config_create("More", (uint8_t)(FIRST_MORE + i), &z) == ZONE_CONFIG_OK,
                       "more",
                       FIRST_MORE + i,
                       z);
        }
        step("more ");
        passes(1);
    }
}

static int link_now(uint8_t zone) { /* its controller, 0 for none, below 0 if not known */
    uint8_t                   dev;
    const enum zone_config_rc rc = zone_config_controller_get(zone, &dev);
    return rc != ZONE_CONFIG_OK ? -(int)rc : dev == BRIDGE_DEVICE_NONE ? 0 : dev;
}

static bool controls(uint8_t d) {
    bool is = false;
    return zone_config_controls_get(d, &is) == ZONE_CONFIG_OK && is;
}

static void check_heat(bool settled) {
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        if (!devices[d].known || devices[d].removed) {
            continue;
        }
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *z = bridge_zone_slot_get(i);
            if (!z->used || !in_use(z->zone)) {
                continue;
            }
            const int  link  = link_now(z->zone);
            const bool heats = devices[d].heats >> z->zone & 1u;
            /* One in no zone has no document to hear it by, and one that is only taken to control
             * nothing is left to its server until its owner says so. */
            const bool hears = controls(d) || (bridge_device_get(d)->zone != 0 && devices[d].says_no);
            if (heats && devices[d].here && hears && link >= 0 && link != d
                && (settled || link == 0 || told_zones >> z->zone & 1u)) {
                holds_true(bridge_device_is_due(d),
                           "it goes on heating and is not to hear", d, z->zone);
            }
            if (settled && devices[d].here && link == d) {
                holds_true(
                    heats || bridge_device_is_due(d), "it does not heat its zone", d, z->zone);
                const uint8_t m = z->measuring;
                holds_true(bridge_device_is_due(d) || m >= DEVICES || !devices[m].here
                               || devices[m].measures == z->zone,
                           "it asks a device that does not measure there", d, z->zone);
            }
        }
        for (uint8_t z = 1; settled && devices[d].here && controls(d) && z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
            holds_true(!(devices[d].heats >> z & 1u) || bridge_zone_get(z) != NULL
                           || bridge_device_is_due(d),
                       "it heats a zone that is gone and is not to hear",
                       d,
                       z);
        }
        uint8_t water = 0;
        if (devices[d].here && controls(d) && devices[d].water != 0) {
            holds_true(zone_config_water_max_get(d, &water) && water + 1u == devices[d].water,
                       "the owner's water limit is lost", d, 0);
        }
        bool seen = false;
        if (d >= FIRST_WALL && devices[d].here && devices[d].says_no && !controls(d)
            && bridge_device_get(d)->zone != 0 && !devices[d].read_ours
            && (!system_controls_get(d, &seen) || seen)) {
            holds_true(bridge_device_is_due(d), "it is not told that it controls nothing", d, 0);
        }
        if (settled && devices[d].here && zone_config_device_needs_get(d) == 0) {
            holds_true(!bridge_device_is_due(d), "it has read all and is still to hear", d, 0);
        }
    }
}

static bool is_thermostat_or_sensor(uint8_t d) {
    return d == 3u || d >= FIRST_WALL;
}
static bool has_other_thermostat(uint8_t zone, uint8_t but) {
    bool has = false;
    for (uint8_t d = 1; d < DEVICES; d++) {
        has = has
              || (d != but && is_thermostat_or_sensor(d) && devices[d].here
                  && bridge_device_get(d)->zone == zone);
    }
    return has;
}

static void changes(void) {
    uint8_t       zones[BRIDGE_ZONES_MAX], n = 0;
    const uint8_t d = (uint8_t)(1u + any(DEVICES - 1u));
    const uint8_t c = (uint8_t)(FIRST_CONTROLLER + any(DEVICES - FIRST_CONTROLLER));
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (bridge_zone_slot_get(i)->used) {
            zones[n++] = bridge_zone_slot_get(i)->zone;
        }
    }
    uint8_t z = n != 0 ? zones[any(n)] : 0;
    switch (any(22)) {
    case 0:
    case 1: {
        const uint8_t to = any(4) ? c : BRIDGE_DEVICE_NONE;
        if (z != 0 && zone_config_controller_set(z, to) == ZONE_CONFIG_OK) {
            step("controller(%u,%u) ", z, to);
        }
        break;
    }
    case 2:
    case 3:
    case 4:
        if (z != 0) {
            const uint8_t             was  = bridge_device_get(d)->zone;
            const int                 link = was != 0 ? link_now(was) : 0;
            const enum zone_config_rc rc   = zone_config_device_set(d, z);
            holds_true(rc == ZONE_CONFIG_OK || rc == ZONE_CONFIG_NO_DEVICE
                           || rc == ZONE_CONFIG_NOT_FOR_ZONE || rc == ZONE_CONFIG_HAS_THERMOSTAT,
                       "a valid move is refused", d, z);
            holds_true(rc != ZONE_CONFIG_HAS_THERMOSTAT
                           || (is_thermostat_or_sensor(d) && has_other_thermostat(z, d)),
                       "refused beside no other thermostat", d, z);
            holds_true(rc != ZONE_CONFIG_OK || was == z || !is_thermostat_or_sensor(d)
                           || !has_other_thermostat(z, d),
                       "a second thermostat", d, z);
            if (rc == ZONE_CONFIG_OK) {
                holds_true(bridge_device_get(d)->zone == z, "it was not saved", d, z);
                step("put(%u,%u) ", d, z);
                holds_true(was == z || link <= 0 || bridge_device_is_due((uint8_t)link),
                           "its controller is not to hear that it left", d, was);
                if (was != z) {
                    check_emptied(was);
                }
            }
        }
        break;
    case 20:
    case 21:
        z = bridge_device_get(d)->zone; /* of its own zone, else it is refused */
        if (z != 0 && devices[d].here) {
            const enum zone_config_rc rc = zone_config_measuring_set(z, d);
            holds_true(rc == ZONE_CONFIG_OK, "a valid choice is refused", d, z);
            if (rc == ZONE_CONFIG_OK) {
                step("measures(%u,%u) ", d, z);
            }
        }
        break;
    case 5:
    {
        const uint8_t             was = bridge_device_get(d)->zone;
        const bool                full = zones_n() == BRIDGE_ZONES_MAX;
        const enum zone_config_rc rc   = zone_config_create("New", d, &z);
        holds_true(rc
                       == (!devices[d].here                          ? ZONE_CONFIG_NO_DEVICE
                           : d >= FIRST_CONTROLLER && d < FIRST_WALL ? ZONE_CONFIG_NOT_FOR_ZONE
                           : full                                    ? ZONE_CONFIG_FULL
                                                                     : ZONE_CONFIG_OK),
                   "a zone for it",
                   d,
                   z);
        if (rc == ZONE_CONFIG_OK) {
            step("create(%u,%u) ", d, z);
            holds_true(bridge_device_get(d)->zone == z && z != was, "it is not there", d, z);
            check_emptied(was);
        }
    }
        break;
    case 6:
        if (z != 0 && zone_config_delete(z) == ZONE_CONFIG_OK) {
            told_zones &= ~((zone_bits)1 << z);
            step("delete(%u) ", z);
        }
        break;
    case 7: {
        const bool is = any(4) != 0;
        const enum zone_config_rc rc = zone_config_controls_set(c, is);
        holds_true(rc == ZONE_CONFIG_OK || rc == ZONE_CONFIG_NO_DEVICE
                       || (rc == ZONE_CONFIG_CONTROLLER && c < FIRST_WALL && !is)
                       || (rc == ZONE_CONFIG_HAS_THERMOSTAT && is)
                       || (rc == ZONE_CONFIG_NEEDS_ZONE && c >= FIRST_WALL
                           && bridge_device_get(c)->zone == 0),
                   "a valid answer is refused", c, 0);
        if (rc == ZONE_CONFIG_OK) {
            devices[c].says_no = !is;
            step("controls(%u,%d) ", c, is);
        }
        break;
    }
    case 8:
        (void)zone_config_interface_set(c, 71);
        const uint8_t water = any(3) ? (uint8_t)(40u + any(10)) : BRIDGE_WATER_MAX_NONE;
        if (zone_config_water_max_set(c, water) == ZONE_CONFIG_OK) {
            devices[c].water = (uint8_t)(water + 1u);
            step("water(%u) ", c);
        }
        break;
    case 9:
        if (zone_config_hot_water_set(any(2) ? c : BRIDGE_DEVICE_NONE) == ZONE_CONFIG_OK) {
            step("hot ");
        }
        if (zone_config_hot_water_control_set(any(4) ? d : BRIDGE_DEVICE_NONE) == ZONE_CONFIG_OK) {
            step("hot from(%u) ", zone_config_hot_water_control_get());
        }
        break;
    case 10:
        if (devices[c].here && c >= FIRST_WALL && devices[c].interface != 0) {
            number(c, 0x03, "h/7/hvac/codes", 0x015D, devices[c].interface);
            if (any(2) && !devices[c].read_ours) { /* a server had it control the heating */
                number(c, 0x03, "h/7/c/3/act", 0x40A0, 0);
            }
            step("shows(%u) ", c);
        }
        break;
    case 11:
        if (devices[d].here && any(2)) {
            passes(1);
            devices[d].here = false;
            leaves(d, false);
            step("lost(%u) ", d);
        }
        break;
    case 12:
        if (devices[c].here && any(3) == 0) {
            passes(1);
            devices[c].here    = false;
            devices[c].removed = true;
            devices[c].says_no = false;
            devices[c].water   = 0;
            devices[c].heats   = 0;
            const uint8_t was  = bridge_device_get(c)->zone;
            leaves(c, true);
            passes(2);
            step("remove(%u) ", c);
            check_emptied(was);
        }
        break;
    case 13:
    case 14:
        if (!devices[d].here) {
            comes(d);
        }
        break;
    case 15:
        restarts();
        break;
    case 16:
    case 17:
    case 18:
        reads_all(d);
        break;
    default:
        if (devices[c].here && any(6) == 0) {
            char p[40];
            snprintf(p, sizeof p, "d/%s/config", serials[c]);
            devices[c].holds = false;
            devices[c].heats = 0;
            devices[c].interface = 0;
            if (any(2)) { /* and pairs again: a zone that it has stays its own */
                const uint8_t was = bridge_device_get(c)->zone;
                zone_config_device_paired(c);
                devices[c].paired = was == 0;
                passes(1);
                holds_true(
                    was == 0 || bridge_device_get(c)->zone == was, "it lost its zone", c, was);
            }
            is_new(c, serials[c]);
            step("reset(%u) ", c);
        } else {
            passes(1u + any(5));
        }
    }
    if (any(2)) {
        passes(1);
    }
}

/* The owner answers what is asked, and every device reads. */
static void settles(void) {
    step("| settles ");
    for (uint8_t d = 1; d < DEVICES; d++) { /* each in a zone, before its settings */
        uint8_t z = 0;
        if (devices[d].here && bridge_device_get(d)->zone == 0) {
            (void)zone_config_create("Its own", d, &z);
        }
    }
    for (unsigned r = 0; r < 4u; r++) {
        for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
            if (devices[d].here) {
                (void)zone_config_interface_set(d, 71);
                const uint8_t water = r % 2u ? 50u : BRIDGE_WATER_MAX_NONE;
                if (zone_config_water_max_set(d, water) == ZONE_CONFIG_OK) {
                    devices[d].water = (uint8_t)(water + 1u);
                }
            }
        }
        for (uint8_t d = 1; d < DEVICES; d++) { /* it tells its offset */
            char p[40];
            snprintf(p, sizeof p, "d/%s/sen", serials[d]);
            for (unsigned i = 0; devices[d].here && i < 3u; i++) {
                reads(d, p, 2000, 2000);
            }
        }
        (void)zone_config_hot_water_set(BRIDGE_DEVICE_NONE);
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *z = bridge_zone_slot_get(i);
            if (z->used && in_use(z->zone)
                && link_now(z->zone) == -(int)ZONE_CONFIG_CONTROLLER_NOT_KNOWN) {
                (void)zone_config_controller_set(z->zone, BRIDGE_DEVICE_NONE);
            }
            for (uint8_t d = 1; z->used && d < DEVICES; d++) {
                const bool lost = z->measuring >= DEVICES || !devices[z->measuring].here;
                if (devices[d].here && (z->measuring == d || lost)) {
                    (void)zone_config_measuring_set(z->zone, d);
                }
            }
        }
        passes(3);
        for (unsigned t = 0; t < 3u; t++) {
            for (uint8_t d = 1; d < DEVICES; d++) {
                reads_all(d);
            }
        }
        passes(3);
    }
}

/* All is known: nobody waits. */
static void check_told(void) {
    for (uint8_t d = 1; d < DEVICES; d++) {
        const uint8_t z = bridge_device_get(d)->zone;
        if (devices[d].here && z != 0) {
            const uint8_t needs = zone_config_device_needs_get(d);
            step("[%u needs %02x] ", d, needs);
            holds_true(!bridge_device_is_due(d), "it never read the change", d, z);
        }
    }
}

/* Every controller has read all that it is to: each heats its own zones and no other. */
static void check_own_zones(void) {
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *z = bridge_zone_slot_get(i);
            if (z->used && in_use(z->zone) && devices[d].here && controls(d) && devices[d].read_ours
                && !bridge_device_is_due(d) && link_now(z->zone) >= 0) {
                holds_true(!(devices[d].heats >> z->zone & 1u) || link_now(z->zone) == d,
                           "it heats another's zone",
                           d,
                           z->zone);
            }
        }
    }
}

/* --- A home that a server ran, half known ----------------------------------------- */
#define HALF_RECEIVER 4u
#define HALF_OLD      10u /* valves of the server's, some silent */
#define HALF_NEW      30u /* valves that pair with this bridge */
#define HALF_N        6u
static struct {
    uint8_t zone;                       /* the one it is in in truth */
    bool    here, spoke, named, paired; /* spoke: said what it is; named: and its zone */
} old_one[HALF_N], new_one[HALF_N];

static void half_serial(char to[20], uint8_t slot) {
    snprintf(to, 20, "VA12345678%02u", slot % 100u);
}

static void half_ports(void) {
    port_gone = ~((uint64_t)1 << HALF_RECEIVER);
    for (unsigned i = 0; i < HALF_N; i++) {
        port_gone &= ~((uint64_t)old_one[i].here << (HALF_OLD + i));
        port_gone &= ~((uint64_t)new_one[i].here << (HALF_NEW + i));
    }
}

static void half_speaks(unsigned i, bool names) {
    const uint8_t slot = (uint8_t)(HALF_OLD + i);
    char          serial[20], p[24];
    if (!old_one[i].here) {
        return;
    }
    half_serial(serial, slot);
    is_a(slot, serial);
    system_offset_set(slot, 0);
    old_one[i].spoke = true;
    if (names) {
        const struct bridge_zone *z = bridge_zone_get(old_one[i].zone);
        holds_true(z == NULL || !zone_config_is_new(z->zone),
                   "it comes into a zone made for another",
                   slot,
                   old_one[i].zone);
        snprintf(p, sizeof p, "h/7/z/%u/act", old_one[i].zone);
        acts(slot, p, 1);
        old_one[i].named = true;
    }
    step(names ? "names(%u,%u) " : "speaks(%u) ", slot, old_one[i].zone);
}

static void half_new(unsigned i) {
    char          serial[20];
    const uint8_t slot = (uint8_t)(HALF_NEW + i);
    half_serial(serial, slot);
    is_new(slot, serial);
    new_one[i].spoke = true;
    step("new(%u) ", slot);
}

static bool half_known(void) {
    bool all = true;
    for (unsigned i = 0; i < HALF_N; i++) {
        all = all && (!old_one[i].here || old_one[i].named);
    }
    return all;
}

static void half_check(void) {
    for (unsigned i = 0; i < HALF_N; i++) {
        const uint8_t d = (uint8_t)(HALF_NEW + i), z = bridge_device_get(d)->zone;
        const uint8_t o = (uint8_t)(HALF_OLD + i), oz = bridge_device_get(o)->zone;
        holds_true(oz == 0 || oz == old_one[i].zone, "it was moved", o, oz);
        holds_true(z == 0 || members_of(z) == 1u, "it is not alone in its zone", d, z);
        for (unsigned k = 0; k < HALF_N && z != 0; k++) {
            holds_true(!old_one[k].here || old_one[k].zone != z, "another's zone", d, z);
        }
        holds_true(z == 0 || new_one[i].paired, "a zone that nobody asked for", d, z);
    }
}

static void half_passes(unsigned n) {
    while (n--) {
        uint8_t    was[HALF_N];
        const bool known = half_known();
        for (unsigned i = 0; i < HALF_N; i++) {
            was[i] = bridge_device_get((uint8_t)(HALF_NEW + i))->zone;
        }
        now_ms += 1000u;
        zone_config_poll(now_ms);
        snapshot_poll(now_ms);
        for (unsigned i = 0; i < HALF_N; i++) {
            const uint8_t d = (uint8_t)(HALF_NEW + i), z = bridge_device_get(d)->zone;
            holds_true(known || z == was[i], "made in a home not fully known", d, z);
        }
        half_check();
    }
}

/* The receiver reads its document, and then heats what that says. */
static void half_reads(void) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    (void)read_doc(HALF_RECEIVER, "d/BP1234567894/config", held);
}

/* No device ends in a zone made for another, and a zone that a controller was seen to heat has
 * that one in the end, whoever speaks first, with restarts and a list that cannot be read. The
 * owner changes zones too, if the receiver's document was seen: else the bridge does not know what
 * that has, and gives it one with the zones that are known. A zone whose known devices the owner
 * all removed is given up: if a silent one was there too, it has no controller. */
static void half_home(void) {
    uint8_t    records[2u * HALF_N + 2u] = {0x0D, 0};
    const bool seen                      = any(3) != 0;
    unsigned   gave_up                   = 0; /* zones, a bit each */
    memset(old_one, 0, sizeof old_one);
    memset(new_one, 0, sizeof new_one);
    now_ms    = 0;
    steps_len = 0;
    steps[0]  = 0;
    relayed   = true;
    start();
    for (unsigned i = 0; i < HALF_N; i++) {
        old_one[i].zone      = (uint8_t)(1u + any(7));
        old_one[i].here      = any(4) != 0;
        records[2u * i + 2u] = 0x02;
        records[2u * i + 3u] = old_one[i].zone;
    }
    half_ports();
    system_home_read("7");
    is_a(HALF_RECEIVER, "BP1234567894");
    number(HALF_RECEIVER, 0x03, "h/7/hvac/codes", 0x015D, 1);
    if (seen) {
        source_document(HALF_RECEIVER, records, sizeof records);
    }
    step("half %s ", seen ? "seen" : "not seen");
    zone_config_boot();
    (void)zone_config_hot_water_set(HALF_RECEIVER);
    for (unsigned i = 0; i < HALF_N; i++) {
        if (any(2)) {
            half_speaks(i, any(4) != 0);
        }
    }
    for (unsigned n = 0; n < STEPS; n++) {
        const unsigned i = any(HALF_N);
        const uint8_t  d = (uint8_t)(HALF_NEW + i);
        uint8_t        z = 0;
        switch (any(10)) {
            case 0:
            case 1:
                if (!new_one[i].here) {
                    new_one[i].here = new_one[i].paired = true;
                    half_ports();
                    zone_config_device_paired(d);
                    step("pairs(%u) ", d);
                }
                if (any(3)) {
                    half_new(i);
                }
                break;
            case 2:
                half_speaks(i, any(4) == 0);
                break;
            case 3:
                if (seen && zone_config_create("Own", d, &z) == ZONE_CONFIG_OK) {
                    step("create(%u,%u) ", d, z);
                }
                break;
            case 4:
                if (old_one[i].here && (seen || !old_one[i].named) && any(4) == 0) {
                    old_one[i].here = false;
                    /* A naming can be lost with a restart, so it is what the bridge knows. */
                    gave_up |= members_of(bridge_device_get((uint8_t)(HALF_OLD + i))->zone) == 1u
                                   ? 1u << old_one[i].zone
                                   : 0u;
                    leaves((uint8_t)(HALF_OLD + i), true);
                    step("remove(%u) ", HALF_OLD + i);
                }
                break;
            case 5:
                half_passes(1);
                restart();
                half_ports();
                now_ms = 200000;
                step("restart ");
                break;
            case 6:
                port_gone |= (uint64_t)1 << d; /* the list cannot be read for a pass */
                zone_config_poll(now_ms += 1000u);
                half_ports();
                step("late(%u) ", d);
                break;
            case 7:
                half_reads();
                step("reads ");
                break;
            default:
                half_passes(1u + any(3));
        }
        half_check();
    }
    step("| all speak ");
    for (unsigned i = 0; i < HALF_N; i++) {
        half_speaks(i, true);
        if (new_one[i].here) {
            half_new(i);
        }
    }
    half_passes(4);
    for (unsigned r = 0; r < 3u; r++) {
        for (unsigned i = 0; i < HALF_N; i++) {
            const uint8_t o = (uint8_t)(HALF_OLD + i), d = (uint8_t)(HALF_NEW + i);
            if (old_one[i].here) {
                holds_true(bridge_device_get(o)->zone == old_one[i].zone,
                           "not in its zone",
                           o,
                           bridge_device_get(o)->zone);
                holds_true(link_now(old_one[i].zone) == (int)HALF_RECEIVER
                               || (gave_up >> old_one[i].zone & 1u),
                           "its controller is lost",
                           o,
                           old_one[i].zone);
            }
            if (new_one[i].here) {
                const uint8_t z = bridge_device_get(d)->zone;
                holds_true(z != 0 ? link_now(z) == (int)HALF_RECEIVER
                                  : zone_config_device_wait_get(d) == BRIDGE_WAIT_CONTROLLER_FULL,
                           "it waits for nothing",
                           d,
                           z);
            }
        }
        holds_true(zone_config_device_needs_get(HALF_RECEIVER) == 0,
                   "it is held back for nothing",
                   HALF_RECEIVER,
                   zone_config_device_needs_get(HALF_RECEIVER));
        half_reads();
        if (r == 1u) {
            half_passes(1);
            restart();
            half_ports();
            now_ms = 200000;
            for (unsigned i = 0; i < HALF_N; i++) { /* and all are heard again */
                half_speaks(i, true);
                if (new_one[i].here) {
                    half_new(i);
                }
            }
        }
        half_passes(2);
    }
}

#ifndef ZONE_RANDOM_MAIN /* config_serve.c has its own */
#define ZONE_RANDOM_MAIN main
#endif
int ZONE_RANDOM_MAIN(int argc, char **argv) {
    const uint64_t first = argc > 1 ? strtoull(argv[1], NULL, 10) : 1u;
    const uint64_t count = argc > 2 ? strtoull(argv[2], NULL, 10) : SEEDS;
    for (seed = first; seed < first + count && t_failed < 5; seed++) {
        state = seed * 0x9E3779B97F4A7C15u + 1u;
        for (unsigned i = 0; i < 10u; i++) {
            (void)any(2);
        }
        home();
        for (unsigned i = 0; i < STEPS; i++) {
            changes();
            passes(1);
            check_heat(false);
        }
        settles();
        check_heat(true);
        check_told();
        check_own_zones();
        half_home();
    }
    return TEST_REPORT("test_zone_random");
}
