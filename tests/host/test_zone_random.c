/* Host test for bridge/coordinator/zone_config.c: a home changed at random. Edits by the owner,
 * devices that are lost, come back, are reset or removed, and restarts, in any order. After each
 * step one thing must hold: a controller that heats a room which is not its own any more either is
 * to hear of it and can, or the owner is warned. A device that a room's controller asks for the
 * room's demand does not leave the room while that one cannot be told. And once all is known and
 * read, nothing is left.
 *
 * It prints the seed and the steps of a run that fails. That run alone: test_zone_random <seed> 1 */
#define ZONE_CONFIG_MAIN zone_config_main
int zone_config_main(void);
#include "test_zone_config.c"

#include <stdarg.h>
#include <stdlib.h>

#define SEEDS   600u /* some seconds */
#define STEPS   30u
#define DEVICES 8u /* 1 to 3 valves and a sensor, 4 and 5 receivers, 6 and 7 wall thermostats */
#define FIRST_CONTROLLER 4u
#define FIRST_WALL       6u

static const char *const serials[DEVICES] = {
    NULL,           "VA1234567891", "VA1234567892", "SU1234567893",
    "BP1234567894", "BP1234567895", "RU1234567896", "RU1234567897"};

/* What each device is in truth, as against what the bridge knows. */
static struct {
    bool     here, known, removed; /* known: it was in the home at some time */
    bool     holds;                /* it has a document, whose ETag is tag */
    bool     read_ours;
    uint8_t  tag[8];
    uint32_t heats; /* the rooms in the document it has, a bit for each number */
    uint8_t  wants[32]; /* the device it asks for each room, whoever has the room now */
    uint8_t  asks[32]; /* whom it asks in each, while the room is its own; 0 for nobody */
} devices[DEVICES];
static uint32_t told_rooms; /* rooms whose devices have a document of this bridge's */
static uint32_t now_ms;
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
        printf("FAIL seed %llu: %s, device %u, room %u\n  %s\n", (unsigned long long)seed, what,
               dev, zone, steps);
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

static void ports(void) {
    port_gone = ~(uint64_t)0;
    for (unsigned d = 1; d < DEVICES; d++) {
        port_gone &= ~((uint64_t)devices[d].here << d);
    }
}

static void passes(unsigned n) {
    while (n--) {
        now_ms += 1000u;
        zone_config_poll(now_ms);
        snapshot_poll(now_ms);
    }
}

static int link_now(uint8_t zone);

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
    for (uint8_t z = 1; controller && z < 32u; z++) { /* the same document names the same ones */
        const struct bridge_zone *r = bridge_zone_get(z);
        devices[d].asks[z] =
            r != NULL && in_use(z) && link_now(z) == d && r->measuring < DEVICES ? r->measuring : 0;
        devices[d].wants[z] = devices[d].asks[z];
    }
    if (doc_len != 0) {
        devices[d].holds = devices[d].read_ours = true;
        memcpy(devices[d].tag, etag, sizeof etag);
        devices[d].heats = 0;
        for (size_t i = 0; controller && i + 5u <= doc_len; i += 3u + doc[i + 2u]) {
            if (doc[i] == 0x01 && doc[i + 1u] == 0x5E && doc[i + 4u] != 0) {
                devices[d].heats |= 1u << doc[i + 4u];
            }
        }
        told_rooms |= controller ? 0u : 1u << bridge_device_get(d)->zone;
        step("reads(%u) ", d);
    }
    const uint32_t rooms = controller ? devices[d].heats | 1u : 1u << bridge_device_get(d)->zone;
    uint32_t       home  = 0;
    (void)system_home_get(&home);
    for (unsigned z = controller ? 0u : 1u; z < 32u; z++) {
        if (rooms >> z & 1u) {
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
    /* It lost its slot, or left its room when it was reset. That is as its removal: explained, not
     * refused. */
    for (uint8_t c = FIRST_CONTROLLER; c < DEVICES; c++) {
        for (uint8_t z = 0; z < 32u; z++) {
            devices[c].asks[z] = devices[c].asks[z] == d ? 0 : devices[c].asks[z];
        }
    }
    if (blank) {
        devices[d].holds = false;
        devices[d].heats = 0;
        memset(devices[d].asks, 0, sizeof devices[d].asks);
        memset(devices[d].wants, 0, sizeof devices[d].wants);
        is_new(d, serials[d]);
    } else {
        is_a(d, serials[d]);
    }
    if (d < FIRST_CONTROLLER || d >= FIRST_WALL) {
        system_offset_set(d, 0);
    }
    if (blank && d >= FIRST_CONTROLLER) {
        reports(d);
    }
    step("%s(%u) ", blank ? "new" : "back", d);
}

static void restarts(void) {
    restart();
    now_ms = 200000;
    ports();
    for (uint8_t d = 1; d < DEVICES; d++) {
        if (devices[d].here) {
            is_a(d, serials[d]);
        }
    }
    step("restart ");
}

/* A home of three devices, that a server may have run with one receiver, seen or not. */
static void home(void) {
    memset(devices, 0, sizeof devices);
    told_rooms = 0;
    now_ms     = 0;
    steps_len  = 0;
    steps[0]   = 0;
    relayed    = true;
    start();
    for (unsigned d = 1; d < 4u; d++) {
        devices[d].here = devices[d].known = true;
    }
    system_offset_set(1, 0);
    system_offset_set(2, 0);
    const uint32_t server = any(4);
    step("server %u ", (unsigned)server);
    if (server != 0) {
        system_home_read("7");
        cloud_room_write(1, 2, 0);
        cloud_room_write(2, 3, 0);
        devices[1].holds = devices[2].holds = devices[3].holds = true;
        is_a(1, serials[1]);
        is_a(2, serials[2]);
        devices[4].here = devices[4].known = devices[4].holds = true;
        devices[4].heats                                      = server == 1u ? 1u << 2 : 3u << 2;
        devices[4].asks[2]                                    = 1;
        devices[4].asks[3]                                    = server == 1u ? 0 : 2;
        memcpy(devices[4].wants, devices[4].asks, sizeof devices[4].wants);
        ports();
        is_a(4, serials[4]);
        if (server != 3u || any(2)) {
            static const uint8_t rooms[] = {0x02, 2, 0x02, 3};
            source_document(4, rooms, server == 1u ? 2u : 4u);
            step("seen(4) ");
        }
        reports(4);
        if (any(3)) { /* and a thermostat in a room */
            const uint8_t z = (uint8_t)(2u + any(2));
            comes(6);
            devices[6].holds = true;
            cloud_room_write(6, z, 0);
            if (devices[4].asks[z] != 0) { /* the server told it who measures */
                devices[4].asks[z] = devices[4].wants[z] = bridge_zone_get(z)->measuring;
            }
            step("in %u ", z);
        }
    } else if (any(2)) {
        comes(4);
    }
    passes(2);
}

static int link_now(uint8_t zone) { /* its controller, 0 for none, below 0 if not known */
    uint8_t                   dev;
    const enum zone_config_rc rc = zone_config_controller_get(zone, &dev);
    return rc != ZONE_CONFIG_OK ? -(int)rc : dev == BRIDGE_DEVICE_NONE ? 0 : dev;
}

static bool warned(uint8_t zone, int link) {
    uint8_t e = 0;
    (void)zone_config_controller_effects_get(zone, link > 0 ? (uint8_t)link : BRIDGE_DEVICE_NONE,
                                             &e);
    return e & BRIDGE_EFFECT_HEAT_STAYS;
}

static bool is_wired(uint8_t d) {
    bool is = false;
    return zone_config_wired_get(d, &is) == ZONE_CONFIG_OK && is;
}

static bool in_room(uint8_t dev, uint8_t zone) {
    return bridge_device_is_present(dev) && bridge_device_get(dev)->zone == zone;
}

static void check_heat(bool settled) {
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        if (!devices[d].known || devices[d].removed || (devices[d].here && !is_wired(d))) {
            continue; /* the owner was told what one is that is removed, or only measures */
        }
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *z = bridge_zone_slot_get(i);
            if (!z->used || !in_use(z->zone)) {
                continue;
            }
            const int  link  = link_now(z->zone);
            const bool heats = devices[d].heats >> z->zone & 1u;
            if (heats && link >= 0 && link != d && (settled || told_rooms >> z->zone & 1u)) {
                holds_true(warned(z->zone, link)
                               || (devices[d].here && bridge_device_is_due(d)
                                   && zone_config_controller_needs_get(d) == 0),
                           "it goes on heating and nobody knows", d, z->zone);
            }
            const uint8_t asked = devices[d].wants[z->zone];
            /* Where only a report is missing, it hears of the next device as soon as that is chosen. */
            if (link == d && asked != 0 && !in_room(asked, z->zone)
                && (zone_config_controller_needs_get(d) & ~BRIDGE_CONTROLLER_NEEDS_REPORTS) != 0) {
                uint8_t e = 0;
                (void)zone_config_measuring_effects_get(z->zone, &e);
                holds_true(e != 0 || warned(z->zone, link),
                           "it asks a device that has left and nobody knows", d, z->zone);
            }
            if (settled && devices[d].here && link == d) {
                holds_true(heats || bridge_device_is_due(d), "it does not heat its room", d,
                           z->zone);
            }
        }
        if (settled && devices[d].here && zone_config_controller_needs_get(d) == 0) {
            holds_true(!bridge_device_is_due(d), "it has read all and is still to hear", d, 0);
        }
    }
}

/* The room's controller, also one that is lost; 0 for none or not known. */
static int link_seen_now(uint8_t zone) {
    const int link = link_now(zone);
    if (link >= 0) {
        return link;
    }
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        if (link == -(int)ZONE_CONFIG_CONTROLLER_NOT_READY && !devices[d].here
            && devices[d].asks[zone] != 0) {
            return d; /* asks[] is of the room's own alone, asks_check() */
        }
    }
    return 0;
}

/* A room that went to another controller is not the one's before any more, which was said. */
static void asks_check(void) {
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        for (uint8_t z = 1; z < 32u; z++) {
            const int link = bridge_zone_get(z) != NULL ? link_now(z) : 0;
            if (bridge_zone_get(z) == NULL) {
                devices[d].wants[z] = 0; /* docs/coordinator.md, "Not exact yet" */
            }
            if (devices[d].removed || (link >= 0 && link != d)
                || link == -(int)ZONE_CONFIG_CONTROLLER_NOT_KNOWN
                || (devices[d].here && link != d)) {
                devices[d].asks[z] = 0;
            }
        }
    }
}

static void put(uint8_t d, uint8_t z) {
    const uint8_t was   = bridge_device_get(d)->zone;
    const int     link  = was != 0 ? link_seen_now(was) : 0;
    const bool    asked = link != 0 && was != z && devices[link].asks[was] == d
                       && (!devices[link].here
                           || zone_config_controller_needs_get((uint8_t)link) != 0);
    if (z != 0 && zone_config_device_set(d, z) == ZONE_CONFIG_OK) {
        holds_true(!asked, "its controller goes on asking it", d, was);
        step("put(%u,%u) ", d, z);
    }
}

static void changes(void) {
    uint8_t       rooms[BRIDGE_ZONES_MAX], n = 0, e;
    const uint8_t d = (uint8_t)(1u + any(DEVICES - 1u));
    const uint8_t c = (uint8_t)(FIRST_CONTROLLER + any(DEVICES - FIRST_CONTROLLER));
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (bridge_zone_slot_get(i)->used) {
            rooms[n++] = bridge_zone_slot_get(i)->zone;
        }
    }
    uint8_t z = n != 0 ? rooms[any(n)] : 0;
    switch (any(24)) {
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
        put(d, z);
        break;
    case 21:
    case 22:
    case 23: { /* another measures the room, and the one that its controller asks moves out */
        const uint8_t asked = z != 0 ? devices[link_seen_now(z)].asks[z] : 0;
        if (asked == 0 || !in_room(asked, z)) {
            break;
        }
        for (uint8_t i = 1; i < DEVICES; i++) {
            if (i != asked && !in_room(i, z)) {
                put(i, z);
            }
            if (i != asked && in_room(i, z) && zone_config_measuring_set(z, i) == ZONE_CONFIG_OK) {
                step("measures(%u,%u) ", i, z);
                break;
            }
        }
        if (any(2)) {
            put(asked, rooms[any(n)]);
        }
        break;
    }
    case 19:
    case 20:
        z = bridge_device_get(d)->zone; /* of its own room, else it is refused */
        if (z != 0 && zone_config_measuring_set(z, d) == ZONE_CONFIG_OK) {
            step("measures(%u,%u) ", d, z);
        }
        break;
    case 5:
        if (n < 5u && zone_config_create("New", &z) == ZONE_CONFIG_OK) {
            step("create(%u) ", z);
        }
        break;
    case 6:
        if (z != 0 && zone_config_delete(z) == ZONE_CONFIG_OK) {
            told_rooms &= ~(1u << z);
            step("delete(%u) ", z);
        }
        break;
    case 7: {
        const bool is = any(4) != 0;
        if (zone_config_wired_set(c, is) == ZONE_CONFIG_OK) {
            step("wired(%u,%d) ", c, is);
        }
        break;
    }
    case 8:
        (void)zone_config_interface_set(c, 71);
        if (zone_config_water_max_set(c, (uint8_t)(40u + any(10))) == ZONE_CONFIG_OK) {
            step("water(%u) ", c);
        }
        break;
    case 9:
        if (zone_config_hot_water_set(any(2) ? c : BRIDGE_DEVICE_NONE) == ZONE_CONFIG_OK) {
            step("hot ");
        }
        break;
    case 10:
        if (devices[c].here && c >= FIRST_WALL) { /* it shows that it is wired */
            number(c, 0x03, "h/7/hvac/codes", 0x015D, 71);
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
            (void)zone_config_removal_effects_get(c, &e);
            devices[c].here    = false;
            devices[c].removed = true;
            devices[c].heats   = 0;
            leaves(c, true);
            passes(2);
            step("remove(%u) ", c);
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
            memset(devices[c].asks, 0, sizeof devices[c].asks);
            memset(devices[c].wants, 0, sizeof devices[c].wants);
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
    for (unsigned r = 0; r < 4u; r++) {
        bool is;
        for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
            if (devices[d].here) {
                if (zone_config_wired_get(d, &is) == ZONE_CONFIG_CONTROLLER_NOT_KNOWN) {
                    (void)zone_config_wired_set(d, true);
                }
                (void)zone_config_interface_set(d, 71);
                (void)zone_config_water_max_set(d, 50);
            }
        }
        (void)zone_config_hot_water_set(BRIDGE_DEVICE_NONE);
        for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const struct bridge_zone *z = bridge_zone_slot_get(i);
            if (z->used && in_use(z->zone)
                && link_now(z->zone) == -(int)ZONE_CONFIG_CONTROLLER_NOT_KNOWN) {
                (void)zone_config_controller_set(z->zone, BRIDGE_DEVICE_NONE);
            }
            if (z->used && z->measuring < DEVICES && devices[z->measuring].here) {
                (void)zone_config_measuring_set(z->zone, z->measuring);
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

/* Every controller there ever was is here, and has read all: nobody is warned. */
static void check_no_warning(void) {
    for (uint8_t d = FIRST_CONTROLLER; d < DEVICES; d++) {
        if (devices[d].known
            && (devices[d].removed || !devices[d].here || !is_wired(d) || bridge_device_is_due(d))) {
            return;
        }
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z->used && link_now(z->zone) >= 0) {
            holds_true(!warned(z->zone, link_now(z->zone)), "a warning is left", 0, z->zone);
            uint8_t e = 0;
            (void)zone_config_measuring_effects_get(z->zone, &e);
            holds_true(e == 0, "a warning of who measures is left", 0, z->zone);
        }
    }
}

int main(int argc, char **argv) {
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
            asks_check();
            check_heat(false);
        }
        settles();
        check_heat(true);
        check_no_warning();
    }
    return TEST_REPORT("test_zone_random");
}
