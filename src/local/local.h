#ifndef LOCAL_H
#define LOCAL_H

/* The one interface of the local framework (src/local) for what shows it:
 * a local protocol, such as HomeKit or Matter, and the status page (src/status)
 * (docs/local-framework.md).
 * They include this header and nothing else of src/local, which
 * tests/host/check_layers.sh checks.
 *
 *   Read       what the home does and how it is set up;
 *   Command    what the owner wants now: a target, off, back to the schedule;
 *   Configure  how the home is set up: schedules, time zone, zones, offsets.
 *
 * Below it are two parts. The local model (model/) knows the home,
 * in every image: what the devices report, what a room shows, what was
 * learned, and the store. It implements the reads and commands here itself.
 * The local coordinator (coordinator/) runs the home where there is no
 * server, over the model. It is reached through local_configure.c, so
 * beside a server nothing of it is in the image. The model never uses
 * the coordinator; local_port.c joins the two.
 *
 * Whoever decides the zones owns how the home is set up (docs/local-framework.md,
 * "Schedules"). With a server nothing in the devices' protocol sends a
 * change of that up to it, so configuring answers LOCAL_NOT_HERE and
 * changes nothing, and a read of it answers what was seen of the server's,
 * or LOCAL_NOT_KNOWN: so far that is each zone's scheduled target, and
 * never a whole schedule or the time zone.
 *
 * Zones go by tado's number, 0 for the hot water, rooms also by their slot,
 * and devices by the device list's slot. Net task only, except
 * local_protocol_reset_request(). Hardware independent; host tests
 * tests/host/test_zone_model.c and test_local_configure.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Rooms, devices and hot water ------------------------------------------ */
#define ZONE_ROOMS_MAX   16u
#define ZONE_DEVICES_MAX 64u
#define ZONE_NUM_MAX     99u /* tado numbers a home's zones from 1 */
#define ZONE_NAME_MAX    24u /* a room's name with its NUL */

/* Change bits, one per value the local protocol can be told about. A
 * room's and a device's are kept apart: a room's go to its thermostat, a
 * device's to its sensor. */
#define ZONE_CH_TEMP     (1u << 0) /* room or device: current temperature */
#define ZONE_CH_HUMIDITY (1u << 1) /* room or device */
#define ZONE_CH_BATTERY  (1u << 2) /* device: battery level or low */
#define ZONE_CH_SETPOINT (1u << 3) /* room: target temperature */
#define ZONE_CH_MODE     (1u << 4) /* room: heat, off, or following its schedule */
#define ZONE_CH_HEATING  (1u << 5) /* room: heating now */
#define ZONE_CH_ON       (1u << 6) /* hot water on */
#define ZONE_CH_DEMAND   (1u << 7) /* room: heating demand */

#define ZONE_DEV_NONE    0xFFu /* no device: a room's measuring device unknown */
#define ZONE_DEMAND_NONE 0xFFu /* no demand reported yet */

struct zone_room {
    bool     used;
    uint8_t  zone;      /* tado zone number, from 1; kept after the room is freed */
    uint8_t  gen;       /* 0 or 1, flips when the slot is given to another zone */
    bool     heat;      /* the zone's mode is heat, not off */
    bool     heating;   /* its demand is above 0 */
    bool     follows;   /* it follows its schedule, under no manual change; never with a server */
    uint8_t  demand;    /* 0-100 %, the measuring device's 40a0; 0 until reported */
    uint8_t  measuring; /* the zone's owner, its measuring device; ZONE_DEV_NONE */
    uint8_t  flags;     /* ZONE_ROOM_* */
    int16_t  setpoint_c100;  /* 0.01 °C */
    int16_t  temp_c100;      /* from the measuring device, see zone_view_room_temp_from() */
    int16_t  zone_temp_c100; /* the zone's own 4060, where a report carries it */
    uint16_t humidity_p100;
    uint8_t  changed;
    char     name[ZONE_NAME_MAX];
};
#define ZONE_ROOM_HAS_TEMP      0x01u /* temp_c100 holds a reading */
#define ZONE_ROOM_HAS_HUMIDITY  0x02u
#define ZONE_ROOM_HAS_ZONE_TEMP 0x04u

/* What a device is, for its name and model. */
enum zone_kind {
    ZONE_KIND_NONE, /* not shown */
    ZONE_KIND_VALVE,
    ZONE_KIND_WALL,
    ZONE_KIND_SENSOR,
};

struct zone_device {
    uint8_t  zone; /* 0: in none */
    uint8_t  kind; /* enum zone_kind */
    uint8_t  flags;
    uint8_t  changed;
    int16_t  temp_c100;     /* 0.01 °C; 0 until the first report */
    uint16_t humidity_p100; /* 0.01 % */
    /* The highest battery voltage of this period and of the one before
     * (ZONE_BATTERY_PERIOD_S), in ZONE_BATTERY_UNIT_MV; 0: none. */
    uint8_t battery[2];
    /* The last heating demand the device reported (40a0), 0-100 %, or
     * ZONE_DEMAND_NONE. A zone has one demand, worked out by its owner
     * (freedo docs/PROTOCOL.md:1409-1411), and the room takes it from its
     * measuring device; the others' are kept for a local protocol that
     * wants them. */
    uint8_t demand;
};
#define ZONE_DEV_LOW          0x01u /* battery low: ZONE_DEV_VOLT_LOW or ZONE_DEV_MOTOR_LOW */
#define ZONE_DEV_HAS_TEMP     0x04u /* a temperature was reported */
#define ZONE_DEV_HAS_HUMIDITY 0x08u
#define ZONE_DEV_VOLT_LOW     0x10u /* the voltage fell under the low level (and has not cleared) */
#define ZONE_DEV_MOTOR_LOW    0x20u /* the valve reported a low voltage under motor load */

struct zone_hot_water {
    bool    used;
    bool    on;
    uint8_t changed;
};

/* --- Read: rooms ----------------------------------------------------------- */
/* The zone, or NULL. */
const struct zone_room *zone_model_room(uint8_t zone);
/* The i-th slot, used or not; NULL if i >= ZONE_ROOMS_MAX. */
const struct zone_room *zone_model_slot(size_t i);

/* The change bits of the i-th slot, cleared. */
uint8_t zone_model_take(size_t i);

/* Where a room's temperature comes from, in this order: its measuring
 * device's reading; the zone temperature 4060, where a report carries it;
 * the first device of the room (in slot order) that has reported one. So a
 * room never shows a value that no device measured. The humidity follows
 * the same order without the zone's own. A value whose source goes away
 * keeps its last reading. The room's demand is its measuring device's, or
 * with none known, the first device's that reported one; it heats while
 * the demand is above 0. */
enum zone_temp_from { ZONE_FROM_NONE, ZONE_FROM_MEASURING, ZONE_FROM_ZONE, ZONE_FROM_MEMBER };
enum zone_temp_from zone_view_room_temp_from(uint8_t zone);

/* Whether the i-th slot's room is shown: used, with a device shown. */
bool zone_view_room_shown(size_t i);

/* --- Read: devices --------------------------------------------------------- */
/* The device, or NULL if dev >= ZONE_DEVICES_MAX. */
const struct zone_device *zone_model_device(uint8_t dev);
/* Its slot is a device of the network, not one that was removed. */
bool local_device_present(uint8_t dev);

/* Whether the device is shown: it has a kind and a known room. */
bool zone_view_device_shown(uint8_t dev);

/* A device's name with its NUL: its room's, a label and a number. */
#define ZONE_DEVICE_NAME_MAX (ZONE_NAME_MAX + 24u)
/* The device's name: as the stock bridge names it, "tado", its model and
 * its serial ("tado Smart Radiator Thermostat VA0123456789"), once its
 * serial is known. Until then its room's name and its kind ("Lounge
 * valve"), with a number from the second of a kind in a room ("Lounge
 * valve 2"). An empty string if it is not shown. */
void zone_view_device_name(uint8_t dev, char *buf, size_t n);
/* The device's model, by kind ("Smart Radiator Thermostat"). */
const char *zone_view_device_model(uint8_t dev);

/* The battery level, 0-100 %: 100 before the first reading (0 if low);
 * 100 for a device of no known kind. */
uint8_t zone_model_device_battery_pct(uint8_t dev);
/* tado's serial. */
#define ZONE_SERIAL_MAX 14u /* with its NUL */
/* The serial, NUL ended within n, or false while none is known. */
bool zone_model_device_serial(uint8_t dev, char *buf, size_t n);
/* The device's own change bits, cleared; 0 if it is not shown. A room's
 * come from zone_model_take(). */
uint8_t zone_model_device_take(uint8_t dev);

/* --- Read: hot water ------------------------------------------------------- */
const struct zone_hot_water *zone_model_hot_water(void); /* NULL if none */
uint8_t                      zone_model_hot_water_take(void);

/* --- Read: what was learned of the network --------------------------------- */
/* False if not learned. */
bool local_learn_offset(uint8_t dev, int16_t *c100);
bool local_learn_interface(uint8_t dev, uint16_t *id);
/* A slot, or ZONE_DEV_NONE: not learned. */
uint8_t local_learn_source_get(void);
/* False if not learned; *dev is ZONE_DEV_NONE if nothing drives it. */
bool local_learn_hot_water_get(uint8_t *dev);
/* The circuit's number, or 0, and its document. */
uint8_t local_learn_circuit_get(const uint8_t **doc, size_t *n);

/* What is still missing. Devices by slot, rooms by the model's slot. */
struct local_learn_missing {
    unsigned devices; /* heard, of a known kind and still in the network */
    bool     home;
    bool     circuit;      /* only with a wall thermostat */
    bool     circuit_long; /* seen, but too long to keep */
    bool     source;       /* only with a wall thermostat */
    bool     hot_water;    /* the same */
    uint64_t zone;         /* valves and sensors in no zone, but blank ones */
    uint64_t offset;
    uint64_t interface; /* wall thermostats */
    uint32_t measuring; /* rooms whose measuring device was not heard */
};
/* True if something is, or no device was heard yet. */
bool local_learn_missing(struct local_learn_missing *out);

/* --- Read: the whole ------------------------------------------------------- */
/* A hash of what is shown (the rooms and devices shown, their slots,
 * generations, kinds, names and serials, the hot water). A protocol
 * that lists them once tells its controllers when it differs from the last
 * start's. */
uint32_t zone_view_config_hash(void);
/* The flash holds everything that is kept. */
bool local_saved(void);
/* Records written since the flash was blank: each erased one of the two
 * sectors. */
uint32_t local_kvs_writes(void);

/* --- Command --------------------------------------------------------------- */
/* The model takes the new value at once, so a read that follows sees it, and
 * passes it on towards the devices; the next report confirms or corrects
 * it. False, the value unchanged, if the zone is unknown or it could not be
 * sent. A new target or mode is a manual
 * change; ZONE_CMD_RESUME ends it, for a room with a
 * schedule (its value is not used), which then sets the target. Zone 0 is
 * the hot water. */
enum zone_command { ZONE_CMD_SETPOINT, ZONE_CMD_MODE, ZONE_CMD_HOT_WATER, ZONE_CMD_RESUME };
bool zone_model_command(uint8_t zone, enum zone_command what, int32_t value);

/* --- Configure: what it answers ----------------------------------- */
/* 1 if this image owns the schedules and the zones. Fixed by the build, so a
 * protocol can leave out what it could never do. */
#if defined(SERVER_MODE_NONE) && SERVER_MODE_NONE
#define LOCAL_CONFIGURABLE 1
#else
#define LOCAL_CONFIGURABLE 0
#endif

enum local_rc {
    LOCAL_OK,
    LOCAL_NOT_HERE,  /* configuring: a server decides this */
    LOCAL_NOT_KNOWN, /* a read: not seen yet, or a server has it and does not tell */
    LOCAL_BUSY,      /* the flash is being read or written: ask again */
    LOCAL_NO_ZONE,
    LOCAL_NO_SCHEDULE,
    LOCAL_NO_DEVICE,    /* not in the network, or not of a known kind */
    LOCAL_NO_TIME_ZONE, /* set it first: a home must not heat hours out */
    LOCAL_INVALID,      /* not a schedule, a rule, a name or an offset that can be taken */
    LOCAL_NOT_KEPT,     /* the flash refused it, or cannot be read */
    LOCAL_NOT_IN_ZONE,  /* the measuring device must be of the zone */
    LOCAL_FULL,         /* no room for another zone, or another device in it */
    LOCAL_HAS_DEVICES,  /* move them first: a device cannot be told to have no zone */
    LOCAL_WALL,         /* a wall thermostat that does not drive the boiler */
    LOCAL_UNKNOWN_KIND, /* a device has not said yet what it is, or is a receiver */
    LOCAL_NOT_LEARNED,  /* something a device would lose is not known yet */
};

/* --- Read: the schedule now ------------------------------------------------ */
/* What the zone's schedule says at the moment, whoever runs it, as the
 * zone's state holds it. No change bit tells of it: under a manual change
 * the room's own target stays as it was. */
struct local_schedule_now {
    bool    on;
    bool    c100_known; /* a zone that is off may not say */
    int16_t c100;       /* 0.01 C */
    bool    manual;     /* a manual change stands over it */
};
enum local_rc local_schedule_now(uint8_t zone, struct local_schedule_now *s);

/* --- Configure: schedules -------------------------------------------------- */
/* A zone's schedule is its whole week: one or more day programs, one after
 * the other, each
 *   days u8, bit 0 Monday to bit 6 Sunday | n u8 | n blocks of 3 bytes.
 * A block, little endian: bits 0-10 the minute it starts at, bits 11-20 the
 * target in 0.1 C, 0 for off, the rest 0. The programs cover the seven days,
 * each once. A program starts at minute 0 and its blocks come in order. A
 * room takes 5 to 25 C, the hot water 30 to 65 C. */
#define LOCAL_SCHEDULE_BLOCKS_MAX 12u
#define LOCAL_SCHEDULE_MAX        (7u * (2u + 3u * LOCAL_SCHEDULE_BLOCKS_MAX))
static inline void local_schedule_block(uint8_t out[3], unsigned minute, unsigned c10) {
    uint32_t v = minute | (uint32_t)c10 << 11;
    out[0]     = (uint8_t)v;
    out[1]     = (uint8_t)(v >> 8);
    out[2]     = (uint8_t)(v >> 16);
}

/* The write follows: local_schedule_get() is LOCAL_BUSY until it is done, and
 * then says what the zone has. The schedule before stays if it fails. */
enum local_rc local_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n);
enum local_rc local_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n);
/* The zone keeps the target it has. */
enum local_rc local_schedule_clear(uint8_t zone);
/* When a manual change ends: once it is changed, else at the next block,
 * which is what a zone with a new schedule has. */
enum local_rc local_schedule_until_changed_set(uint8_t zone, bool on);
enum local_rc local_schedule_until_changed_get(uint8_t zone, bool *on);
/* True once after the zone's schedule or that setting may have changed, or a
 * write of its schedule failed. */
bool local_schedule_take(uint8_t zone);
/* How many zones have one here; 0 beside a server. */
unsigned local_schedule_count(void);

/* --- Configure: time zone -------------------------------------------------- */
/* The home's rule for local and summer time, in the POSIX form that the
 * time zone database gives for each place: GMT0BST,M3.5.0/1,M10.5.0. */
#define LOCAL_TIME_ZONE_MAX 48u /* with its NUL */
enum local_rc local_time_zone_set(const char *rule, uint32_t now_ms);
/* LOCAL_NO_TIME_ZONE while none is set. */
enum local_rc local_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]);
/* True once after it changed. */
bool local_time_zone_take(void);

/* --- Configure: zones ------------------------------------------------------ */
/* What a change is refused with whatever its zone, or LOCAL_OK. The zones
 * and devices are read from the model, a device's offset from
 * local_learn_offset(). A change to what is shown changes
 * zone_view_config_hash(). */
enum local_rc local_zones_ready(void);
enum local_rc local_zone_create(const char *name, uint8_t *zone);
enum local_rc local_zone_rename(uint8_t zone, const char *name);
enum local_rc local_zone_delete(uint8_t zone);
/* Puts the device in the zone, out of the one it is in. */
enum local_rc local_zone_assign(uint8_t dev, uint8_t zone);
/* The device that measures for the zone. */
enum local_rc local_zone_measuring(uint8_t zone, uint8_t dev);
/* The device's temperature offset, 0.01 C, at most 10 C either way. */
enum local_rc local_device_offset(uint8_t dev, int16_t c100);

/* --- Keep: a protocol's own state ------------------------------------------ */
/* A protocol keeps its keys, pairings and the like in the framework's store
 * (model/local_kvs.h), under domains of its own: any but
 * LOCAL_KEEP_DOMAIN, which is the framework's. What it sets is written to
 * the flash soon after, and read from RAM. */
#define LOCAL_KEEP_DOMAIN 0x01u
/* The store is loaded. */
bool local_kvs_ready(void);
/* *found: the key exists; then up to max bytes of its value are copied and
 * *len (if not NULL) is its full length. False only if not ready. */
bool local_kvs_get(uint8_t domain, uint8_t key, void *out, size_t max, size_t *len, bool *found);
/* False if not ready, the value is too long, or the arena is full. */
bool local_kvs_set(uint8_t domain, uint8_t key, const void *val, size_t len, uint32_t now_ms);
bool local_kvs_remove(uint8_t domain, uint8_t key, uint32_t now_ms);
bool local_kvs_purge(uint8_t domain, uint32_t now_ms);
/* Calls fn for each key of the domain, in arena order, until it returns
 * false. fn may remove the key it is given, nothing else. */
bool local_kvs_each(uint8_t domain, bool (*fn)(void *ctx, uint8_t key), void *ctx);
/* A reset, in the three steps of model/local_kvs.h: the protocol asks
 * for its domains to be dropped, LOCAL_KEEP_DOMAIN too for a factory reset,
 * then drops them at its next pass once it is pending. Once it is applied
 * the bridge restarts. */
void local_kvs_reset_request(const uint8_t *drop, size_t n);
bool local_kvs_reset_pending(void);
void local_kvs_reset_apply(uint32_t now_ms);
bool local_kvs_reset_applied(void);

/* --- What a protocol provides ---------------------------------------------- */
/* The core calls these (src/net.c, src/radio_flash.c). An image
 * with no protocol has src/local/no_protocol.c. */
struct netif;

/* After rng_init(), before the interface is up: waits for the key-value
 * store (the radio task loads it, local_flash_boot()). A protocol then
 * makes what it needs on the first start. */
void local_protocol_boot(void);

/* Every pass of the net task's loop, after lwIP's input and timers. has_addr:
 * DHCP gave an address; the local protocol starts serving at the first one.
 * True if another pass may find more to do at once. */
bool local_protocol_poll(struct netif *netif, bool has_addr);

/* Milliseconds until the local protocol's next timer, for the net task's wait;
 * UINT32_MAX if none. */
uint32_t local_protocol_next_ms(void);

/* The interface's address changed: mDNS announces again. */
void local_protocol_address_changed(void);

/* Radio task, a reset: asks the net task to clear the local protocol's
 * keys and pairings and to stop it. What the owner pairs with, such as a
 * code on a label, stays. With everything, as for a factory reset, what the local
 * framework keeps goes too (model/local_keep.h): the zones, what was learned
 * about the devices, and the time zone. Then local_kvs_reset_applied() and
 * local_kvs_reset_finish() (model/local_kvs.h). */
void local_protocol_reset_request(bool everything);

#endif
