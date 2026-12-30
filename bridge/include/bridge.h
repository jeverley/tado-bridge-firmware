#ifndef BRIDGE_H
#define BRIDGE_H

/* The bridge framework (bridge/) joins the devices' network to local
 * protocols. This is its one interface for those, such as HomeKit or Matter,
 * and for the status page (src/status) (docs/bridge.md). They include this header and nothing else
 * of bridge/, which tests/host/check_layers.sh checks.
 *
 *   Read       what the home does and how it is set up;
 *   Command    what the owner wants now: a target, off, back to the schedule;
 *   Configure  how the home is set up: schedules, time zone, zones, offsets.
 *
 * Below it are four folders. The model (model/) is what is known of the
 * devices, the zones and the system, and answers the reads. Messaging
 * (messaging/) reads and sends the devices' messages, and storage (storage/)
 * keeps things over a restart. All three are in every image. The coordinator
 * (coordinator/) decides, where there is no server. It is reached through
 * bridge_configure.c, so beside a server nothing of it is in the image. The
 * other three never use it; bridge_network.c, which the firmware calls, joins
 * them.
 *
 * Functions are named prefix, object, verb, the verb last, and a question
 * has is_ (docs/bridge-framework.md, "Names").
 *
 * Whoever decides the zones owns how the home is set up (docs/bridge.md,
 * "Schedules"). With a server nothing in the devices' protocol sends a
 * change of that up to it, so configuring answers BRIDGE_NOT_HERE and
 * changes nothing, and a read of it answers what was seen of the server's,
 * or BRIDGE_NOT_KNOWN: so far that is each zone's scheduled target, and
 * never a whole schedule or the time zone.
 *
 * Zones go by tado's number, 0 for the hot water, heating zones also by their
 * slot, and devices by the device list's slot. Net task only, except
 * bridge_kvs_reset_request() and bridge_kvs_reset_is_applied(). Hardware
 * independent; host tests tests/host/test_model.c and test_configure.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The build's settings (bridge_network.h). */
#ifndef BRIDGE_COORDINATOR
#define BRIDGE_COORDINATOR 0
#endif
#ifndef BRIDGE_SEND
#define BRIDGE_SEND 0
#endif

/* --- Zones, devices and hot water ------------------------------------------ */
#define BRIDGE_ZONES_MAX       16u
#define BRIDGE_DEVICES_MAX     64u
#define BRIDGE_ZONE_NUMBER_MAX 99u /* tado numbers a home's zones from 1 */
#define BRIDGE_ZONE_NAME_MAX   41u /* a zone's name with its NUL: 40, as in the tado app */

/* Change bits, one per value the local protocol can be told about. A
 * zone's, a device's and the hot water's are kept apart: a zone's go to its
 * thermostat, a device's to its sensor. So one bit can mean another value for each. */
#define BRIDGE_CHANGE_TEMP     (1u << 0) /* zone, device or hot water: current temperature */
#define BRIDGE_CHANGE_HUMIDITY (1u << 1) /* zone or device */
#define BRIDGE_CHANGE_BATTERY  (1u << 2) /* device: battery level or low */
#define BRIDGE_CHANGE_TARGET   (1u << 3) /* zone or hot water: target; hot water: its limit too */
#define BRIDGE_CHANGE_MODE     (1u << 4) /* zone: heat, off, or following its schedule */
#define BRIDGE_CHANGE_HEATING  (1u << 5) /* zone: heating now */
#define BRIDGE_CHANGE_ON       (1u << 4) /* hot water: on */
#define BRIDGE_CHANGE_REACH    (1u << 6) /* zone, device or hot water: reach */
#define BRIDGE_CHANGE_DEMAND   (1u << 7) /* zone: heating demand */
#define BRIDGE_CHANGE_COMMAND  (1u << 7) /* hot water: bridge_command_state_get() */

#define BRIDGE_DEVICE_NONE 0xFFu /* no device: a zone's measuring device unknown */
#define BRIDGE_DEMAND_NONE 0xFFu /* no demand reported yet */

/* A zone's target, 0.01 C, as in the tado app. */
#define BRIDGE_TARGET_C100_MIN 500
#define BRIDGE_TARGET_C100_MAX 2500

/* Whether a device still speaks, one rule for every protocol. After a start nothing is known of
 * one until it speaks or the time for it is up, and that is no reason to show it as gone. */
enum bridge_reach {
    BRIDGE_REACH_UNKNOWN,
    BRIDGE_REACH_HEARD,
    BRIDGE_REACH_QUIET, /* no message for BRIDGE_QUIET_S */
};
/* A device reports about every half hour and looks for changes every hour. So a quiet one has
 * missed about three reports, and a look that is only late makes none quiet [I]. */
#define BRIDGE_QUIET_S 5400u

struct bridge_zone {
    bool     used;
    uint8_t  zone;        /* tado zone number, from 1; kept after the zone is freed */
    uint8_t  gen;         /* 0 or 1, flips when the slot is given to another zone */
    bool     heat;        /* the zone's mode is heat, not off */
    bool     heating;     /* its demand is above 0 */
    bool     follows;     /* it follows its schedule, under no manual change; never with a server */
    uint8_t  demand;      /* 0-100 %, the measuring device's 40a0; 0 until reported */
    uint8_t  measuring;   /* the zone's owner, its measuring device; BRIDGE_DEVICE_NONE */
    uint8_t  flags;       /* BRIDGE_ZONE_HAS_* */
    uint8_t  reach;       /* enum bridge_reach: quiet only if all its devices are */
    int16_t  target_c100; /* 0.01 °C */
    int16_t  temp_c100;   /* from the measuring device, see bridge_zone_temp_source_get() */
    int16_t  zone_temp_c100; /* the zone's own 4060, where a report carries it */
    uint16_t humidity_p100;
    uint8_t  changed;
    char     name[BRIDGE_ZONE_NAME_MAX];
};
#define BRIDGE_ZONE_HAS_TEMP      0x01u /* temp_c100 holds a reading */
#define BRIDGE_ZONE_HAS_HUMIDITY  0x02u
#define BRIDGE_ZONE_HAS_ZONE_TEMP 0x04u

/* What a device is, for its name and model. */
enum bridge_device_kind {
    BRIDGE_KIND_NONE, /* not shown */
    BRIDGE_KIND_VALVE,
    BRIDGE_KIND_WALL,
    BRIDGE_KIND_SENSOR,
    BRIDGE_KIND_RECEIVER, /* a wireless receiver: in no zone, and not shown */
};

struct bridge_device {
    uint8_t  zone; /* 0: in none */
    uint8_t  kind; /* enum bridge_device_kind */
    uint8_t  flags;
    uint8_t  changed;
    int16_t  temp_c100;     /* 0.01 °C; 0 until the first report */
    uint16_t humidity_p100; /* 0.01 % */
    /* The highest battery voltage of this period and of the one before
     * (DEVICE_BATTERY_PERIOD_S), in DEVICE_BATTERY_UNIT_MV; 0: none. */
    uint8_t battery[2];
    /* The last heating demand the device reported (40a0), 0-100 %, or
     * BRIDGE_DEMAND_NONE. A zone has one demand, worked out by its owner
     * (freedo docs/PROTOCOL.md:1409-1411), and the zone takes it from its
     * measuring device; the others' are kept for a local protocol that
     * wants them. */
    uint8_t demand;
    uint8_t reach; /* enum bridge_reach */
};
#define BRIDGE_DEVICE_LOW                                                   \
    0x01u /* battery low: BRIDGE_DEVICE_VOLT_LOW or BRIDGE_DEVICE_MOTOR_LOW \
           */
#define BRIDGE_DEVICE_HAS_TEMP     0x04u /* a temperature was reported */
#define BRIDGE_DEVICE_HAS_HUMIDITY 0x08u
#define BRIDGE_DEVICE_VOLT_LOW                                          \
    0x10u /* the voltage fell under the low level (and has not cleared) \
           */
#define BRIDGE_DEVICE_MOTOR_LOW 0x20u /* the valve reported a low voltage under motor load */

struct bridge_hot_water {
    bool    used;
    bool    on;
    uint8_t reach; /* enum bridge_reach: that of the device that switches it */
    uint8_t changed;
    /* A temperature only if that device says that it is connected to the boiler by OpenTherm (its
     * interface is 71). Else, a relay for one, max_c100 and target_c100 are 0 and it is on or off.
     * Only wall thermostats were seen to do this: with a receiver it is untested. */
    int16_t max_c100; /* 0.01 °C: BRIDGE_HOT_WATER_C100_MAX, or the boiler's own if lower */
    /* The one that counts now, by hand or by the schedule. While it is off, the one that
     * BRIDGE_COMMAND_HOT_WATER turns it on with: the last one, else the schedule's, else 55 °C.
     * The last one is not kept over a restart. */
    int16_t target_c100;
    int16_t temp_c100; /* the water, as the boiler measured it last */
    bool    has_temp;  /* false until it was reported: some boilers do not */
};
#define BRIDGE_HOT_WATER_C100_MIN 3000
#define BRIDGE_HOT_WATER_C100_MAX 6500

/* --- Read: zones ----------------------------------------------------------- */
/* The zone, or NULL. */
const struct bridge_zone *bridge_zone_get(uint8_t zone);
/* The i-th slot, used or not; NULL if i >= BRIDGE_ZONES_MAX. */
const struct bridge_zone *bridge_zone_slot_get(size_t i);

/* The change bits of the i-th slot, cleared. */
uint8_t bridge_zone_changes_take(size_t i);

/* Where a zone's temperature comes from, in this order: its measuring
 * device's reading; the zone temperature 4060, where a report carries it;
 * the first device of the zone (in slot order) that has reported one. So a
 * zone never shows a value that no device measured. The humidity follows
 * the same order without the zone's own. A value whose source goes away
 * keeps its last reading. The zone's demand is its measuring device's, or
 * with none known, the first device's that reported one; it heats while
 * the demand is above 0. */
enum bridge_temp_source {
    BRIDGE_TEMP_FROM_NONE,
    BRIDGE_TEMP_FROM_MEASURING,
    BRIDGE_TEMP_FROM_ZONE,
    BRIDGE_TEMP_FROM_MEMBER
};
enum bridge_temp_source bridge_zone_temp_source_get(uint8_t zone);

/* Whether the i-th slot's zone is shown: used, with a device shown. */
bool bridge_zone_is_shown(size_t i);

/* --- Read: devices --------------------------------------------------------- */
/* The device, or NULL if dev >= BRIDGE_DEVICES_MAX. */
const struct bridge_device *bridge_device_get(uint8_t dev);
/* Its slot is a device of the network, not one that was removed. */
bool bridge_device_is_present(uint8_t dev);
/* How long ago the bridge last had a message of the device. False if it had none since it started:
 * then nothing is known of the time before. A device reports about every half hour and looks for
 * changes every hour, so one that is silent for longer is out of reach or has no power. */
bool bridge_device_heard_get(uint8_t dev, uint32_t *ago_s);

/* Whether the device is shown: it has a kind and a known zone. */
bool bridge_device_is_shown(uint8_t dev);

/* A device's name with its NUL: its zone's, a label and a number. */
#define BRIDGE_DEVICE_NAME_MAX (BRIDGE_ZONE_NAME_MAX + 24u)
/* The device's name: as the stock bridge names it, "tado", its model and
 * its serial ("tado Smart Radiator Thermostat VA0123456789"), once its
 * serial is known. Until then its zone's name and its kind ("Lounge
 * valve"), with a number from the second of a kind in a zone ("Lounge
 * valve 2"). An empty string if it is not shown. */
void bridge_device_name_get(uint8_t dev, char *buf, size_t n);
/* The device's model, by kind ("Smart Radiator Thermostat"). */
const char *bridge_device_model_get(uint8_t dev);

/* The battery level, 0-100 %: 100 before the first reading (0 if low);
 * 100 for a device of no known kind. */
uint8_t bridge_device_battery_get(uint8_t dev);
/* tado's serial. */
#define BRIDGE_SERIAL_MAX 14u /* with its NUL */
/* The serial, NUL ended within n, or false while none is known. */
bool bridge_device_serial_get(uint8_t dev, char *buf, size_t n);
/* The device's own change bits, cleared; 0 if it is not shown. A zone's
 * come from bridge_zone_changes_take(). */
uint8_t bridge_device_changes_take(uint8_t dev);

/* --- Read: hot water ------------------------------------------------------- */
const struct bridge_hot_water *bridge_hot_water_get(void); /* NULL if none */
uint8_t                        bridge_hot_water_changes_take(void);

/* --- Read: the system --------------------------------- */
/* False if not learned. */
bool bridge_device_offset_get(uint8_t dev, int16_t *c100);
bool bridge_device_interface_get(uint8_t dev, uint16_t *id);
/* The device was seen to drive a boiler or a zone valve. A home can have several. */
bool bridge_device_drives_get(uint8_t dev);
/* The zones that the device's own document says it heats, a bit per slot of the model. False if
 * not all are learned. */
bool bridge_device_zones_heated_get(uint8_t dev, uint32_t *zone_slots);
/* The number of the circuit that the device drives, or 0, and that one's document. */
uint8_t bridge_device_circuit_get(uint8_t dev, const uint8_t **doc, size_t *n);
/* The device that switches the hot water. False if not learned; *dev is
 * BRIDGE_DEVICE_NONE if there is no hot water. */
bool bridge_system_hot_water_device_get(uint8_t *dev);
/* The boiler said to this device over OpenTherm that it has a hot water tank. */
bool bridge_device_has_tank(uint8_t dev);
/* The device in the home to control the hot water from, a sensor or a wall
 * thermostat, beside the one that switches it, or BRIDGE_DEVICE_NONE: a home need
 * have none, and it can be removed without the hot water. */
uint8_t bridge_system_hot_water_control_get(void);

/* What is still missing. Devices by slot, zones by the model's slot. */
struct bridge_system_missing {
    unsigned devices; /* heard, of a known kind and still in the network */
    bool     home;
    /* These only with a wall thermostat or a wireless receiver that may control the heating: */
    bool     source; /* none was seen to drive a boiler */
    bool     hot_water;
    uint64_t interface;
    uint64_t circuit;      /* its circuit's document */
    uint64_t circuit_long; /* that was seen, but is too long to keep */
    uint64_t zone;         /* valves and sensors in no zone, but blank ones */
    uint64_t offset;
    uint32_t measuring; /* zones whose measuring device was not heard */
};
/* True if something is, or no device was heard yet. */
bool bridge_system_missing_get(struct bridge_system_missing *out);

/* --- Read: the whole ------------------------------------------------------- */
/* A hash of what is shown (the zones and devices shown, their slots,
 * generations, kinds, names and serials, the hot water). A protocol
 * that lists them once tells its controllers when it differs from the last
 * start's. */
uint32_t bridge_layout_hash_get(void);
/* The flash holds everything that is kept. */
bool bridge_is_saved(void);
/* Records written since the flash was blank: each erased one of the two
 * sectors. */
uint32_t bridge_kvs_writes_get(void);

/* --- Command --------------------------------------------------------------- */
/* The model takes the new value at once, so a read that follows sees it, and
 * passes it on towards the devices; the next report confirms or corrects
 * it. False, the value unchanged, if the zone is unknown or it could not be
 * sent. A new target or mode is a manual
 * change; BRIDGE_COMMAND_RESUME ends it, for a zone with a
 * schedule (its value is not used), which then sets the target. Zone 0 is
 * the hot water. BRIDGE_COMMAND_TARGET turns it on at a temperature, 0.01 °C, and is refused
 * without max_c100 (struct bridge_hot_water) or outside BRIDGE_HOT_WATER_C100_MIN to that. */
enum bridge_command {
    BRIDGE_COMMAND_TARGET,
    BRIDGE_COMMAND_MODE,
    BRIDGE_COMMAND_HOT_WATER,
    BRIDGE_COMMAND_RESUME
};
bool bridge_command_send(uint8_t zone, enum bridge_command what, int32_t value);

/* When a manual change ends: at the schedule's next change, never, which is until somebody changes
 * it, or after so many seconds. Else as the zone's default says (bridge_schedule_ends_set()), which
 * counts for changes at the devices and by bridge_command_send() too. */
#define BRIDGE_ENDS_NEXT    0u
#define BRIDGE_ENDS_NEVER   0xFFFFFFFFu
#define BRIDGE_ENDS_DEFAULT 0xFFFFFFFEu
#define BRIDGE_ENDS_MAX_S   86400u /* as a default, and then in whole minutes */
/* bridge_command_send() with an end of its own, not for BRIDGE_COMMAND_RESUME. False also for
 * BRIDGE_ENDS_NEXT in a zone with no schedule, and with a server for all but
 * BRIDGE_ENDS_DEFAULT. */
bool bridge_command_ends_send(uint8_t zone, enum bridge_command what, int32_t value, uint32_t ends);
/* Ends a change with a duration as if that were over. False if there is none, or with a server. */
bool bridge_manual_end(uint8_t zone);

/* The manual change that a zone is on. After a duration the zone follows its schedule. But one that
 * was off by hand is off again, unless a block would have ended that meanwhile, and with no
 * schedule it is as before. A restart changes nothing of that. */
enum bridge_then { BRIDGE_THEN_SCHEDULE, BRIDGE_THEN_OFF, BRIDGE_THEN_ON };
struct bridge_manual {
    uint32_t ends;   /* BRIDGE_ENDS_NEXT, _NEVER, or the whole duration in seconds */
    uint32_t left_s; /* with a duration */
    bool     own;    /* not the zone's default */
    bool is_over; /* the duration is, or somebody ended it, and the device does not have it yet */
    uint8_t then; /* enum bridge_then: what the zone goes back to after a duration */
    bool    was_manual; /* another manual change stood before it */
    int16_t was_c100;   /* the target before it, 0 if it had none */
    /* It stood before a restart, and its device has not said yet whether it still does. The rest is
     * filled in, and the answer is false. */
    bool is_open;
};
/* False if there is none, or it is not known. */
bool bridge_manual_get(uint8_t zone, struct bridge_manual *m);

/* What became of the last message that sets the zone, 0 the hot water: a command, or the
 * schedule's own at a block, which carries the whole state and so takes the command's place. One
 * that could not be sent changes nothing here. */
enum bridge_command_state {
    /* None since the start, or the zone was changed since, at its device or by the server. */
    BRIDGE_COMMAND_NOT_KNOWN,
    BRIDGE_COMMAND_SENDING, /* no answer yet: it goes again for about 4 minutes */
    /* The device has it, by its answer or by what it says it is on. */
    BRIDGE_COMMAND_ARRIVED,
    /* No answer, or refused. The bridge asks the device for its state then, and until that comes
     * a read gives what was sent. It means not confirmed: if the command asked for what the device
     * already had, it stays so even once the device says that it has it. So look at the zone's
     * state too, and send again only a few times, with a pause between. */
    BRIDGE_COMMAND_GIVEN_UP,
};
/* A device also says what it is on when nobody changed it. If that is what it had before the
 * command, the command stays as it is: being sent, or given up. The same goes for what the command
 * before it asked for, if that one had no answer. Two things cannot be told from a report:
 * - Somebody sets the device to what it had before the command. That looks like a repeat, so a
 *   command that waits goes on.
 * - The device reports a command from still further back that had no answer. That looks like a
 *   change at the device. */
enum bridge_command_state bridge_command_state_get(uint8_t zone);

/* --- Configure: what it answers ----------------------------------- */
/* 1 if this image owns the schedules and the zones. Fixed by the build, so a
 * protocol can leave out what it could never do. */
#define BRIDGE_CONFIGURABLE BRIDGE_COORDINATOR

enum bridge_rc {
    BRIDGE_OK,
    BRIDGE_NOT_HERE,  /* configuring: a server decides this */
    BRIDGE_NOT_KNOWN, /* a read: not seen yet, or a server has it and does not tell */
    BRIDGE_BUSY,      /* the flash or the board is at work: ask again */
    BRIDGE_NO_ZONE,
    BRIDGE_NO_SCHEDULE,
    BRIDGE_NO_DEVICE,    /* not in the network, or not of a known kind */
    BRIDGE_NO_TIME_ZONE, /* set it first: a home must not heat hours out */
    BRIDGE_INVALID,  /* not a schedule, a rule, a name, an offset or a controller that can be taken
                      */
    BRIDGE_NOT_KEPT, /* the flash refused it, or cannot be read */
    BRIDGE_NOT_IN_ZONE, /* the measuring device must be of the zone */
    BRIDGE_FULL,        /* no room for another zone, or another device in it */
    BRIDGE_HAS_DEVICES, /* move them first: a device cannot be told to have no zone */
    /* The zone has a wall thermostat or a wireless sensor already, and takes one. */
    BRIDGE_HAS_THERMOSTAT,
    BRIDGE_NEEDS_ZONE,   /* the device's zone comes first, then its settings */
    BRIDGE_UNKNOWN_KIND, /* the device to move has not said yet what it is */
    BRIDGE_NO_NETWORK,   /* zones and devices: none since the start, so the devices are not known */
    BRIDGE_NOT_FOR_ZONE, /* it is never in one: a receiver */
    /* Which controller the zone has is not known, and can be set: bridge_zone_controller_set(). */
    BRIDGE_CONTROLLER_NOT_KNOWN,
    /* The zone has one, and it is not in the network. */
    BRIDGE_CONTROLLER_NOT_READY,
    /* The home has as many devices that control the heating as it can, 10, without this one. */
    BRIDGE_CONTROLLERS_FULL,
    BRIDGE_NO_APP, /* bridge_apps.h */
};

/* --- Read: the schedule now ------------------------------------------------ */
/* What the zone's schedule says at the moment, whoever runs it, as the
 * zone's state holds it. No change bit tells of it: under a manual change
 * the zone's own target stays as it was. */
struct bridge_schedule_now {
    bool    on;
    bool    c100_known; /* a zone that is off may not say */
    int16_t c100;       /* 0.01 C */
    bool    manual;     /* a manual change stands over it */
    /* A block began that is to end the manual change, and the device does not have it yet: it
     * waits, is being sent, or got no answer and goes again. The rest here is of the block before
     * until it is sent. A command sent now drops the block. So it is when a duration is over, and
     * the schedule follows. Never for a change that never ends, beside a server, or for a block
     * that began before a restart. */
    bool due;
};
enum bridge_rc bridge_schedule_now_get(uint8_t zone, struct bridge_schedule_now *s);

/* --- Configure: schedules -------------------------------------------------- */
/* A zone's schedule is its whole week: one or more day programs, one after
 * the other, each
 *   days u8, bit 0 Monday to bit 6 Sunday | n u8 | n blocks of 3 bytes.
 * A block, little endian: bits 0-10 the minute it starts at, bits 11-20 the
 * target in 0.1 C, 0 for off, the rest 0. The programs cover the seven days,
 * each once. A program starts at minute 0 and its blocks come in order. A
 * heating zone takes 5 to 25 C, the hot water 30 to 65 C, or to max_c100 if that is lower (struct
 * bridge_hot_water). One that was made before the boiler named its limit is kept, and run at the
 * limit. */
#define BRIDGE_SCHEDULE_BLOCKS_MAX 12u
#define BRIDGE_SCHEDULE_MAX        (7u * (2u + 3u * BRIDGE_SCHEDULE_BLOCKS_MAX))
static inline void bridge_schedule_block_put(uint8_t out[3], unsigned minute, unsigned c10) {
    uint32_t v = minute | (uint32_t)c10 << 11;
    out[0]     = (uint8_t)v;
    out[1]     = (uint8_t)(v >> 8);
    out[2]     = (uint8_t)(v >> 16);
}

/* The write follows: bridge_schedule_get() is BRIDGE_BUSY until it is done, and
 * then says what the zone has. The schedule before stays if it fails. */
enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n);
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n);
/* The zone keeps the target it has. */
enum bridge_rc bridge_schedule_clear(uint8_t zone);
/* The zone's default for when a manual change ends, BRIDGE_ENDS_NEXT with a new schedule. A
 * duration is of whole minutes, up to BRIDGE_ENDS_MAX_S. */
enum bridge_rc bridge_schedule_ends_set(uint8_t zone, uint32_t ends);
enum bridge_rc bridge_schedule_ends_get(uint8_t zone, uint32_t *ends);
/* True once after the zone's schedule or that setting may have changed, or a
 * write of its schedule failed. */
bool bridge_schedule_changes_take(uint8_t zone);
/* How many zones have one here; 0 beside a server. */
unsigned bridge_schedule_count_get(void);

/* --- Configure: time zone -------------------------------------------------- */
/* The home's rule for local and summer time, in the POSIX form that the
 * time zone database gives for each place: GMT0BST,M3.5.0/1,M10.5.0. */
#define BRIDGE_TIME_ZONE_MAX 48u /* with its NUL */
enum bridge_rc bridge_time_zone_set(const char *rule, uint32_t now_ms);
/* BRIDGE_NO_TIME_ZONE while none is set. */
enum bridge_rc bridge_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]);
/* True once after it changed. */
bool bridge_time_zone_changes_take(void);
/* The time itself is known, so that schedules can run. */
bool bridge_time_is_known(void);
/* The home's day, 0 Monday to 6, and minute of the day, by its time zone. False while either is
 * not known. */
bool bridge_time_local_get(uint32_t now_ms, uint8_t *day, uint16_t *minute);

/* --- Configure: zones ------------------------------------------------------ */
/* What a change is refused with whatever its zone, or BRIDGE_OK. The zones
 * and devices are read from the model, a device's offset from
 * bridge_device_offset_get(). A change to what is shown changes
 * bridge_layout_hash_get().
 * A change that is valid is always taken and saved, whatever the bridge does not know yet. The
 * devices hear of it once nothing is missing for them (bridge_device_needs_get()), and until they
 * have read it bridge_device_is_due() says so. */
enum bridge_rc bridge_zones_check(void);
/* A zone is made with its first device. Once its last is moved or removed the zone goes, and its
 * schedule with it: ask the owner before. A device that is silent stays in it. */
enum bridge_rc bridge_zone_create(const char *name, uint8_t dev, uint8_t *zone);
enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name);
/* Only one with no devices left, as the home's list lost them. */
enum bridge_rc bridge_zone_delete(uint8_t zone);
/* Puts the device in the zone, out of the one it is in. A zone takes 7 devices, and one wall
 * thermostat or wireless sensor; what a server had set up beyond that stays. If it measured there,
 * a wireless sensor takes over, else a wall thermostat, else the first device. If something is
 * missing for the device itself (bridge_device_needs_get()), its old zone's controller goes on
 * asking it until nothing is. */
enum bridge_rc bridge_device_zone_set(uint8_t dev, uint8_t zone);
/* The device that measures for the zone. */
enum bridge_rc bridge_zone_measuring_set(uint8_t zone, uint8_t dev);
/* The zone's controller: the device that calls the boiler when the zone wants heat, a
 * wireless receiver, a wall thermostat that controls the heating, or BRIDGE_DEVICE_NONE. With none
 * the zone's valves still open and close by its target and schedule. A home can have several
 * controllers. A zone with a thermostat in it that controls the heating has that one. Else it is
 * what was set here; with nothing set, what a server had before, or the home's only one. _get():
 * BRIDGE_CONTROLLER_NOT_KNOWN if none of that tells, and then the zone's devices hear of no
 * change until it is set; BRIDGE_CONTROLLER_NOT_READY while it is not in the network. It
 * becomes none when the owner removes that device.
 * A wireless receiver is told as such a thermostat is; that it takes it is not proven, and
 * bridge_device_is_due() says whether it has read what it was told.
 * _set() is kept also while the one before cannot be told: it goes on until it has read that. */
enum bridge_rc bridge_zone_controller_set(uint8_t zone, uint8_t dev);
/* A controller that came to the home, or a thermostat that was set to control the heating, while
 * zones were set to call none: often one was replaced. Those zones stay as they are, as the owner
 * may have wanted that, so the owner is asked once whether they call it. _get(): the device, and
 * the zones it is about, a bit for each slot of bridge_zone_slot_get(), as many as it can take
 * beside its own (10 in all, tado's number). 0 if there is nothing to ask. It stays over a restart
 * until it is answered or no such zone is left. _answer(): yes makes them call the device. */
uint16_t       bridge_controller_question_get(uint8_t *dev);
enum bridge_rc bridge_controller_question_answer(uint8_t dev, bool yes);
enum bridge_rc bridge_zone_controller_get(uint8_t zone, uint8_t *dev);
/* A device that pairs and is in no zone gets one of its own by itself, once it has said what it is
 * and nothing is in the way. The zone is called "Zone 3" if the home has two others, or by the next
 * number that no zone has as its name: it need not be the zone's own number. It calls the home's
 * only zone controller, or the device itself if that is one. _wait_get(): why a device that has
 * paired has none yet. A zone that the owner gives it ends that too. It stays over a restart.
 * BRIDGE_WAIT_NONE also for a device that did not pair with this bridge, as in a home that was
 * taken over: only the owner gives that one a zone. */
enum bridge_wait {
    BRIDGE_WAIT_NONE,
    BRIDGE_WAIT_NOT_KNOWN,       /* it has not said what it is */
    BRIDGE_WAIT_CONTROLLER_FULL, /* the zone controller has 10 zones, tado's number */
    BRIDGE_WAIT_CONTROLLERS,     /* there are several: the owner chooses */
    /* All zones are in use. Or it is a wall thermostat more than the bridge keeps, which can be in
     * none. */
    BRIDGE_WAIT_NO_ZONE,
    /* A home that a server ran before: a device there has not said yet which zone it is in, or what
     * it is. A new zone could be taken for its own. It ends once each such device has said so, was
     * removed or has a zone. Some never say it: docs/pairing-journey.md lists them. */
    BRIDGE_WAIT_HOME_NOT_KNOWN,
};
enum bridge_wait bridge_device_wait_get(uint8_t dev);
/* One of those that BRIDGE_WAIT_HOME_NOT_KNOWN waits for. */
bool bridge_device_is_unplaced(uint8_t dev);
/* The bridge made this zone as a device paired, and the owner is not done with it: _clear(). */
bool           bridge_zone_is_new(uint8_t zone);
enum bridge_rc bridge_zone_new_clear(uint8_t zone);
/* The device's temperature offset, 0.01 C, at most 10 C either way. A wireless sensor's
 * is taken as 0 while bridge_device_offset_get() knows none: the owner is to check it. */
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100);

/* --- Configure: zone controllers and the hot water ------------------------- */
/* These are the owner's to say. What was seen of a server's set-up gives each its
 * first value, once; nothing a device reports changes it after that. */
/* Whether a wall thermostat controls the heating, a boiler, a relay or a zone valve, and so is a
 * zone controller. It says nothing of how it is powered, nor whether it measures its zone, which it
 * can in either case. With nothing set, as a server had it; else it does if the home has no
 * wireless receiver. A receiver always does. Once the owner made a setting of the thermostat as a
 * controller, or it read a document that says so, a receiver that joins changes nothing until the
 * owner says so.
 * _set() to false: its zones get the home's only other controller, else none. To true:
 * BRIDGE_CONTROLLERS_FULL beside 10 others. One that controls by itself as an eleventh is held
 * back, BRIDGE_DEVICE_NEEDS_CIRCUIT, and no zone can be set to call it. */
enum bridge_rc bridge_device_controls_set(uint8_t dev, bool controls);
enum bridge_rc bridge_device_controls_get(uint8_t dev, bool *controls);
/* How a controller is wired, 015d. A fact, not a choice: a wall thermostat reports
 * it, and with a wrong one the boiler stops until the right one is set. */
enum bridge_rc bridge_controller_interface_set(uint8_t dev, uint16_t id);
enum bridge_rc bridge_controller_interface_get(uint8_t dev, uint16_t *id);
/* The highest temperature of its heating water, whole degrees C, or none: then the boiler's own
 * counts. Of use with OpenTherm, interface 71. */
#define BRIDGE_WATER_MAX_NONE  0u
#define BRIDGE_WATER_MAX_C_MIN 30u
#define BRIDGE_WATER_MAX_C_MAX 75u
enum bridge_rc bridge_controller_water_max_set(uint8_t dev, uint8_t c);
enum bridge_rc bridge_controller_water_max_get(uint8_t dev, uint8_t *c);
/* The device that switches the home's hot water, one of the controllers, or none. The one before
 * goes on with it until it has read that. */
enum bridge_rc bridge_hot_water_device_set(uint8_t dev);
enum bridge_rc bridge_hot_water_device_get(uint8_t *dev);
/* The sensor or wall thermostat to control it from, which is in a zone as any other, or none. */
enum bridge_rc bridge_hot_water_control_set(uint8_t dev);
enum bridge_rc bridge_hot_water_control_get(uint8_t *dev);
/* It is shown as a zone of its own: "Hot water" until its owner names it. */
enum bridge_rc bridge_hot_water_name_set(const char *name);
const char    *bridge_hot_water_name_get(void);

/* --- Configure: devices ---------------------------------------------------- */
/* A change concerns the device, and it has not read all of its new documents yet: until it
 * has, it goes on as before. Within minutes, else at its next hourly look. That it has
 * read them does not say that it does what they say. */
bool bridge_device_is_due(uint8_t dev);
/* What is missing before the device can be told of a change, 0 if nothing. Until then it goes on
 * with the set-up it has, and changes are saved for it. Other devices are not held back for it, but
 * those in its zone that need the same, and the zone's controller if the device is new as the one
 * that measures there. */
/* bridge_controller_interface_set(), also for a thermostat that controls no heating. */
#define BRIDGE_DEVICE_NEEDS_INTERFACE 0x01u
/* A server may have set one that was not seen, so the owner says which, or none:
 * bridge_controller_water_max_set(). Not of one whose interface is a relay. */
#define BRIDGE_DEVICE_NEEDS_WATER_MAX 0x02u
#define BRIDGE_DEVICE_NEEDS_HOT_WATER 0x04u /* bridge_hot_water_device_set() */
/* The home's number, its offset, or what a device in its zone is: the devices tell it, so wait. Or
 * the one that measures there is lost: bridge_zone_measuring_set(). Or it is a controller that
 * heats a zone by a server's documents, and which device is in that one is not known yet: it would
 * forget the zone. */
#define BRIDGE_DEVICE_NEEDS_REPORTS    0x08u
#define BRIDGE_DEVICE_NEEDS_CONTROLLER 0x10u /* a zone's: bridge_zone_controller_set() */
/* The home has more wall thermostats and receivers than the bridge keeps, and it is one that is not
 * kept, or its zone has such a one. */
#define BRIDGE_DEVICE_NEEDS_PLACE 0x20u
/* The home has more devices that control the heating than it can have, 10, and it is one too many,
 * or its zone's controller is. Another is to be removed, or a wall thermostat is to control none:
 * bridge_device_controls_set(). */
#define BRIDGE_DEVICE_NEEDS_CIRCUIT 0x40u
enum bridge_rc bridge_device_needs_get(uint8_t dev, uint8_t *needs);
/* The device leaves the home: its zone goes on with the others, and bridge_device_is_present() soon
 * turns false. It still holds the network key until it is reset by its own button, which nothing
 * sent to it can do. Pairing brings it back as a new one. BRIDGE_BUSY: ask again. */
enum bridge_rc bridge_device_remove(uint8_t dev);

/* --- Keep: a protocol's own state ------------------------------------------ */
/* A protocol keeps its keys, pairings and the like in a store of its own
 * (storage/kvs.h), under any domain but BRIDGE_KVS_DOMAIN_FRAMEWORK, which is the
 * framework's store. Only an image built with BRIDGE_PROTOCOL_KVS=1 has it. What it sets is written
 * to the flash soon after, and read from RAM. */
#define BRIDGE_KVS_DOMAIN_FRAMEWORK 0x01u
/* The stores are loaded. */
bool bridge_kvs_is_ready(void);
/* *found: the key exists; then up to max bytes of its value are copied and
 * *len (if not NULL) is its full length. False only if not ready. */
bool bridge_kvs_get(uint8_t domain, uint8_t key, void *out, size_t max, size_t *len, bool *found);
/* False if not ready, the value is too long, or the arena is full. */
bool bridge_kvs_set(uint8_t domain, uint8_t key, const void *val, size_t len, uint32_t now_ms);
bool bridge_kvs_remove(uint8_t domain, uint8_t key, uint32_t now_ms);
bool bridge_kvs_purge(uint8_t domain, uint32_t now_ms);
/* Calls fn for each key of the domain, in arena order, until it returns
 * false. fn may remove the key it is given, nothing else. */
bool bridge_kvs_visit(uint8_t domain, bool (*fn)(void *ctx, uint8_t key), void *ctx);
/* A reset, in the three steps of storage/kvs.h: the protocol asks
 * for its domains to be dropped, BRIDGE_KVS_DOMAIN_FRAMEWORK too for a factory reset,
 * then drops them at its next pass once it is pending. Once it is applied
 * the bridge restarts. */
void bridge_kvs_reset_request(const uint8_t *drop, size_t n);
bool bridge_kvs_reset_is_pending(void);
void bridge_kvs_reset_apply(uint32_t now_ms);
bool bridge_kvs_reset_is_applied(void);

#endif
