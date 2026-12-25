/* The zone, device and hot water accessories (src/homekit/hk_device_db.h).
 * Values come from bridge/include/bridge.h; nothing is cached here. */
#include "hk_device_db.h"

#include "bridge.h"
#include "hk_db.h"

#include <string.h>

/* Instance IDs within a zone or device accessory. 0x01-0x09 are the
 * Accessory Information service's (src/homekit/hk_db.c). A zone has the
 * thermostat, a device the sensors and the battery. */
#define IID_THERMOSTAT    ((uint64_t)0x30)
#define IID_CURRENT_STATE ((uint64_t)0x31)
#define IID_TARGET_STATE  ((uint64_t)0x32)
#define IID_CURRENT_TEMP  ((uint64_t)0x33)
#define IID_TARGET_TEMP   ((uint64_t)0x34)
#define IID_DISPLAY_UNITS ((uint64_t)0x35)
#define IID_HUMIDITY      ((uint64_t)0x36)
#define IID_DEMAND        ((uint64_t)0x37)
#define IID_TEMP_SENSOR   ((uint64_t)0x30)
#define IID_DEV_TEMP      ((uint64_t)0x31)
#define IID_HUM_SENSOR    ((uint64_t)0x38)
#define IID_DEV_HUMIDITY  ((uint64_t)0x39)
#define IID_BATTERY       ((uint64_t)0x40)
#define IID_BATTERY_LEVEL ((uint64_t)0x41)
#define IID_CHARGING      ((uint64_t)0x42)
#define IID_LOW_BATTERY   ((uint64_t)0x43)
#define IID_SWITCH        ((uint64_t)0x50)
#define IID_SWITCH_ON     ((uint64_t)0x51)

/* Eve's valve position, E863F12E-079E-48FF-8F27-9C2605A29F52, in the ADK's
 * reversed byte order. Eve and Home Assistant's HomeKit controller show it
 * as a percentage (aiohomekit VENDOR_EVE_THERMO_VALVE_POSITION); here it
 * carries the zone's heating demand. The Home app ignores it. */
static const HAPUUID demand_type = {{0x52,
                                     0x9F,
                                     0xA2,
                                     0x05,
                                     0x26,
                                     0x9C,
                                     0x27,
                                     0x8F,
                                     0xFF,
                                     0x48,
                                     0x9E,
                                     0x07,
                                     0x2E,
                                     0xF1,
                                     0x63,
                                     0xE8}};

/* Properties: readable, writable, notifies. The display units and the
 * charging state never change, so they do not notify and take no
 * subscription bit (HAP lists them as notifying; a controller that
 * subscribes is told notifications are not supported,
 * HAPIPAccessoryServer.c). */
#define PROPS(r, w, ev)                                                                       \
    {                                                                                         \
        .readable                  = (r),                                                     \
        .writable                  = (w),                                                     \
        .supportsEventNotification = (ev),                                                    \
        .hidden                    = false,                                                   \
        .requiresTimedWrite        = false,                                                   \
        .supportsAuthorizationData = false,                                                   \
        .ip                        = {.controlPoint = false, .supportsWriteResponse = false}, \
        .ble                       = {.supportsBroadcastNotification    = false,              \
                                      .supportsDisconnectedNotification = false,              \
                                      .readableWithoutSecurity          = false,              \
                                      .writableWithoutSecurity          = false},             \
    }

int hk_device_db_dev(const HAPAccessory *a) {
    return a->aid >= HK_AID_DEVICE0 && a->aid < HK_AID_DEVICE(2u * BRIDGE_DEVICES_MAX)
               ? (int)((a->aid - HK_AID_DEVICE0) % BRIDGE_DEVICES_MAX)
               : -1;
}

int hk_device_db_zone(const HAPAccessory *a) {
    return a->aid >= HK_AID_ZONE0 && a->aid < HK_AID_ZONE(2u * BRIDGE_ZONES_MAX)
               ? (int)((a->aid - HK_AID_ZONE0) % BRIDGE_ZONES_MAX)
               : -1;
}

/* The device of the accessory, if the model shows it. */
static const struct bridge_device *device_of(const HAPAccessory *a) {
    int dev = hk_device_db_dev(a);
    return dev >= 0 && bridge_device_is_shown((uint8_t)dev) ? bridge_device_get((uint8_t)dev)
                                                            : NULL;
}

/* The room of a zone accessory, if the model shows it under the
 * accessory's generation: an accessory left over from the slot's other
 * zone finds nothing. */
static const struct bridge_zone *room_of(const HAPAccessory *a) {
    int i = hk_device_db_zone(a);
    if (i < 0 || !bridge_zone_is_shown((size_t)i)) {
        return NULL;
    }
    const struct bridge_zone *r = bridge_zone_slot_get((size_t)i);
    return r->gen == (a->aid >= HK_AID_ZONE(BRIDGE_ZONES_MAX) ? 1u : 0u) ? r : NULL;
}

static uint8_t zone_of(const HAPAccessory *a) {
    const struct bridge_zone *r = room_of(a);
    return r ? r->zone : 0; /* 0: no such zone, the command fails */
}

/* --- Information ------------------------------------------------------------------ */
static HAPError copy(const char *src, char *value, size_t max) {
    size_t n = strlen(src);
    if (n == 0 || n >= max) {
        return kHAPError_OutOfResources;
    }
    memcpy(value, src, n + 1u);
    return kHAPError_None;
}

HAPError hk_db_device_name_read(HAPAccessoryServerRef                    *s,
                                const HAPStringCharacteristicReadRequest *rq,
                                char                                     *value,
                                size_t                                    max,
                                void                                     *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r != NULL) {
        return copy(r->name, value, max);
    }
    int dev = hk_device_db_dev(rq->accessory);
    if (dev < 0 || !bridge_device_is_shown((uint8_t)dev)) {
        return kHAPError_InvalidState;
    }
    char name[BRIDGE_DEVICE_NAME_MAX];
    bridge_device_name_get((uint8_t)dev, name, sizeof name);
    return copy(name, value, max);
}

HAPError hk_db_device_model_read(HAPAccessoryServerRef                    *s,
                                 const HAPStringCharacteristicReadRequest *rq,
                                 char                                     *value,
                                 size_t                                    max,
                                 void                                     *ctx) {
    (void)s;
    (void)ctx;
    if (hk_device_db_zone(rq->accessory) >= 0) {
        return copy("Zone", value, max);
    }
    int dev = hk_device_db_dev(rq->accessory);
    if (dev < 0) {
        return kHAPError_InvalidState;
    }
    return copy(bridge_device_model_get((uint8_t)dev), value, max);
}

HAPError hk_db_device_serial_read(HAPAccessoryServerRef                    *s,
                                  const HAPStringCharacteristicReadRequest *rq,
                                  char                                     *value,
                                  size_t                                    max,
                                  void                                     *ctx) {
    (void)s;
    (void)ctx;
    char                      sn[32];
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r != NULL) {
        return hk_device_db_port_zone_serial(r->zone, sn, sizeof sn) ? copy(sn, value, max)
                                                                     : kHAPError_InvalidState;
    }
    /* tado's serial, as the stock bridge shows it, once the device has
     * named itself; until then the port's. */
    int dev = hk_device_db_dev(rq->accessory);
    if (dev < 0
        || (!bridge_device_serial_get((uint8_t)dev, sn, sizeof sn)
            && !hk_device_db_port_serial((uint8_t)dev, sn, sizeof sn))) {
        return kHAPError_InvalidState;
    }
    return copy(sn, value, max);
}

/* --- Thermostat ------------------------------------------------------------------ */
static HAPError read_current_state(HAPAccessoryServerRef                   *s,
                                   const HAPUInt8CharacteristicReadRequest *rq,
                                   uint8_t                                 *v,
                                   void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = r->heating ? kHAPCharacteristicValue_CurrentHeatingCoolingState_Heat
                    : kHAPCharacteristicValue_CurrentHeatingCoolingState_Off;
    return kHAPError_None;
}

static HAPError read_target_state(HAPAccessoryServerRef                   *s,
                                  const HAPUInt8CharacteristicReadRequest *rq,
                                  uint8_t                                 *v,
                                  void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = r->follows ? kHAPCharacteristicValue_TargetHeatingCoolingState_Auto
         : r->heat  ? kHAPCharacteristicValue_TargetHeatingCoolingState_Heat
                    : kHAPCharacteristicValue_TargetHeatingCoolingState_Off;
    return kHAPError_None;
}

static HAPError write_target_state(HAPAccessoryServerRef                    *s,
                                   const HAPUInt8CharacteristicWriteRequest *rq,
                                   uint8_t                                   v,
                                   void                                     *ctx) {
    (void)s;
    (void)ctx;
    /* The hot water is zone 0 and can follow its schedule too, so a room that is
     * gone must not be sent as 0. */
    if (room_of(rq->accessory) == NULL) {
        return kHAPError_InvalidState;
    }
    /* Auto is to follow the schedule (docs/schedules.md): refused for a room with
     * none. */
    if (v == kHAPCharacteristicValue_TargetHeatingCoolingState_Auto) {
        return bridge_command_send(zone_of(rq->accessory), BRIDGE_COMMAND_RESUME, 0)
                   ? kHAPError_None
                   : kHAPError_InvalidState;
    }
    return bridge_command_send(zone_of(rq->accessory),
                               BRIDGE_COMMAND_MODE,
                               v == kHAPCharacteristicValue_TargetHeatingCoolingState_Heat)
               ? kHAPError_None
               : kHAPError_InvalidState;
}

/* The limits of the characteristics below. The ADK ends in a panic on a value
 * read outside them, and a sensor's fault value or a server's setpoint can be. */
#define TEMP_MIN     (-10.0f)
#define TEMP_MAX     60.0f
#define SETPOINT_MIN ((float)BRIDGE_TARGET_C100_MIN / 100.0f)
#define SETPOINT_MAX ((float)BRIDGE_TARGET_C100_MAX / 100.0f)
#define HUMIDITY_MAX 100.0f

static float within(int32_t v100, float min, float max) {
    float v = (float)v100 / 100.0f;
    return v < min ? min : v > max ? max : v;
}

/* The room's temperature is its measuring device's, or the zone's own or
 * a member's until the owner is known (bridge_zone_temp_source_get()). */
static HAPError read_current_temp(HAPAccessoryServerRef                   *s,
                                  const HAPFloatCharacteristicReadRequest *rq,
                                  float                                   *v,
                                  void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = within(r->temp_c100, TEMP_MIN, TEMP_MAX);
    return kHAPError_None;
}

static HAPError read_target_temp(HAPAccessoryServerRef                   *s,
                                 const HAPFloatCharacteristicReadRequest *rq,
                                 float                                   *v,
                                 void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = within(r->target_c100, SETPOINT_MIN, SETPOINT_MAX);
    return kHAPError_None;
}

static HAPError write_target_temp(HAPAccessoryServerRef                    *s,
                                  const HAPFloatCharacteristicWriteRequest *rq,
                                  float                                     v,
                                  void                                     *ctx) {
    (void)s;
    (void)ctx;
    int32_t c100 = (int32_t)(v * 100.0f + (v >= 0 ? 0.5f : -0.5f));
    return bridge_command_send(zone_of(rq->accessory), BRIDGE_COMMAND_TARGET, c100)
               ? kHAPError_None
               : kHAPError_InvalidState;
}

static HAPError read_units(HAPAccessoryServerRef                   *s,
                           const HAPUInt8CharacteristicReadRequest *rq,
                           uint8_t                                 *v,
                           void                                    *ctx) {
    (void)s;
    (void)rq;
    (void)ctx;
    *v = kHAPCharacteristicValue_TemperatureDisplayUnits_Celsius;
    return kHAPError_None;
}

static HAPError write_units(HAPAccessoryServerRef                    *s,
                            const HAPUInt8CharacteristicWriteRequest *rq,
                            uint8_t                                   v,
                            void                                     *ctx) {
    (void)s;
    (void)rq;
    (void)v;
    (void)ctx;
    return kHAPError_None; /* the devices show Celsius; the Home app converts for itself */
}

static HAPError read_humidity(HAPAccessoryServerRef                   *s,
                              const HAPFloatCharacteristicReadRequest *rq,
                              float                                   *v,
                              void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = within(r->humidity_p100, 0.0f, HUMIDITY_MAX);
    return kHAPError_None;
}

/* 0 until the owner reports a demand. */
static HAPError read_demand(HAPAccessoryServerRef                   *s,
                            const HAPUInt8CharacteristicReadRequest *rq,
                            uint8_t                                 *v,
                            void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_zone *r = room_of(rq->accessory);
    if (r == NULL) {
        return kHAPError_InvalidState;
    }
    *v = r->demand;
    return kHAPError_None;
}

static const uint8_t *const current_state_values[] = {
    &(const uint8_t){kHAPCharacteristicValue_CurrentHeatingCoolingState_Off},
    &(const uint8_t){kHAPCharacteristicValue_CurrentHeatingCoolingState_Heat},
    NULL};
static const uint8_t *const target_state_values[] = {
    &(const uint8_t){kHAPCharacteristicValue_TargetHeatingCoolingState_Off},
    &(const uint8_t){kHAPCharacteristicValue_TargetHeatingCoolingState_Heat},
#if BRIDGE_CONFIGURABLE /* else a server has the schedules */
    &(const uint8_t){kHAPCharacteristicValue_TargetHeatingCoolingState_Auto},
#endif
    NULL};

static const HAPUInt8Characteristic current_state = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_CURRENT_STATE,
    .characteristicType = &kHAPCharacteristicType_CurrentHeatingCoolingState,
    .debugDescription   = kHAPCharacteristicDebugDescription_CurrentHeatingCoolingState,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_None,
    .constraints        = {.minimumValue = 0,
                           .maximumValue = 2,
                           .stepValue    = 1,
                           .validValues  = current_state_values},
    .callbacks          = {.handleRead = read_current_state}};

static const HAPUInt8Characteristic target_state = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_TARGET_STATE,
    .characteristicType = &kHAPCharacteristicType_TargetHeatingCoolingState,
    .debugDescription   = kHAPCharacteristicDebugDescription_TargetHeatingCoolingState,
    .properties         = PROPS(true, true, true),
    .units              = kHAPCharacteristicUnits_None,
    .constraints        = {.minimumValue = 0,
                           .maximumValue = 3,
                           .stepValue    = 1,
                           .validValues  = target_state_values},
    .callbacks          = {.handleRead = read_target_state, .handleWrite = write_target_state}};

static const HAPFloatCharacteristic current_temp = {
    .format             = kHAPCharacteristicFormat_Float,
    .iid                = IID_CURRENT_TEMP,
    .characteristicType = &kHAPCharacteristicType_CurrentTemperature,
    .debugDescription   = kHAPCharacteristicDebugDescription_CurrentTemperature,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_Celsius,
    .constraints        = {.minimumValue = TEMP_MIN, .maximumValue = TEMP_MAX, .stepValue = 0.1f},
    .callbacks          = {.handleRead = read_current_temp}};

/* tado's valves take 5 to 25 °C in 0.1 steps; the Home app shows halves. */
static const HAPFloatCharacteristic target_temp = {
    .format             = kHAPCharacteristicFormat_Float,
    .iid                = IID_TARGET_TEMP,
    .characteristicType = &kHAPCharacteristicType_TargetTemperature,
    .debugDescription   = kHAPCharacteristicDebugDescription_TargetTemperature,
    .properties         = PROPS(true, true, true),
    .units              = kHAPCharacteristicUnits_Celsius,
    .constraints = {.minimumValue = SETPOINT_MIN, .maximumValue = SETPOINT_MAX, .stepValue = 0.1f},
    .callbacks   = {.handleRead = read_target_temp, .handleWrite = write_target_temp}};

static const HAPUInt8Characteristic display_units = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_DISPLAY_UNITS,
    .characteristicType = &kHAPCharacteristicType_TemperatureDisplayUnits,
    .debugDescription   = kHAPCharacteristicDebugDescription_TemperatureDisplayUnits,
    .properties         = PROPS(true, true, false),
    .units              = kHAPCharacteristicUnits_None,
    .constraints        = {.minimumValue = 0, .maximumValue = 1, .stepValue = 1},
    .callbacks          = {.handleRead = read_units, .handleWrite = write_units}};

static const HAPFloatCharacteristic humidity = {
    .format             = kHAPCharacteristicFormat_Float,
    .iid                = IID_HUMIDITY,
    .characteristicType = &kHAPCharacteristicType_CurrentRelativeHumidity,
    .debugDescription   = kHAPCharacteristicDebugDescription_CurrentRelativeHumidity,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_Percentage,
    .constraints        = {.minimumValue = 0.0f, .maximumValue = HUMIDITY_MAX, .stepValue = 1.0f},
    .callbacks          = {.handleRead = read_humidity}};

static const HAPUInt8Characteristic demand = {
    .format                  = kHAPCharacteristicFormat_UInt8,
    .iid                     = IID_DEMAND,
    .characteristicType      = &demand_type,
    .debugDescription        = "heating-demand",
    .manufacturerDescription = "Valve position",
    .properties              = PROPS(true, false, true),
    .units                   = kHAPCharacteristicUnits_Percentage,
    .constraints             = {.minimumValue = 0, .maximumValue = 100, .stepValue = 1},
    .callbacks               = {.handleRead = read_demand}};

static const HAPService thermostat = {.iid              = IID_THERMOSTAT,
                                      .serviceType      = &kHAPServiceType_Thermostat,
                                      .debugDescription = kHAPServiceDebugDescription_Thermostat,
                                      .properties       = {.primaryService = true,
                                                           .hidden         = false,
                                                           .ble = {.supportsConfiguration = false}},
                                      .characteristics =
                                          (const HAPCharacteristic *const[]){&current_state,
                                                                             &target_state,
                                                                             &current_temp,
                                                                             &target_temp,
                                                                             &display_units,
                                                                             &humidity,
                                                                             &demand,
                                                                             NULL}};

/* --- Device sensors --------------------------------------------------------------- */
/* A device's own readings, so a room with several shows each. HomeKit
 * reads 0 until the first report. */
static HAPError read_dev_temp(HAPAccessoryServerRef                   *s,
                              const HAPFloatCharacteristicReadRequest *rq,
                              float                                   *v,
                              void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_device *d = device_of(rq->accessory);
    if (d == NULL) {
        return kHAPError_InvalidState;
    }
    *v = within(d->temp_c100, TEMP_MIN, TEMP_MAX);
    return kHAPError_None;
}

static HAPError read_dev_humidity(HAPAccessoryServerRef                   *s,
                                  const HAPFloatCharacteristicReadRequest *rq,
                                  float                                   *v,
                                  void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_device *d = device_of(rq->accessory);
    if (d == NULL) {
        return kHAPError_InvalidState;
    }
    *v = within(d->humidity_p100, 0.0f, HUMIDITY_MAX);
    return kHAPError_None;
}

static const HAPFloatCharacteristic dev_temp = {
    .format             = kHAPCharacteristicFormat_Float,
    .iid                = IID_DEV_TEMP,
    .characteristicType = &kHAPCharacteristicType_CurrentTemperature,
    .debugDescription   = kHAPCharacteristicDebugDescription_CurrentTemperature,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_Celsius,
    .constraints        = {.minimumValue = TEMP_MIN, .maximumValue = TEMP_MAX, .stepValue = 0.1f},
    .callbacks          = {.handleRead = read_dev_temp}};

static const HAPFloatCharacteristic dev_humidity = {
    .format             = kHAPCharacteristicFormat_Float,
    .iid                = IID_DEV_HUMIDITY,
    .characteristicType = &kHAPCharacteristicType_CurrentRelativeHumidity,
    .debugDescription   = kHAPCharacteristicDebugDescription_CurrentRelativeHumidity,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_Percentage,
    .constraints        = {.minimumValue = 0.0f, .maximumValue = HUMIDITY_MAX, .stepValue = 1.0f},
    .callbacks          = {.handleRead = read_dev_humidity}};

static const HAPService temp_sensor = {
    .iid              = IID_TEMP_SENSOR,
    .serviceType      = &kHAPServiceType_TemperatureSensor,
    .debugDescription = kHAPServiceDebugDescription_TemperatureSensor,
    .properties       = {.primaryService = true,
                         .hidden         = false,
                         .ble            = {.supportsConfiguration = false}},
    .characteristics  = (const HAPCharacteristic *const[]){&dev_temp, NULL}};

static const HAPService humidity_sensor = {
    .iid              = IID_HUM_SENSOR,
    .serviceType      = &kHAPServiceType_HumiditySensor,
    .debugDescription = kHAPServiceDebugDescription_HumiditySensor,
    .properties       = {.primaryService = false,
                         .hidden         = false,
                         .ble            = {.supportsConfiguration = false}},
    .characteristics  = (const HAPCharacteristic *const[]){&dev_humidity, NULL}};

/* --- Battery ---------------------------------------------------------------------- */
/* The level from the device's battery voltage, the low status from it and
 * from a valve's motor (bridge/include/bridge.h, "Battery"). */
static HAPError read_level(HAPAccessoryServerRef                   *s,
                           const HAPUInt8CharacteristicReadRequest *rq,
                           uint8_t                                 *v,
                           void                                    *ctx) {
    (void)s;
    (void)ctx;
    if (device_of(rq->accessory) == NULL) {
        return kHAPError_InvalidState;
    }
    *v = bridge_device_battery_get((uint8_t)hk_device_db_dev(rq->accessory));
    return kHAPError_None;
}

static HAPError read_charging(HAPAccessoryServerRef                   *s,
                              const HAPUInt8CharacteristicReadRequest *rq,
                              uint8_t                                 *v,
                              void                                    *ctx) {
    (void)s;
    (void)rq;
    (void)ctx;
    *v = kHAPCharacteristicValue_ChargingState_NotChargeable;
    return kHAPError_None;
}

static HAPError read_low(HAPAccessoryServerRef                   *s,
                         const HAPUInt8CharacteristicReadRequest *rq,
                         uint8_t                                 *v,
                         void                                    *ctx) {
    (void)s;
    (void)ctx;
    const struct bridge_device *d = device_of(rq->accessory);
    if (d == NULL) {
        return kHAPError_InvalidState;
    }
    *v = (d->flags & BRIDGE_DEVICE_LOW) ? kHAPCharacteristicValue_StatusLowBattery_Low
                                        : kHAPCharacteristicValue_StatusLowBattery_Normal;
    return kHAPError_None;
}

static const HAPUInt8Characteristic battery_level = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_BATTERY_LEVEL,
    .characteristicType = &kHAPCharacteristicType_BatteryLevel,
    .debugDescription   = kHAPCharacteristicDebugDescription_BatteryLevel,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_Percentage,
    .constraints        = {.minimumValue = 0, .maximumValue = 100, .stepValue = 1},
    .callbacks          = {.handleRead = read_level}};

static const HAPUInt8Characteristic charging = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_CHARGING,
    .characteristicType = &kHAPCharacteristicType_ChargingState,
    .debugDescription   = kHAPCharacteristicDebugDescription_ChargingState,
    .properties         = PROPS(true, false, false),
    .units              = kHAPCharacteristicUnits_None,
    .constraints        = {.minimumValue = 0, .maximumValue = 2, .stepValue = 1},
    .callbacks          = {.handleRead = read_charging}};

static const HAPUInt8Characteristic low_battery = {
    .format             = kHAPCharacteristicFormat_UInt8,
    .iid                = IID_LOW_BATTERY,
    .characteristicType = &kHAPCharacteristicType_StatusLowBattery,
    .debugDescription   = kHAPCharacteristicDebugDescription_StatusLowBattery,
    .properties         = PROPS(true, false, true),
    .units              = kHAPCharacteristicUnits_None,
    .constraints        = {.minimumValue = 0, .maximumValue = 1, .stepValue = 1},
    .callbacks          = {.handleRead = read_low}};

static const HAPService battery = {.iid              = IID_BATTERY,
                                   .serviceType      = &kHAPServiceType_BatteryService,
                                   .debugDescription = kHAPServiceDebugDescription_BatteryService,
                                   .properties       = {.primaryService = false,
                                                        .hidden         = false,
                                                        .ble = {.supportsConfiguration = false}},
                                   .characteristics  = (const HAPCharacteristic *const[]){
                                       &battery_level, &charging, &low_battery, NULL}};

/* --- Accessories ------------------------------------------------------------------ */
static const HAPService *const device_services[] = {
    &deviceInformationService, &temp_sensor, &humidity_sensor, &battery, NULL};
static const HAPService *const zone_services[] = {&deviceInformationService, &thermostat, NULL};

static HAPError
identify(HAPAccessoryServerRef *s, const HAPAccessoryIdentifyRequest *r, void *ctx) {
    (void)s;
    (void)r;
    (void)ctx;
    return kHAPError_None; /* stage H3 may make the device show itself */
}

/* The name, model and serial number here only satisfy the ADK's checks:
 * HomeKit reads them through deviceInformationService. The firmware of a
 * device is not known to the bridge, so it reads 0 until stage H3 learns
 * it. tado made the device, so it is named as the manufacturer. */
#define DEVICE(i)                                                  \
    {                                                              \
        .aid             = HK_AID_DEVICE(i),                       \
        .category        = kHAPAccessoryCategory_BridgedAccessory, \
        .name            = "Device",                               \
        .manufacturer    = "tado",                                 \
        .model           = "Device",                               \
        .serialNumber    = "00",                                   \
        .firmwareVersion = "0",                                    \
        .hardwareVersion = NULL,                                   \
        .services        = device_services,                        \
        .callbacks       = {.identify = identify},                 \
    }
#define DEVICE4(i)  DEVICE(i), DEVICE(i + 1u), DEVICE(i + 2u), DEVICE(i + 3u)
#define DEVICE16(i) DEVICE4(i), DEVICE4(i + 4u), DEVICE4(i + 8u), DEVICE4(i + 12u)

const HAPAccessory hk_device_accessories[2u * BRIDGE_DEVICES_MAX] = {DEVICE16(0u),
                                                                     DEVICE16(16u),
                                                                     DEVICE16(32u),
                                                                     DEVICE16(48u),
                                                                     DEVICE16(64u),
                                                                     DEVICE16(80u),
                                                                     DEVICE16(96u),
                                                                     DEVICE16(112u)};
_Static_assert(BRIDGE_DEVICES_MAX == 64u, "hk_device_accessories lists 64 under each generation");

/* A zone accessory is tado's zone, so tado is named as for a device. */
#define ZONE_ACC(i)                                                \
    {                                                              \
        .aid             = HK_AID_ZONE(i),                         \
        .category        = kHAPAccessoryCategory_BridgedAccessory, \
        .name            = "Zone",                                 \
        .manufacturer    = "tado",                                 \
        .model           = "Zone",                                 \
        .serialNumber    = "00",                                   \
        .firmwareVersion = "0",                                    \
        .hardwareVersion = NULL,                                   \
        .services        = zone_services,                          \
        .callbacks       = {.identify = identify},                 \
    }
#define ZONE_ACC4(i)  ZONE_ACC(i), ZONE_ACC(i + 1u), ZONE_ACC(i + 2u), ZONE_ACC(i + 3u)
#define ZONE_ACC16(i) ZONE_ACC4(i), ZONE_ACC4(i + 4u), ZONE_ACC4(i + 8u), ZONE_ACC4(i + 12u)

const HAPAccessory hk_zone_accessories[2u * BRIDGE_ZONES_MAX] = {ZONE_ACC16(0u), ZONE_ACC16(16u)};
_Static_assert(BRIDGE_ZONES_MAX == 16u, "hk_zone_accessories lists 16 under each generation");

/* --- Hot water -------------------------------------------------------------------- */
/* A switch for the prototype; stage H4 settles how hot water shows (a
 * switch, or a thermostat where the boiler takes a temperature). */
static HAPError
read_on(HAPAccessoryServerRef *s, const HAPBoolCharacteristicReadRequest *rq, bool *v, void *ctx) {
    (void)s;
    (void)rq;
    (void)ctx;
    const struct bridge_hot_water *h = bridge_hot_water_get();
    if (h == NULL) {
        return kHAPError_InvalidState;
    }
    *v = h->on;
    return kHAPError_None;
}

static HAPError
write_on(HAPAccessoryServerRef *s, const HAPBoolCharacteristicWriteRequest *rq, bool v, void *ctx) {
    (void)s;
    (void)rq;
    (void)ctx;
    return bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, v) ? kHAPError_None
                                                               : kHAPError_InvalidState;
}

static const HAPBoolCharacteristic switch_on = {
    .format             = kHAPCharacteristicFormat_Bool,
    .iid                = IID_SWITCH_ON,
    .characteristicType = &kHAPCharacteristicType_On,
    .debugDescription   = kHAPCharacteristicDebugDescription_On,
    .properties         = PROPS(true, true, true),
    .callbacks          = {.handleRead = read_on, .handleWrite = write_on}};

static const HAPService hot_water_switch = {
    .iid              = IID_SWITCH,
    .serviceType      = &kHAPServiceType_Switch,
    .debugDescription = kHAPServiceDebugDescription_Switch,
    .properties       = {.primaryService = true,
                         .hidden         = false,
                         .ble            = {.supportsConfiguration = false}},
    .characteristics  = (const HAPCharacteristic *const[]){&switch_on, NULL}};

const HAPService *const hk_hot_water_services[] = {
    &accessoryInformationService, &hot_water_switch, NULL};

/* --- Events ----------------------------------------------------------------------- */
void hk_device_db_raise(HAPAccessoryServerRef *server,
                        const HAPAccessory    *accessory,
                        uint8_t                changed) {
    static const struct {
        uint8_t                  bit;
        const HAPCharacteristic *c;
        const HAPService        *s;
    } map[] = {
        {BRIDGE_CHANGE_TEMP, &current_temp, &thermostat},
        {BRIDGE_CHANGE_TARGET, &target_temp, &thermostat},
        {BRIDGE_CHANGE_HUMIDITY, &humidity, &thermostat},
        {BRIDGE_CHANGE_MODE, &target_state, &thermostat},
        {BRIDGE_CHANGE_HEATING, &current_state, &thermostat},
        {BRIDGE_CHANGE_DEMAND, &demand, &thermostat},
        {BRIDGE_CHANGE_TEMP, &dev_temp, &temp_sensor},
        {BRIDGE_CHANGE_HUMIDITY, &dev_humidity, &humidity_sensor},
        {BRIDGE_CHANGE_BATTERY, &battery_level, &battery},
        {BRIDGE_CHANGE_BATTERY, &low_battery, &battery},
        {BRIDGE_CHANGE_ON, &switch_on, &hot_water_switch},
    };
    /* The same bit means a room's reading on a zone accessory and a
     * device's on a device accessory; each takes only its own services. */
    const HAPService *const *own = hk_device_db_zone(accessory) >= 0  ? zone_services
                                   : hk_device_db_dev(accessory) >= 0 ? device_services
                                                                      : hk_hot_water_services;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        bool mine = false;
        for (size_t k = 0; own[k] != NULL; k++) {
            mine = mine || own[k] == map[i].s;
        }
        if ((changed & map[i].bit) && mine) {
            HAPAccessoryServerRaiseEvent(server, map[i].c, map[i].s, accessory);
        }
    }
}
