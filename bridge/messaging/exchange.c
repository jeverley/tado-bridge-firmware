/* The model fed from the relayed traffic (bridge/messaging/exchange.h). */
#include "messaging/exchange.h"

#include "board_interface.h"
#include "coap.h"
#include "core/core.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "model/zone.h"

#include <stdbool.h>
#include <string.h>

#define OPT_URI_PATH  11u
#define OPT_URI_QUERY 15u
#define OPT_BLOCK2    23u
#define OPT_BLOCK1    27u
#define SEGS_MAX      5u
#define SEG_MAX       24u

#define CODE_GET    0x01u
#define CODE_PUT    0x03u
#define CODE_DELETE 0x04u
#define CODE_205    0x45u /* 2.05 Content */

/* Tags (bridge/messaging/exchange.h). */
#define TAG_TEMP       0x012Du
#define TAG_TEMP_RAW   0x012Eu
#define TAG_HUMIDITY   0x0135u
#define TAG_BATTERY    0x0162u
#define TAG_FAULT      0x01A3u
#define TAG_DEMAND     0x40A0u
#define TAG_WATER_TEMP 0x045Au /* the hot water, as the boiler measures it */
#define TAG_ZONE_TEMP  0x4060u
#define TAG_ZONE_KIND  0x6020u
#define TAG_POWER      0x61E0u
#define TAG_PROGRAM    0x6200u
#define TAG_OVERLAY    0x6240u
#define TAG_ENABLE     0x6260u
#define TAG_SETPOINT   0x6280u
#define TAG_ZONE_REC   0x015Eu
#define TAG_OFFLINE    0x02B3u
#define TAG_HOME       0x6160u
#define TAG_6180       0x6180u
#define TAG_WINDOW     0x62E0u
#define ZONE_HOT_WATER 2u

#define OPT_URI_PORT       7u
#define OPT_CONTENT_FORMAT 12u
#define CF_OCTET_STREAM    42u
#define OVERLAY_MANUAL     2u
#define OVERLAY_TIMED      3u
#define CODE_EMPTY         0x00u
#define TYPE_ACK           2u
#define TOKEN_LEN          4u

/* The last block of each zone (bridge/messaging/exchange.h "Commands"), one per
 * zone and one for the hot water, and the zone's owner. The one-byte tags
 * by index, then 6200 and 6280. */
enum { B_HOME, B_6180, B_KIND, B_POWER, B_OVERLAY, B_ENABLE, B_WINDOW, B_BYTES };
static const uint16_t byte_tag[B_BYTES] = {
    TAG_HOME, TAG_6180, TAG_ZONE_KIND, TAG_POWER, TAG_OVERLAY, TAG_ENABLE, TAG_WINDOW};
#define HAS_PROGRAM  (1u << B_BYTES)
#define HAS_SETPOINT (1u << (B_BYTES + 1u))
/* The head a push needs: the cloud's writes always carry these. */
#define HAS_HEAD \
    ((1u << B_HOME) | (1u << B_6180) | (1u << B_KIND) | (1u << B_POWER) | (1u << B_WINDOW))
#define BLOCKS_MAX (BRIDGE_ZONES_MAX + 1u)
#define OWNER_NONE 0xFFu
static struct block {
    uint8_t  zone;  /* 0: unused */
    uint8_t  owner; /* its slot, or OWNER_NONE */
    uint16_t has;
    uint8_t  b[B_BYTES];
    uint8_t  state; /* enum bridge_command_state */
    int16_t  program, setpoint;
    /* The command that waits for the owner's answer: how often it went, 0
     * for none, when it is due again, and the message it is. */
    uint8_t sends;
    bool    by_id : 1;     /* it is a scheduled target (exchange_program_set()) */
    bool    ignored : 1;   /* a report was taken for a repeat while it waited */
    bool    kept_back : 1; /* it did not go yet (exchange_command_go()) */
    uint8_t changes;       /* manual changes so far */
    uint8_t token[TOKEN_LEN];
    /* The manual change its owner last had, as far as is known, and the one of a command that
     * this one replaced with no answer, so that its owner may have it: HELD_*. */
    uint8_t  held : 4, tried : 4;
    uint16_t mid;
    int16_t  held_c100;
    uint32_t due_s;
    /* Reading the zone's state from its owner. */
    uint8_t  asks;
    bool     unsure; /* what the zone holds is not known: a command was given up, say */
    int16_t  tried_c100;
    uint32_t ask_s; /* not before */
} blocks[BLOCKS_MAX];

#define SENDS_MAX   5u
#define SEND_GAP_S  10u /* doubled each time, up to eight times this */
#define ASK_START_S 20u /* the radio and the device list are up by then */
#define ASK_GAP_S   5u  /* between two zones */
#define ASK_AGAIN_S 60u
#define ASK_QUICK   3u
#define ASK_SLOW_S  3600u
static uint32_t               ask_next_s;
static struct exchange_counts counts;
static unsigned               reports; /* exchange_reports_get() */
static uint64_t               placed;  /* exchange_zones_read() */

/* Pushes in flight, by the slot they went to: their answer is the
 * bridge's. A device answers within seconds; a CON separate response could
 * come up to its give-up, 465 s (PROTOCOL.md:1469-1472). An entry stays
 * that long even once answered, so that a separate response the device
 * sends again, its first ACK from us lost, is still taken and ACKed here
 * and never relayed. Its Message ID is matched only until its first ACK:
 * the cloud picks its own Message IDs, and a device's ACK to a cloud
 * downlink that happens to reuse ours must still reach the cloud. */
#define PUSHES_MAX  8u
#define PUSH_KEEP_S 480u
static struct push {
    bool     used;
    bool     acked;    /* its ACK came: no more matching by Message ID */
    bool     answered; /* its answer came: kept for repeats only */
    bool     ask;      /* a read of the zone's state, not a command */
    uint8_t  slot, zone;
    uint16_t mid;
    uint32_t sent_s;
    uint8_t  token[TOKEN_LEN];
} pushes[PUSHES_MAX];
static unsigned push_next;
static uint16_t mid_next;
static bool     mid_seeded;

/* A GET in flight whose answer is read, by token: h/<home>/z/<N>/s, the
 * zone state, which the owner reads every 1200 s (PROTOCOL.md:1410-1413),
 * d/<serial>/config, the device's document, and h/<home>/c/<N>/config, the
 * circuit's (its number in zone). The answers come within
 * seconds, so a few suffice; the oldest gives way. */
#define GETS_MAX 4u
enum get_what { GET_ZONE_STATE, GET_CONFIG, GET_CIRCUIT };
static struct get {
    bool    used;
    uint8_t what, slot, zone, tkl;
    uint8_t token[8];
} gets[GETS_MAX];
static unsigned get_next;
static uint8_t  hot_water_zone; /* its zone number, 0 until a write names it */
static uint8_t  water_from;     /* the device that the water's temperature is from */

static void get_note(enum get_what what, uint8_t dev, uint8_t z, const struct coap_msg *m) {
    if (m->tkl > 8u) {
        return;
    }
    struct get *g = &gets[get_next];
    get_next      = (get_next + 1u) % GETS_MAX;
    g->used       = true;
    g->what       = (uint8_t)what;
    g->slot       = dev;
    g->zone       = z;
    g->tkl        = m->tkl;
    memcpy(g->token, m->token, m->tkl);
}

void exchange_reset(void) {
    memset(gets, 0, sizeof gets);
    get_next       = 0;
    hot_water_zone = 0;
    memset(blocks, 0, sizeof blocks);
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        blocks[i].owner = OWNER_NONE;
    }
    memset(pushes, 0, sizeof pushes);
    push_next  = 0;
    mid_seeded = false;
    ask_next_s = ASK_START_S;
    memset(&counts, 0, sizeof counts);
    placed = 0;
}

unsigned exchange_reports_get(void) {
    return reports;
}

const struct exchange_counts *exchange_counts(void) {
    return &counts;
}

/* The zone's block, made if new (the oldest unused one); NULL if all are
 * taken. */
static struct block *block_of(uint8_t z, bool make) {
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        if (blocks[i].zone == z) {
            return &blocks[i];
        }
    }
    if (!make) {
        return NULL;
    }
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        if (blocks[i].zone == 0) {
            memset(&blocks[i], 0, sizeof blocks[i]);
            blocks[i].zone  = z;
            blocks[i].owner = OWNER_NONE;
            return &blocks[i];
        }
    }
    return NULL;
}

/* A manual change, or none, as a zone's state and its owner's report have it. */
#define HELD_KNOWN    1u
#define HELD_MANUAL   2u
#define HELD_ON       4u
#define HELD_SETPOINT 8u
struct manual {
    uint8_t held;
    int16_t c100;
};

static struct manual manual_of(const struct block *k) {
    const bool     manual = k->b[B_OVERLAY] != 0;
    const bool     on     = manual && ((k->has & (1u << B_ENABLE)) == 0u || k->b[B_ENABLE] != 0);
    const unsigned held   = HELD_KNOWN | (manual ? HELD_MANUAL : 0u) | (on ? HELD_ON : 0u)
                          | (on && (k->has & HAS_SETPOINT) ? HELD_SETPOINT : 0u);
    return (struct manual){(uint8_t)held, k->setpoint};
}

/* Not of one that is not known. A setpoint counts if both have one. */
static bool manual_is_same(struct manual a, struct manual b) {
    const unsigned both = a.held & b.held;
    return (both & HELD_KNOWN) != 0u && ((a.held ^ b.held) & (HELD_MANUAL | HELD_ON)) == 0u
           && ((both & HELD_SETPOINT) == 0u || a.c100 == b.c100);
}

/* Its owner has this. */
static void held_is(struct block *k, struct manual m) {
    k->held      = m.held & 0xFu;
    k->held_c100 = m.c100;
    k->tried     = 0;
}

static bool is_held(const struct block *k, struct manual m) {
    const struct manual held = {k->held, k->held_c100};
    /* The hot water's device may name a setpoint that no command of the bridge has. */
    return manual_is_same(m, held)
           && (k->b[B_KIND] == ZONE_HOT_WATER || ((m.held ^ held.held) & HELD_SETPOINT) == 0u);
}

static bool is_tried(const struct block *k, struct manual m) {
    return manual_is_same(m, (struct manual){k->tried, k->tried_c100});
}

/* Its owner is asked for its state, by the bridge with no server. */
static void ask_again(struct block *k, uint32_t from_s) {
    k->unsure = true;
    k->asks   = 0;
    k->ask_s  = from_s;
}

static void state_is(struct block *k, enum bridge_command_state state) {
    if (k->state != state) {
        k->state = (uint8_t)state;
        if (k->zone == EXCHANGE_HOT_WATER || k->zone == hot_water_zone) {
            zone_hot_water_command_changed();
        }
    }
}

static bool heating_zone(uint8_t z);

/* The zone's owner is also its measuring device (freedo
 * docs/PROTOCOL.md:1405-1411), which the model takes the zone's
 * temperature, humidity and demand from. */
static void owner_is(uint8_t z, uint8_t dev) {
    const struct bridge_zone *r = bridge_zone_get(z);
    if (z != EXCHANGE_HOT_WATER && (placed >> dev & 1u) && (r == NULL || r->measuring != dev)) {
        return;
    }
    uint8_t hot;
    if (z == EXCHANGE_HOT_WATER || (z == hot_water_zone && z != 0)) {
        /* What is sent to the hot water goes to the device that switches it. */
        system_hot_water_device_set(dev);
        if (!bridge_system_hot_water_device_get(&hot) || hot != dev) {
            return;
        }
    } else if (bridge_device_get(dev)->kind == BRIDGE_KIND_RECEIVER && heating_zone(z)) {
        return; /* it is in none, though it heats it */
    }
    struct block *k = block_of(z, true);
    if (k) {
        if (k->owner != dev && k->owner != OWNER_NONE) {
            k->held = k->tried = 0; /* that was the other one's */
        }
        k->owner = dev;
    }
    (void)zone_measuring_set(z, dev);
}

/* The zone's owner: a zone's measuring device, which may have been chosen
 * here (bridge/coordinator/zone_config.h), else the one heard. */
static uint8_t owner_of(const struct block *k) {
    const struct bridge_zone *r = bridge_zone_get(k->zone);
    uint8_t                   dev;
    if (k->zone == EXCHANGE_HOT_WATER && k->owner == OWNER_NONE
        && bridge_system_hot_water_device_get(&dev) && dev != BRIDGE_DEVICE_NONE) {
        return dev; /* kept over a restart */
    }
    return r && r->measuring != BRIDGE_DEVICE_NONE ? r->measuring : k->owner;
}

void exchange_device_drop(uint8_t dev) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && r->measuring == dev) {
            (void)zone_measuring_set(r->zone, BRIDGE_DEVICE_NONE);
        }
    }
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        if (blocks[i].owner == dev) {
            blocks[i].owner = OWNER_NONE;
            blocks[i].held = blocks[i].tried = 0;
        }
    }
    for (unsigned i = 0; i < GETS_MAX; i++) {
        gets[i].used = gets[i].used && gets[i].slot != dev;
    }
    for (unsigned i = 0; i < PUSHES_MAX; i++) {
        pushes[i].used = pushes[i].used && pushes[i].slot != dev;
    }
}

void exchange_hot_water_drop(void) {
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        if (blocks[i].zone == EXCHANGE_HOT_WATER
            || (hot_water_zone != 0 && blocks[i].zone == hot_water_zone)) {
            memset(&blocks[i], 0, sizeof blocks[i]);
            blocks[i].owner = OWNER_NONE;
        }
    }
    hot_water_zone = 0;
    zone_hot_water_remove();
}

struct path {
    unsigned n;
    char     seg[SEGS_MAX][SEG_MAX];
    char     query[SEG_MAX];
};

/* The Uri-Path segments and the first Uri-Query; false if one is too long
 * or there are too many (no path of interest is). */
static bool path_of(const struct coap_msg *m, struct path *p) {
    memset(p, 0, sizeof *p);
    size_t         pos = 0;
    unsigned       num = 0;
    const uint8_t *v;
    size_t         vl;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num == OPT_URI_PATH) {
            if (p->n >= SEGS_MAX || vl >= SEG_MAX) {
                return false;
            }
            memcpy(p->seg[p->n++], v, vl);
        } else if (num == OPT_URI_QUERY && p->query[0] == 0 && vl < SEG_MAX) {
            memcpy(p->query, v, vl);
        }
    }
    return true;
}

/* A zone number, 1 to BRIDGE_ZONE_NUMBER_MAX, EXCHANGE_HOT_WATER for the hot
 * water's, which is 0 on the air, or 0 if it is none. */
static uint8_t zone_num(const char *s) {
    unsigned z = 0;
    if (*s == 0 || strlen(s) > 2u) {
        return 0;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9') {
            return 0;
        }
        z = z * 10u + (unsigned)(*s - '0');
    }
    return (uint8_t)(z == 0 ? EXCHANGE_HOT_WATER : z); /* two digits at most: up to 99 */
}

/* The kind a serial names (BP: device.h; freedo tado/serial_learn.go:30-42: VA, RU, SU
 * and 9 to 11 of 0-9 A-Z after them, tado/tlv.go:60). */
static enum bridge_device_kind kind_of(const char *s) {
    size_t n = strlen(s);
    if (n < 11u || n > 13u) {
        return BRIDGE_KIND_NONE;
    }
    for (size_t i = 2; i < n; i++) {
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'Z'))) {
            return BRIDGE_KIND_NONE;
        }
    }
    return strncmp(s, "VA", 2) == 0   ? BRIDGE_KIND_VALVE
           : strncmp(s, "RU", 2) == 0 ? BRIDGE_KIND_WALL
           : strncmp(s, "SU", 2) == 0 ? BRIDGE_KIND_SENSOR
           : strncmp(s, "BP", 2) == 0 ? BRIDGE_KIND_RECEIVER
                                      : BRIDGE_KIND_NONE;
}

static bool tag_uint(const struct coap_msg *m, uint16_t tag, uint32_t *v) {
    const uint8_t *p;
    size_t         n;
    if (!m->payload || !tlv_find(m->payload, m->payload_len, tag, &p, &n) || n == 0 || n > 4u) {
        return false;
    }
    *v = 0;
    for (size_t i = 0; i < n; i++) {
        *v = *v << 8 | p[i];
    }
    return true;
}

/* A temperature or setpoint, 0.01 C, two bytes, signed. */
static bool tag_c100(const struct coap_msg *m, uint16_t tag, int16_t *v) {
    const uint8_t *p;
    size_t         n;
    if (!m->payload || !tlv_find(m->payload, m->payload_len, tag, &p, &n) || n != 2u) {
        return false;
    }
    *v = (int16_t)(uint16_t)(p[0] << 8 | p[1]);
    return true;
}

/* The device is in zone z: its zone is made if it is new. */
static void member(uint8_t dev, uint8_t z) {
    const struct bridge_device *d = bridge_device_get(dev);
    if ((placed >> dev & 1u) || d->kind == BRIDGE_KIND_RECEIVER) {
        return;
    }
    if (zone_ensure(z) == NULL) {
        return; /* BRIDGE_ZONES_MAX zones already */
    }
    if (d->zone != z) {
        device_zone_set(dev, z, (enum bridge_device_kind)d->kind);
    }
}

/* A Block1 or Block2 option (RFC 7959 2.2), 0 without one: NUM above bit
 * 4, more blocks follow in bit 3. */
static uint32_t block_value(const struct coap_msg *m, unsigned opt) {
    size_t         pos = 0;
    unsigned       num = 0;
    const uint8_t *v;
    size_t         vl;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num == opt) {
            uint32_t x = 0;
            for (size_t i = 0; i < vl && i < 3u; i++) {
                x = x << 8 | v[i];
            }
            return x;
        }
    }
    return 0;
}

/* A d/config document, or its first block: the device's zone is the first
 * 015e record [role][zone] with a zone other than 0, which is the hot
 * water's (PROTOCOL.md:28-31, 1674-1700). The record sits early in the
 * document (PROTOCOL.md:605), in its first 128-byte block. A later block
 * starts in the middle of a record, so it is not read: its bytes could
 * pass for a zone record. The offline schedule enable (02b3) sits before
 * the zone records in the same block. */
static void config_doc(uint8_t dev, const struct coap_msg *m, unsigned block_opt) {
    if (block_value(m, block_opt) >> 4 != 0u) {
        return;
    }
    const uint8_t *p = m->payload;
    size_t         n = m->payload ? m->payload_len : 0u;
    system_document_read(dev, p, n);
    for (size_t i = 0; i + 3u <= n && i + 3u + p[i + 2] <= n; i += 3u + p[i + 2]) {
        uint16_t tag = (uint16_t)(p[i] << 8 | p[i + 1]);
        if (tag == TAG_OFFLINE && p[i + 2] == 1u) {
            device_slot_offline_set(dev, p[i + 3] != 0u);
        }
        /* Role 02 alone: a wall thermostat that only drives the boiler for
         * the zone (PROTOCOL.md:1829). */
        if (tag == TAG_ZONE_REC && p[i + 2] == 2u && p[i + 4] != 0u
            && p[i + 4] <= BRIDGE_ZONE_NUMBER_MAX && p[i + 3] != 0x02u) {
            member(dev, p[i + 4]);
            return;
        }
    }
}

/* The tags of a zone state body that a push restates. A whole block (a
 * cloud write or the answer to a read) replaces what was kept; the
 * owner's overlay changes only its own tags. */
static void block_keep(uint8_t z, const struct coap_msg *m, bool whole) {
    struct block *k = block_of(z, true);
    if (k == NULL) {
        return;
    }
    bool    knew = (k->has & (1u << B_KIND)) != 0u;
    uint8_t was  = k->b[B_KIND];
    if (whole) {
        k->has = 0;
    }
    uint32_t v;
    bool     enable = false;
    for (unsigned i = 0; i < B_BYTES; i++) {
        if (tag_uint(m, byte_tag[i], &v) && v <= 0xFFu) {
            k->b[i] = (uint8_t)v;
            k->has |= (uint16_t)(1u << i);
            enable = enable || i == B_ENABLE;
        }
    }
    if (!whole && !enable) {
        /* An overlay without 6260 is on (PROTOCOL.md:309-312). */
        k->b[B_ENABLE] = 1u;
        k->has |= (uint16_t)(1u << B_ENABLE);
    }
    int16_t c100;
    if (tag_c100(m, TAG_PROGRAM, &c100)) {
        k->program = c100;
        k->has |= HAS_PROGRAM;
    }
    if (tag_c100(m, TAG_SETPOINT, &c100)) {
        k->setpoint = c100;
        k->has |= HAS_SETPOINT;
    }
    if (z == EXCHANGE_HOT_WATER) {
        k->b[B_KIND] = ZONE_HOT_WATER; /* whatever it says */
        k->has |= (uint16_t)(1u << B_KIND);
    }
    if (k->has & (1u << B_KIND)) {
        if (k->b[B_KIND] == ZONE_HOT_WATER && hot_water_zone != z) {
            hot_water_zone = z;
        }
    } else if (knew) {
        /* A whole block without 6020 (none captured): the kind stays
         * known, as the zone's kind does not change with its state. */
        k->b[B_KIND] = was;
        k->has |= (uint16_t)(1u << B_KIND);
    }
}

/* The zone's kind (6020) is known, from a cloud write or the answer to a
 * read, and it is a heating zone, not the hot water. */
static bool kind_known(uint8_t z) {
    const struct block *k = block_of(z, false);
    if (z == EXCHANGE_HOT_WATER) {
        return true;
    }
    return k && (k->has & (1u << B_KIND));
}

static bool heating_zone(uint8_t z) {
    return z != EXCHANGE_HOT_WATER && kind_known(z)
           && block_of(z, false)->b[B_KIND] != ZONE_HOT_WATER;
}

/* A zone state body (bridge/messaging/exchange.h): its power and target. */
static void zone_state(uint8_t z, const struct coap_msg *m, bool whole) {
    uint32_t overlay = 0, on = 1, kind = 0;
    int16_t  c100;
    if (m->payload == NULL || m->payload_len == 0) {
        return; /* it changes nothing in the device either (coordinator/) */
    }
    block_keep(z, m, whole);
    struct block *b = whole ? block_of(z, false) : NULL;
    if (b && (b->has & HAS_HEAD) == HAS_HEAD) {
        b->unsure = false;
        b->asks   = 0;
    }
    bool has_overlay = tag_uint(m, TAG_OVERLAY, &overlay);
    /* The owner's overlay may not restate 6020: the hot water's zone is
     * known from its block by then. */
    if ((tag_uint(m, TAG_ZONE_KIND, &kind) && kind == ZONE_HOT_WATER) || z == EXCHANGE_HOT_WATER
        || (hot_water_zone != 0u && z == hot_water_zone)) {
        if (bridge_hot_water_get() == NULL) {
            zone_hot_water_add();
        }
        const bool program = tag_c100(m, TAG_PROGRAM, &c100);
        if (program) {
            zone_hot_water_program_set(c100);
        }
        if (has_overlay && overlay != 0u) {
            (void)tag_uint(m, TAG_ENABLE, &on);
            zone_hot_water_set(on != 0u);
            if (on != 0u && tag_c100(m, TAG_SETPOINT, &c100)) {
                zone_hot_water_target_set(c100);
            }
        } else if (tag_uint(m, TAG_POWER, &on)) {
            zone_hot_water_set(on != 0u);
            if (on != 0u && program) {
                zone_hot_water_target_set(c100);
            }
        }
        return;
    }
    if (has_overlay && overlay != 0u) {
        (void)tag_uint(m, TAG_ENABLE, &on); /* an overlay without 6260 is on */
        zone_mode_set(z, on != 0u);
        if (tag_c100(m, TAG_SETPOINT, &c100)) {
            zone_target_set(z, c100);
        }
    } else if (has_overlay) {
        if (tag_uint(m, TAG_POWER, &on)) {
            zone_mode_set(z, on != 0u);
        }
        if (tag_c100(m, TAG_PROGRAM, &c100)) {
            zone_target_set(z, c100);
        }
    }
}

/* What m says of a manual change. */
static struct manual manual_read(const struct coap_msg *m) {
    struct manual r  = {0};
    uint32_t      v  = 0;
    uint32_t      on = 1; /* an overlay without 6260 is on */
    if (m->code == CODE_DELETE) {
        r.held = HELD_KNOWN;
    } else if (tag_uint(m, TAG_OVERLAY, &v)) {
        (void)tag_uint(m, TAG_ENABLE, &on);
        r.held = (uint8_t)(HELD_KNOWN | (v != 0u ? HELD_MANUAL : 0u)
                           | (v != 0u && on != 0u ? HELD_ON : 0u));
        if ((r.held & HELD_ON) != 0u && tag_c100(m, TAG_SETPOINT, &r.c100)) {
            r.held |= HELD_SETPOINT;
        }
    }
    return r;
}

/* The last command has a duration and this is on something without one, so it is not from it. */
static bool lacks_duration(const struct block *k, const struct coap_msg *m) {
    uint32_t v;
    return k->b[B_OVERLAY] == OVERLAY_TIMED && tag_uint(m, TAG_OVERLAY, &v) && v != OVERLAY_TIMED;
}

/* This block of the zone, from a device or read for one, has what the last command asked for. */
static bool shows_command(const struct block *k, const struct coap_msg *m) {
    uint32_t v = 0;
    int16_t  c100;
    if (k->by_id
        && (!tag_uint(m, TAG_POWER, &v) || (v != 0) != (k->b[B_POWER] != 0)
            || (v != 0 && (!tag_c100(m, TAG_PROGRAM, &c100) || c100 != k->program)))) {
        return false;
    }
    return manual_is_same(manual_read(m), manual_of(k)) && !lacks_duration(k, m);
}

/* A command waits for its answer and this block does not show it: it is older. */
static bool older_than_command(uint8_t z, const struct coap_msg *m) {
    const struct block *k = block_of(z, false);
    return k != NULL && k->sends != 0 && !shows_command(k, m);
}

/* The owner reports a manual change or its end, h/<home>/z/<N>/overlay. It does so when somebody
 * changes it there, but also when it takes a command (docs/bridge.md, "Commands"), and maybe again
 * once it is back in reach. So what it had before the command says nothing of the command, and what
 * the command asked for is an answer to it. The rest is newer. */
static void owner_reports(uint8_t z, const struct coap_msg *m) {
    reports++;
    struct block *k = block_of(z, false);
    if (k == NULL) {
        zone_state(z, m, false);
        return;
    }
    const struct manual said = manual_read(m);
    const bool          held = is_held(k, said);
    const bool          old  = held || is_tried(k, said);
    /* Not what it had before, even if the command asks for the same: a command between the two may
     * still arrive. A scheduled target is not in the report. */
    const bool shown = (k->sends != 0 || k->state == BRIDGE_COMMAND_GIVEN_UP) && !held && !k->by_id
                       && manual_is_same(said, manual_of(k)) && !lacks_duration(k, m);
    if (old && !shown && k->sends != 0) {
        if (!held) {
            held_is(k, said);
        }
        k->ignored = true;
        return; /* the command goes on */
    }
    if (shown || !old) {
        k->sends = 0;
        state_is(k, shown ? BRIDGE_COMMAND_ARRIVED : BRIDGE_COMMAND_NOT_KNOWN);
    }
    if (m->code == CODE_PUT) {
        zone_state(z, m, false);
        k->changes = (uint8_t)(k->changes + (old || shown ? 0u : 1u));
    } else {
        /* Back to the schedule: the overlay ends, the rest stays. */
        k->b[B_OVERLAY] = 0;
        k->has |= (uint16_t)(1u << B_OVERLAY);
        k->has &= (uint16_t) ~(HAS_SETPOINT | (1u << B_ENABLE));
    }
    held_is(k, said.held != 0u ? said : manual_of(k));
}

/* Something newer than the last command, which may still wait. */
static void command_done(uint8_t z) {
    struct block *k = block_of(z, false);
    if (k) {
        k->sends = 0;
        state_is(k, BRIDGE_COMMAND_NOT_KNOWN);
    }
}

/* The zone's whole block, from its owner or for it. A heating zone is
 * added if it is new, and its owner put in it. */
static void owner_state(uint8_t z, uint8_t dev, const struct coap_msg *m) {
    uint32_t kind = 0;
    if (z != EXCHANGE_HOT_WATER && tag_uint(m, TAG_ZONE_KIND, &kind) ? kind != ZONE_HOT_WATER
                                                                     : heating_zone(z)) {
        member(dev, z); /* first, so that the zone is there to take the state */
    }
    struct block       *k     = block_of(z, true);
    const struct manual said  = manual_read(m);
    const bool          tells = k && k->sends == 0 && said.held != 0u;
    if (tells && !is_held(k, said)) {
        if (k->state == BRIDGE_COMMAND_GIVEN_UP && shows_command(k, m)) {
            state_is(k, BRIDGE_COMMAND_ARRIVED);
        } else if (k->state != BRIDGE_COMMAND_GIVEN_UP || !is_tried(k, said)) {
            state_is(k, BRIDGE_COMMAND_NOT_KNOWN);
        }
    }
    zone_state(z, m, true);
    if (tells) {
        held_is(k, said);
    }
}

/* Its owner itself says what it is on, unasked or asked. */
static void owner_tells(uint8_t z, uint8_t dev, const struct coap_msg *m) {
    struct block *k = block_of(z, false);
    if (older_than_command(z, m)
        || (k && k->sends != 0 && !k->by_id && is_held(k, manual_read(m)))) {
        return;
    }
    if (k && k->sends != 0) { /* its answer got lost, or is still to come */
        k->sends = 0;
        held_is(k, manual_read(m));
        state_is(k, BRIDGE_COMMAND_ARRIVED);
    }
    owner_state(z, dev, m);
}

/* A read by a device that holds the document. */
static bool has_etag(const struct coap_msg *m) {
    size_t         pos = 0, vl;
    unsigned       num = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num == COAP_OPT_ETAG && vl != 0) {
            return true;
        }
    }
    return false;
}

static bool is_request(const struct coap_msg *m) {
    return m->code >= CODE_GET && m->code <= CODE_DELETE;
}

void exchange_uplink_receive(const uint8_t  ipv6[16],
                             const uint8_t *coap,
                             size_t         len,
                             uint32_t       now_s) {
    struct coap_msg m;
    struct path     p;
    int             slot = device_slot_find(ipv6 + 8);
    if (slot < 0 || !coap_parse(coap, len, &m) || !is_request(&m) || !path_of(&m, &p)) {
        return;
    }
    uint8_t dev = (uint8_t)slot;
    if (p.n >= 2u && strcmp(p.seg[0], "d") == 0) {
        enum bridge_device_kind k = kind_of(p.seg[1]);
        if (k == BRIDGE_KIND_NONE) {
            return;
        }
        const struct bridge_device *d = bridge_device_get(dev);
        if (d->kind != (uint8_t)k) {
            device_zone_set(dev, d->zone, k);
        }
        (void)device_serial_set(dev, p.seg[1]);
        if (p.n == 3u && m.code == CODE_GET && strcmp(p.seg[2], "config") == 0) {
            if (has_etag(&m)) {
                system_cycle_read(dev, now_s);
            } else if (block_value(&m, OPT_BLOCK2) >> 4 == 0u) {
                system_blank_set(dev);
            }
            get_note(GET_CONFIG, dev, 0, &m);
            return;
        }
        if (p.n != 3u || m.code != CODE_PUT) {
            return;
        }
        uint32_t v;
        int16_t  c100;
        if (strcmp(p.seg[2], "sen") == 0) {
            if (tag_c100(&m, TAG_TEMP, &c100)) {
                int16_t raw;
                device_temp_set(dev, c100);
                int16_t known;
                /* Not while the bridge writes its documents: a report may
                 * still be from before the last one. It writes none before the
                 * offset is known. */
                if (k != BRIDGE_KIND_SENSOR
                    && (!(placed >> dev & 1u) || !bridge_device_offset_get(dev, &known))
                    && tag_c100(&m, TAG_TEMP_RAW, &raw)) {
                    system_readings_read(dev, c100, raw);
                }
            }
            if (tag_uint(&m, TAG_HUMIDITY, &v) && v <= 1000u) {
                device_humidity_set(dev, (uint16_t)(v * 10u));
            }
            if (tag_uint(&m, TAG_BATTERY, &v) && v <= 0xFFFFu) {
                device_battery_set(dev, (uint16_t)v, now_s);
            }
        } else if (strcmp(p.seg[2], "err") == 0 && tag_uint(&m, TAG_FAULT, &v)) {
            device_fault_set(dev, v);
        }
        return;
    }
    if (p.n < 4u || strcmp(p.seg[0], "h") != 0) {
        return;
    }
    system_home_read(p.seg[1]);
    if (strcmp(p.seg[2], "hvac") == 0) {
        uint8_t hot;
        int16_t c100;
        if (m.code != CODE_PUT) {
            return;
        }
        system_boiler_read(dev, m.payload, m.payload ? m.payload_len : 0u);
        if (p.n == 4u && strcmp(p.seg[3], "codes") == 0) {
            system_codes_read(dev, m.payload, m.payload ? m.payload_len : 0u);
        }
        if (tag_c100(&m, TAG_WATER_TEMP, &c100) && c100 >= 0 && c100 <= 10000
            && bridge_system_hot_water_device_get(&hot) && hot == dev
            && system_hot_water_max_get(dev) != 0) {
            water_from = dev;
            zone_hot_water_temp_set(true, c100);
        }
        return;
    }
    if (p.n == 5u && m.code == CODE_GET && strcmp(p.seg[2], "c") == 0
        && strcmp(p.seg[4], "config") == 0) {
        uint8_t c = zone_num(p.seg[3]);
        if (c != 0 && c <= BRIDGE_ZONE_NUMBER_MAX) {
            system_heats_set(dev, c);
            get_note(GET_CIRCUIT, dev, c, &m);
        }
        return;
    }
    if (p.n == 5u && m.code == CODE_PUT && strcmp(p.seg[2], "c") == 0
        && strcmp(p.seg[4], "act") == 0) {
        const uint8_t c = zone_num(p.seg[3]);
        system_heats_set(dev, c <= BRIDGE_ZONE_NUMBER_MAX ? c : 0);
        return;
    }
    if (p.n != 5u || strcmp(p.seg[2], "z") != 0) {
        return;
    }
    uint8_t z = zone_num(p.seg[3]);
    if (z == 0) {
        return;
    }
    /* Only the zone's owner sends these. The wall thermostat or the
     * wireless receiver can own the hot water's zone, which is not a heating zone,
     * so a device joins a zone from these only once the zone is known to
     * be a heating one. A valve or a sensor joins at once, as neither
     * drives the hot water. The device's document and the cloud's writes
     * place it otherwise. */
    uint8_t kind = bridge_device_get(dev)->kind;
    if (z == EXCHANGE_HOT_WATER) {
        system_hot_water_device_set(dev);
    }
    /* Every device of a zone reads its document, and so does the heat
     * source of each zone it heats, in which it need not be. */
    if (kind != BRIDGE_KIND_VALVE && kind != BRIDGE_KIND_SENSOR
        && strcmp(p.seg[4], "config") == 0) {
        return;
    }
    if (heating_zone(z)
        || (!kind_known(z) && (kind == BRIDGE_KIND_VALVE || kind == BRIDGE_KIND_SENSOR))) {
        member(dev, z);
    }
    uint32_t v;
    if (strcmp(p.seg[4], "act") == 0 && m.code == CODE_PUT) {
        owner_is(z, dev);
        int16_t c100;
        if (tag_c100(&m, TAG_ZONE_TEMP, &c100)) {
            zone_temp_set(z, c100); /* the hot water has no slot: nothing */
        }
        if (tag_uint(&m, TAG_DEMAND, &v) && bridge_device_get(dev)->zone == z) {
            device_demand_set(dev, v < 100u ? (uint8_t)v : 100u);
        }
    } else if (strcmp(p.seg[4], "overlay") == 0) {
        owner_is(z, dev);
        if (m.code == CODE_PUT || m.code == CODE_DELETE) {
            owner_reports(z, &m);
        }
        /* After a DELETE the cloud's next write to the zone carries the
         * program's setpoint (PROTOCOL.md:327-344). */
    } else if (strcmp(p.seg[4], "s") == 0 && m.code == CODE_GET) {
        get_note(GET_ZONE_STATE, dev, z, &m);
    } else if (strcmp(p.seg[4], "sched") == 0 && m.code == CODE_GET) {
        /* Sent only with 02b3 = 1 (PROTOCOL.md:559-564): this tells even
         * when the device's document is unchanged and comes as a 2.03. */
        device_slot_offline_set(dev, true);
    }
}

void exchange_downlink_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len) {
    struct coap_msg m;
    struct path     p;
    int             slot = device_slot_find(ipv6 + 8);
    if (slot < 0 || !coap_parse(coap, len, &m)) {
        return;
    }
    uint8_t dev = (uint8_t)slot;
    if (m.code == CODE_205) {
        for (unsigned i = 0; i < GETS_MAX; i++) {
            struct get *g = &gets[i];
            if (g->used && g->slot == dev && g->tkl == m.tkl
                && memcmp(g->token, m.token, m.tkl) == 0) {
                if (g->what == GET_CONFIG) {
                    config_doc(dev, &m, OPT_BLOCK2); /* each block is a GET of its own */
                } else if (g->what == GET_CIRCUIT) {
                    uint32_t b = block_value(&m, OPT_BLOCK2);
                    if (b >> 4 == 0u) {
                        system_circuit_read(dev,
                                            g->zone,
                                            m.payload,
                                            m.payload ? m.payload_len : 0u,
                                            (b & 8u) != 0u);
                    }
                } else {
                    owner_is(g->zone, dev);
                    if (!older_than_command(g->zone, &m)) {
                        owner_state(g->zone, dev, &m);
                    }
                }
                g->used = false;
                return;
            }
        }
        return;
    }
    if (m.code != CODE_PUT || !path_of(&m, &p) || p.n != 2u) {
        return;
    }
    if (strcmp(p.seg[0], "d") == 0 && strcmp(p.seg[1], "config") == 0) {
        config_doc(dev, &m, OPT_BLOCK1); /* the cloud's write, block by block */
        return;
    }
    if (strcmp(p.seg[0], "z") != 0 || strcmp(p.seg[1], "s") != 0
        || strncmp(p.query, "id=", 3) != 0) {
        return;
    }
    uint8_t z = zone_num(p.query + 3);
    if (z == 0) {
        return;
    }
    uint32_t kind = 0;
    /* The wall thermostat also gets the hot water zone's writes: they are
     * not its zone. */
    if (!(tag_uint(&m, TAG_ZONE_KIND, &kind) && kind == ZONE_HOT_WATER)) {
        member(dev, z);
    }
    owner_is(z, dev); /* the cloud writes the zone to its owner */
    command_done(z);
    zone_state(z, &m, true);
    struct block *k = block_of(z, false);
    if (k) {
        held_is(k, manual_of(k));
    }
}

void exchange_push_receive(const uint8_t  ipv6[16],
                           const uint8_t *coap,
                           size_t         len,
                           uint32_t       now_s) {
    struct coap_msg m;
    struct path     p;
    int             slot = device_slot_find(ipv6 + 8);
    (void)now_s;
    if (slot < 0 || !coap_parse(coap, len, &m) || m.code != CODE_PUT || !path_of(&m, &p)
        || p.n != 2u || strcmp(p.seg[0], "z") != 0 || strncmp(p.query, "lid=", 4) != 0) {
        return;
    }
    uint8_t             z = zone_num(p.query + 4);
    const struct block *k = z != 0 ? block_of(z, true) : NULL;
    if (k == NULL || owner_of(k) != (uint8_t)slot) {
        return;
    }
    if (strcmp(p.seg[1], "s") == 0) {
        counts.pushes++;
        owner_tells(z, (uint8_t)slot, &m);
    } else if (strcmp(p.seg[1], "p") == 0) {
        uint32_t v;
        int16_t  c100;
        counts.pushes++;
        if (tag_c100(&m, TAG_ZONE_TEMP, &c100)) {
            zone_temp_set(z, c100);
        }
        if (tag_uint(&m, TAG_DEMAND, &v) && bridge_device_get((uint8_t)slot)->zone == z) {
            device_demand_set((uint8_t)slot, v < 100u ? (uint8_t)v : 100u);
        }
    }
}

/* --- Commands (H3 step B) --------------------------------------------------------- */
/* The push's body: the block in the cloud's tag order (bridge/messaging/exchange.h
 * "Commands"). 9 tags of at most 2 bytes: 45 bytes. */
#define BODY_MAX EXCHANGE_BLOCK_MAX
static size_t body_of(const struct block *k, uint8_t out[BODY_MAX]) {
    size_t  n = 0;
    uint8_t c[2];
    (void)tlv_put(out, BODY_MAX, &n, TAG_HOME, &k->b[B_HOME], 1);
    (void)tlv_put(out, BODY_MAX, &n, TAG_6180, &k->b[B_6180], 1);
    (void)tlv_put(out, BODY_MAX, &n, TAG_ZONE_KIND, &k->b[B_KIND], 1);
    (void)tlv_put(out, BODY_MAX, &n, TAG_POWER, &k->b[B_POWER], 1);
    if (k->has & HAS_PROGRAM) {
        c[0] = (uint8_t)((uint16_t)k->program >> 8);
        c[1] = (uint8_t)k->program;
        (void)tlv_put(out, BODY_MAX, &n, TAG_PROGRAM, c, 2);
    }
    (void)tlv_put(out, BODY_MAX, &n, TAG_OVERLAY, &k->b[B_OVERLAY], 1);
    /* Without an overlay neither of its tags (PROTOCOL.md:1300). */
    if (k->b[B_OVERLAY] != 0u) {
        (void)tlv_put(out, BODY_MAX, &n, TAG_ENABLE, &k->b[B_ENABLE], 1);
    }
    if (k->b[B_OVERLAY] != 0u && k->b[B_ENABLE] != 0u && (k->has & HAS_SETPOINT)) {
        c[0] = (uint8_t)((uint16_t)k->setpoint >> 8);
        c[1] = (uint8_t)k->setpoint;
        (void)tlv_put(out, BODY_MAX, &n, TAG_SETPOINT, c, 2);
    }
    (void)tlv_put(out, BODY_MAX, &n, TAG_WINDOW, &k->b[B_WINDOW], 1);
    return n;
}

void exchange_zones_read(uint64_t devs) {
    placed = devs;
}

size_t exchange_state_get(uint8_t zone, uint8_t out[EXCHANGE_BLOCK_MAX]) {
    const struct block *k = zone != 0 ? block_of(zone, false) : NULL;
    if (k == NULL || (k->has & HAS_HEAD) != HAS_HEAD) {
        return 0;
    }
    return body_of(k, out);
}

bool exchange_state_create(uint8_t zone) {
    struct block *k = zone != 0 && zone != hot_water_zone ? block_of(zone, true) : NULL;
    if (k == NULL) {
        return false;
    }
    *k           = (struct block){.zone    = zone,
                                  .owner   = OWNER_NONE,
                                  .has     = HAS_HEAD | HAS_PROGRAM | (1u << B_OVERLAY),
                                  .program = 2000};
    k->b[B_HOME] = k->b[B_KIND] = k->b[B_POWER] = 1u;
    held_is(k, manual_of(k));
    return true;
}

void exchange_state_delete(uint8_t zone) {
    struct block *k = zone != 0 ? block_of(zone, false) : NULL;
    if (k) {
        *k = (struct block){.owner = OWNER_NONE};
    }
}

void exchange_save(uint8_t out[EXCHANGE_SAVE_LEN]) {
    memset(out, 0, EXCHANGE_SAVE_LEN);
    out[0]     = EXCHANGE_SAVE_VERSION;
    out[1]     = hot_water_zone;
    unsigned n = 0;
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        if (blocks[i].zone != 0 && (blocks[i].has & (1u << B_KIND)) && blocks[i].b[B_KIND] != 0) {
            out[2u + 2u * n] = blocks[i].zone;
            out[3u + 2u * n] = blocks[i].b[B_KIND];
            n++;
        }
    }
}

bool exchange_load(const uint8_t *in, size_t len) {
    if (len != EXCHANGE_SAVE_LEN || in[0] != EXCHANGE_SAVE_VERSION || in[1] > EXCHANGE_HOT_WATER) {
        return false;
    }
    bool hot_water_found = in[1] == 0;
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        uint8_t z = in[2u + 2u * i], kind = in[3u + 2u * i];
        if (z > EXCHANGE_HOT_WATER || (z == 0) != (kind == 0)) {
            return false;
        }
        for (unsigned j = 0; j < i; j++) { /* a zone once only */
            if (z != 0 && in[2u + 2u * j] == z) {
                return false;
            }
        }
        if (z != 0 && z == in[1]) {
            if (kind != ZONE_HOT_WATER) {
                return false;
            }
            hot_water_found = true;
        }
    }
    if (!hot_water_found) {
        return false;
    }
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        uint8_t       z = in[2u + 2u * i];
        struct block *k = z != 0 ? block_of(z, true) : NULL;
        if (k && !(k->has & (1u << B_KIND))) { /* what was heard since is newer */
            k->b[B_KIND] = in[3u + 2u * i];
            k->has |= (uint16_t)(1u << B_KIND);
        }
    }
    const struct block *h = in[1] != 0 ? block_of(in[1], false) : NULL;
    if (hot_water_zone == 0 && h && h->b[B_KIND] == ZONE_HOT_WATER) {
        hot_water_zone = in[1];
    }
    return true;
}

/* A free entry, else one already answered (kept for repeats only), else
 * the oldest; the message's own if it goes again. */
static void push_note(const struct block *k,
                      uint8_t             slot,
                      bool                ask,
                      uint16_t            mid,
                      const uint8_t       token[TOKEN_LEN],
                      uint32_t            now_s) {
    struct push *p = NULL;
    for (unsigned i = 0; i < PUSHES_MAX && p == NULL; i++) {
        struct push *e = &pushes[i];
        if (e->used && e->slot == slot && e->mid == mid
            && memcmp(e->token, token, TOKEN_LEN) == 0) {
            e->sent_s = now_s;
            return;
        }
    }
    for (unsigned i = 0; i < PUSHES_MAX && p == NULL; i++) {
        struct push *e = &pushes[(push_next + i) % PUSHES_MAX];
        if (!e->used || (uint32_t)(now_s - e->sent_s) > PUSH_KEEP_S) {
            p = e;
        }
    }
    for (unsigned i = 0; i < PUSHES_MAX && p == NULL; i++) {
        struct push *e = &pushes[(push_next + i) % PUSHES_MAX];
        if (e->answered) {
            p = e;
        }
    }
    if (p == NULL) {
        p = &pushes[push_next];
    }
    push_next = ((unsigned)(p - pushes) + 1u) % PUSHES_MAX;
    *p        = (struct push){
               .used = true, .ask = ask, .slot = slot, .zone = k->zone, .mid = mid, .sent_s = now_s};
    memcpy(p->token, token, TOKEN_LEN);
}

static uint16_t mid_new(uint8_t token[TOKEN_LEN]) {
    board_random_get(token, TOKEN_LEN);
    if (!mid_seeded) {
        uint8_t m2[2];
        board_random_get(m2, sizeof m2);
        mid_next   = (uint16_t)(m2[0] << 8 | m2[1]);
        mid_seeded = true;
    }
    return mid_next++;
}

/* The zone's block to its owner, or with ask a read of the owner's. */
static bool send_block(
    const struct block *k, bool ask, uint16_t mid, const uint8_t token[TOKEN_LEN], uint32_t now_s) {
    static const uint8_t port[2] = {0xFF, 0xFF}; /* Uri-Port, as the cloud's writes */
    static const uint8_t cf      = CF_OCTET_STREAM;
    uint8_t              z = k->zone, slot = owner_of(k), iid[8];
    char                 q[8] = "lid=";
    char                *num  = q + 4;
    if (slot == OWNER_NONE || !device_slot_iid_get(slot, iid)) {
        return false;
    }
    z = z == EXCHANGE_HOT_WATER ? 0u : z;
    if (k->by_id && !ask) {
        memcpy(q, "id=", 4);
        num = q + 3;
    }
    num[0] = z >= 10u ? (char)('0' + z / 10u) : (char)('0' + z);
    num[1] = z >= 10u ? (char)('0' + z % 10u) : 0;
    uint8_t            buf[4u + TOKEN_LEN + 32u + 1u + BODY_MAX];
    struct coap_writer w;
    coap_begin(&w, buf, sizeof buf, 0 /* CON */, ask ? CODE_GET : CODE_PUT, mid, token, TOKEN_LEN);
    coap_option(&w, OPT_URI_PORT, port, sizeof port);
    coap_option(&w, OPT_URI_PATH, "z", 1);
    coap_option(&w, OPT_URI_PATH, "s", 1);
    if (!ask) {
        coap_option(&w, OPT_CONTENT_FORMAT, &cf, 1);
    }
    coap_option(&w, OPT_URI_QUERY, q, strlen(q));
    if (!ask) {
        uint8_t body[BODY_MAX];
        coap_payload(&w, body, body_of(k, body));
    }
    if (w.overflow || !core_message_send(iid, 0, buf, w.len)) {
        return false;
    }
    push_note(k, slot, ask, mid, token, now_s);
    return true;
}

/* The numbers that start the relay (freedo docs/PROTOCOL.md:680). */
static bool is_relay_interface(uint16_t id) {
    return id == 1u || id == 5u || id == 6u || id == 7u || id == 9u;
}

/* The block can still have a temperature from before: from a boiler that takes less now, or from
 * OpenTherm at a device that is a relay now. */
static void water_setpoint_check(struct block *nb) {
    const struct bridge_hot_water *h = bridge_hot_water_get();
    uint16_t                       interface;
    if (h == NULL || nb->zone != hot_water_zone || !(nb->has & HAS_SETPOINT)) {
        return;
    }
    if (h->max_c100 == 0) {
        if (bridge_device_interface_get(nb->owner, &interface) && is_relay_interface(interface)) {
            nb->has &= (uint16_t)~HAS_SETPOINT;
        }
    } else if (nb->setpoint > h->max_c100) {
        nb->setpoint = h->max_c100;
    } else if (nb->setpoint < BRIDGE_HOT_WATER_C100_MIN) {
        nb->setpoint = BRIDGE_HOT_WATER_C100_MIN;
    }
}

/* A new message with the block nb, which then is the zone's: a second one
 * before the owner's report builds on this one. */
static bool send_new(struct block *k, struct block *nb, bool keep_back, uint32_t now_s) {
    water_setpoint_check(nb);
    uint8_t iid[8];
    nb->mid = mid_new(nb->token);
    if (keep_back ? !device_slot_iid_get(owner_of(nb), iid)
                  : !send_block(nb, false, nb->mid, nb->token, now_s)) {
        return false;
    }
    if (k->state == BRIDGE_COMMAND_SENDING || k->state == BRIDGE_COMMAND_GIVEN_UP) {
        const struct manual was = manual_of(k);
        nb->tried               = was.held & 0xFu;
        nb->tried_c100          = was.c100;
    }
    nb->ignored   = false;
    nb->kept_back = keep_back;
    nb->sends     = 1;
    nb->due_s     = now_s + SEND_GAP_S;
    *k            = *nb;
    state_is(k, BRIDGE_COMMAND_SENDING);
    return true;
}

bool exchange_command_send(
    uint8_t zone, enum bridge_command what, int32_t value, unsigned how, uint32_t now_s) {
    uint8_t z = zone == 0 && what != BRIDGE_COMMAND_MODE ? hot_water_zone : zone;
    if (z == 0) {
        return false;
    }
    struct block *k = block_of(z, false);
    if (k == NULL || (k->has & HAS_HEAD) != HAS_HEAD) {
        return false;
    }
    /* The new block: an overlay of the manual kind, as the wheel makes, or of the timed one. */
    struct block nb = *k;
    nb.b[B_OVERLAY] = (how & EXCHANGE_TIMED) != 0u ? OVERLAY_TIMED : OVERLAY_MANUAL;
    nb.has |= (uint16_t)((1u << B_OVERLAY) | (1u << B_ENABLE));
    const struct bridge_zone      *r     = bridge_zone_get(z);
    const struct bridge_hot_water *h     = bridge_hot_water_get();
    const int16_t                  water = h != NULL ? h->max_c100 : 0; /* 0: a relay */
    switch (what) {
        case BRIDGE_COMMAND_TARGET:
            if (z == hot_water_zone
                    ? value < BRIDGE_HOT_WATER_C100_MIN || value > water
                    : value < BRIDGE_TARGET_C100_MIN || value > BRIDGE_TARGET_C100_MAX) {
                return false;
            }
            /* A new target turns the zone on, as in tado's app. */
            nb.b[B_ENABLE] = 1u;
            nb.setpoint    = (int16_t)value;
            nb.has |= HAS_SETPOINT;
            break;
        case BRIDGE_COMMAND_MODE:
            nb.b[B_ENABLE] = value != 0 ? 1u : 0u;
            if (value != 0) {
                if (r == NULL) {
                    return false;
                }
                nb.setpoint = r->target_c100;
                nb.has |= HAS_SETPOINT;
            }
            break;
        case BRIDGE_COMMAND_HOT_WATER:
            nb.b[B_ENABLE] = value != 0 ? 1u : 0u;
            if (value != 0 && water != 0) {
                nb.setpoint = h->target_c100;
                nb.has |= HAS_SETPOINT;
            }
            break;
        default:
            return false;
    }

    nb.by_id = false;
    nb.changes++;
    return send_new(k, &nb, (how & EXCHANGE_KEEP_BACK) != 0u, now_s);
}

/* The block of a zone as the commands number it, 0 the hot water's. */
static struct block *known_block(uint8_t zone) {
    const uint8_t z = zone == 0 ? hot_water_zone : zone;
    struct block *k = z != 0 ? block_of(z, false) : NULL;
    return k && (k->has & HAS_HEAD) == HAS_HEAD ? k : NULL;
}

enum bridge_command_state exchange_command_state_get(uint8_t zone) {
    const struct block *k = known_block(zone);
    return k ? (enum bridge_command_state)k->state : BRIDGE_COMMAND_NOT_KNOWN;
}

void exchange_command_go(uint8_t zone, uint32_t now_s) {
    struct block *k = known_block(zone);
    if (k != NULL && k->sends != 0 && k->kept_back) {
        k->kept_back = false;
        k->due_s     = now_s + (send_block(k, false, k->mid, k->token, now_s) ? SEND_GAP_S : 1u);
    }
}

bool exchange_program_get(uint8_t zone, struct exchange_program *p) {
    const struct block *k = known_block(zone);
    if (k == NULL) {
        return false;
    }
    const struct bridge_hot_water *h = bridge_hot_water_get();
    const struct manual            m = manual_of(k);
    /* A relay's hot water has none, whatever its device names. */
    const bool has =
        (m.held & HELD_SETPOINT) != 0u && (zone != 0 || (h != NULL && h->max_c100 != 0));
    *p = (struct exchange_program){.on          = k->b[B_POWER] != 0,
                                   .c100_known  = (k->has & HAS_PROGRAM) != 0,
                                   .c100        = k->program,
                                   .manual      = (m.held & HELD_MANUAL) != 0u,
                                   .manual_on   = (m.held & HELD_ON) != 0u,
                                   .manual_c100 = has ? m.c100 : 0,
                                   .timed       = k->b[B_OVERLAY] == OVERLAY_TIMED,
                                   .changes     = k->changes,
                                   .settled     = k->sends == 0 && !k->unsure};
    return true;
}

bool exchange_program_set(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s) {
    struct block *k = known_block(zone);
    if (k == NULL) {
        return false;
    }
    struct block nb = *k;
    nb.b[B_HOME]    = 1u;
    nb.b[B_POWER]   = on;
    if (on) {
        nb.program = c100;
        nb.has |= HAS_PROGRAM;
    }
    if (resume) {
        nb.b[B_OVERLAY] = 0;
        nb.has |= (uint16_t)(1u << B_OVERLAY);
        nb.has &= (uint16_t) ~(HAS_SETPOINT | (1u << B_ENABLE));
    }
    nb.by_id = true;
    if (!send_new(k, &nb, false, now_s)) {
        return false;
    }
    /* What the zone is on now, unless a manual change stands. */
    if (zone == 0 && on) {
        zone_hot_water_program_set(c100);
    }
    if (nb.b[B_OVERLAY] == 0 && zone == 0) {
        (void)zone_hot_water_set(on);
        if (on) {
            zone_hot_water_target_set(c100);
        }
    } else if (nb.b[B_OVERLAY] == 0) {
        (void)zone_mode_set(zone, on);
        if (on) {
            (void)zone_target_set(zone, c100);
        }
    }
    return true;
}

static void given_up(struct block *k, uint32_t now_s) {
    counts.given_up++;
    k->sends = 0;
    ask_again(k, now_s);
    state_is(k, BRIDGE_COMMAND_GIVEN_UP);
}

/* The answer to a command, or to a read. */
static void answered(const struct push *p, const struct coap_msg *m, uint32_t now_s) {
    struct block *k = block_of(p->zone, false);
    if (p->ask) {
        if (m->code == CODE_205 && m->payload_len != 0 && k && owner_of(k) == p->slot
            && !older_than_command(p->zone, m)) {
            counts.told++;
            owner_tells(p->zone, p->slot, m);
        }
        return;
    }
    if (k == NULL || k->sends == 0 || k->mid != p->mid
        || memcmp(k->token, p->token, TOKEN_LEN) != 0) {
        return; /* a newer command took its place */
    }
    if (m->code == CODE_EMPTY) {
        k->due_s = now_s + 8u * SEND_GAP_S; /* it has it; its answer follows */
    } else if (m->code == COAP_UNAVAILABLE) {
        k->mid = mid_new(k->token); /* the device would only repeat its answer */
    } else if (m->code >> 5 == 2u) {
        k->sends = 0;
        if (k->ignored) { /* or somebody set it back there, after it took the command */
            ask_again(k, now_s + SEND_GAP_S); /* it does not take a command at once */
        }
        held_is(k, manual_of(k));
        state_is(k, BRIDGE_COMMAND_ARRIVED);
    } else {
        given_up(k, now_s);
    }
}

static void ask_zones(uint32_t now_s) {
    if ((int32_t)(now_s - ask_next_s) < 0) {
        return;
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) { /* the layout's zones */
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r && r->zone != 0) {
            (void)block_of(r->zone, true);
        }
    }
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        struct block *k = &blocks[i];
        if (k->zone == 0 || k->sends != 0 || owner_of(k) == OWNER_NONE
            || ((k->has & HAS_HEAD) == HAS_HEAD && !k->unsure)
            || (k->ask_s != 0 && (int32_t)(now_s - k->ask_s) < 0)) {
            continue;
        }
        uint8_t  token[TOKEN_LEN];
        uint16_t mid = mid_new(token);
        ask_next_s   = now_s + ASK_GAP_S;
        if (send_block(k, true, mid, token, now_s)) {
            counts.asked++;
            k->asks  = k->asks < ASK_QUICK ? (uint8_t)(k->asks + 1u) : k->asks;
            k->ask_s = now_s + (k->asks < ASK_QUICK ? ASK_AGAIN_S : ASK_SLOW_S);
        } else {
            k->ask_s = now_s + ASK_AGAIN_S; /* let another zone go first */
        }
        return;
    }
}

void exchange_poll(uint32_t now_s, bool ask) {
    for (unsigned i = 0; i < BLOCKS_MAX; i++) {
        struct block *k = &blocks[i];
        if (k->zone == 0 || k->sends == 0 || (int32_t)(now_s - k->due_s) < 0) {
            continue;
        }
        if (k->sends >= SENDS_MAX) {
            given_up(k, now_s);
        } else if (send_block(k, false, k->mid, k->token, now_s)) {
            counts.resent++;
            k->kept_back = false;
            k->due_s     = now_s + (SEND_GAP_S << (k->sends < 3u ? k->sends : 3u));
            k->sends++;
        } else {
            k->due_s = now_s + SEND_GAP_S; /* the radio queue is full */
        }
    }
    if (ask) {
        ask_zones(now_s);
    }
    device_battery_update(now_s);
    device_reach_update(now_s);
    uint8_t hot;
    (void)bridge_system_hot_water_device_get(&hot); /* BRIDGE_DEVICE_NONE too if not learned */
    zone_hot_water_reach_update(hot);
    zone_hot_water_max_set(system_hot_water_max_get(hot));
    if (hot != water_from || system_hot_water_max_get(hot) == 0) {
        zone_hot_water_temp_set(false, 0); /* another device's, or a relay now */
    }
}

bool exchange_reply_receive(const uint8_t  ipv6[16],
                            const uint8_t *coap,
                            size_t         len,
                            uint32_t       now_s) {
    struct coap_msg m;
    int             slot = device_slot_find(ipv6 + 8);
    if (slot < 0 || !coap_parse(coap, len, &m) || is_request(&m)) {
        return false;
    }
    for (unsigned i = 0; i < PUSHES_MAX; i++) {
        struct push *p = &pushes[i];
        if (!p->used) {
            continue;
        }
        if ((uint32_t)(now_s - p->sent_s) > PUSH_KEEP_S) {
            p->used = false;
            continue;
        }
        if (p->slot != (uint8_t)slot) {
            continue;
        }
        bool ack = !p->acked && m.type == TYPE_ACK && m.mid == p->mid;
        bool tok =
            m.code != CODE_EMPTY && m.tkl == TOKEN_LEN && memcmp(m.token, p->token, TOKEN_LEN) == 0;
        if (ack || tok) {
            /* An empty ACK leaves the separate response to come; an answer,
             * piggybacked or separate, is kept for its repeats. */
            p->acked = p->acked || m.type == TYPE_ACK;
            if (!p->answered) {
                p->answered = m.code != CODE_EMPTY;
                answered(p, &m, now_s);
            }
            if (m.type == 0u /* CON: a separate response, or its repeat */) {
                uint8_t a[4] = {
                    0x60u /* ACK, no token */, CODE_EMPTY, (uint8_t)(m.mid >> 8), (uint8_t)m.mid};
                (void)core_message_send(ipv6 + 8, 0, a, sizeof a);
            }
            return true;
        }
    }
    return false;
}
