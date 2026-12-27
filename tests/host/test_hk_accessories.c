/* Host tests for the zone and device accessories (src/homekit/hk_device_db.h)
 * over the model: the ADK's own validation of every zone and device
 * accessory and the hot water's; the attribute counts the storage is sized
 * from; HomeKit reads coming from the model; writes going to it; events
 * raised for each change bit. */
#include "hk_db.h"
#include "hk_device_db.h"
#include "bridge_internal.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include "HAP+Internal.h"
#include "HAPAccessoryValidation.h"
#include "HAPCharacteristic.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

/* --- Ports and stand-ins ------------------------------------------------------------ */
static struct {
    unsigned          n;
    uint8_t           zone;
    enum bridge_command what;
    int32_t           value;
    bool              refuse;
} cmd;

/* The device list's serials (bridge/model/device_slot.c): kept
 * here across fresh(), as the device list keeps them across a restart. */
static uint8_t port_serials[BRIDGE_DEVICES_MAX][8];
void           device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, port_serials[dev < BRIDGE_DEVICES_MAX ? dev : 0], 8);
    if (dev >= BRIDGE_DEVICES_MAX) {
        memset(packed, 0, 8);
    }
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    if (dev < BRIDGE_DEVICES_MAX) {
        memcpy(port_serials[dev], packed, 8);
    }
}

bool command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    cmd.n++;
    cmd.zone  = zone;
    cmd.what  = what;
    cmd.value = value;
    return !cmd.refuse;
}

/* The device list's EUI-64 as the serial number, as src/homekit/hk_app.c
 * gives it; slot 63 has none. */
bool hk_device_db_port_serial(uint8_t dev, char *buf, size_t n) {
    if (dev == 63u || n < 17u) {
        return false;
    }
    snprintf(buf, n, "70AC08FFFE%06X", (unsigned)dev);
    return true;
}

/* A zone's serial number, the bridge's with the zone, as
 * src/homekit/hk_app.c gives it; zone 99 has none. */
bool hk_device_db_port_zone_serial(uint8_t zone, char *buf, size_t n) {
    if (zone == 99u) {
        return false;
    }
    snprintf(buf, n, "IB0000000000-Z%u", (unsigned)zone);
    return true;
}

static struct {
    unsigned            n;
    uint64_t            iids[16];
    const HAPAccessory *acc;
} raised;

void HAPAccessoryServerRaiseEvent(HAPAccessoryServerRef   *server,
                                  const HAPCharacteristic *characteristic,
                                  const HAPService        *service,
                                  const HAPAccessory      *accessory) {
    (void)server;
    (void)service;
    CHECK(raised.n < 16);
    raised.iids[raised.n++] = ((const HAPBaseCharacteristic *)characteristic)->iid;
    raised.acc              = accessory;
}

/* The bridge's own services (src/homekit/hk_db.c) name the ADK's pairing
 * and protocol handlers; these tests never call them. */
#define UNUSED_TLV_READ(fn)                                \
    HAPError fn(HAPAccessoryServerRef                  *s, \
                const HAPTLV8CharacteristicReadRequest *r, \
                HAPTLVWriterRef                        *w, \
                void                                   *c) {                                 \
        CHECK(false);                                      \
        return kHAPError_Unknown;                          \
    }
#define UNUSED_TLV_WRITE(fn)                                 \
    HAPError fn(HAPAccessoryServerRef                   *s,  \
                const HAPTLV8CharacteristicWriteRequest *r,  \
                HAPTLVReaderRef                         *rd, \
                void                                    *c) {                                   \
        CHECK(false);                                        \
        return kHAPError_Unknown;                            \
    }
UNUSED_TLV_READ(HAPHandlePairingPairSetupRead)
UNUSED_TLV_WRITE(HAPHandlePairingPairSetupWrite)
UNUSED_TLV_READ(HAPHandlePairingPairVerifyRead)
UNUSED_TLV_WRITE(HAPHandlePairingPairVerifyWrite)
UNUSED_TLV_READ(HAPHandlePairingPairingPairingsRead)
UNUSED_TLV_WRITE(HAPHandlePairingPairingPairingsWrite)
HAPError HAPHandlePairingPairingFeaturesRead(HAPAccessoryServerRef                   *s,
                                             const HAPUInt8CharacteristicReadRequest *r,
                                             uint8_t                                 *v,
                                             void                                    *c) {
    CHECK(false);
    return kHAPError_Unknown;
}
HAPError HAPHandleHAPProtocolInformationVersionRead(HAPAccessoryServerRef                    *s,
                                                    const HAPStringCharacteristicReadRequest *r,
                                                    char                                     *v,
                                                    size_t                                    n,
                                                    void                                     *c) {
    CHECK(false);
    return kHAPError_Unknown;
}
HAPError HAPHandleServiceSignatureRead(HAPAccessoryServerRef                  *s,
                                       const HAPDataCharacteristicReadRequest *r,
                                       void                                   *v,
                                       size_t                                  n,
                                       size_t                                 *got,
                                       void                                   *c) {
    CHECK(false);
    return kHAPError_Unknown;
}

static HAPAccessory accessory(uint64_t aid, const char *name, const HAPService *const *services) {
    return (HAPAccessory){
        .aid             = aid,
        .category        = kHAPAccessoryCategory_BridgedAccessory,
        .name            = name,
        .manufacturer    = "tado-bridge-firmware",
        .model           = "Hot water",
        .serialNumber    = "IB0000000000-HW",
        .firmwareVersion = "1",
        .hardwareVersion = "1",
        .services        = services,
    };
}

static const HAPBaseCharacteristic *
find_char(const HAPService *const *services, uint64_t iid, const HAPService **in) {
    for (size_t i = 0; services[i]; i++) {
        for (size_t j = 0; services[i]->characteristics[j]; j++) {
            const HAPBaseCharacteristic *c = services[i]->characteristics[j];
            if (c->iid == iid) {
                *in = services[i];
                return c;
            }
        }
    }
    return NULL;
}

/* --- Accessories ----------------------------------------------------------------------- */
static void count(const HAPService *const *services, unsigned *attributes, unsigned *notifying) {
    *attributes = *notifying = 0;
    for (size_t i = 0; services[i]; i++) {
        (*attributes)++;
        for (size_t j = 0; services[i]->characteristics[j]; j++) {
            const HAPBaseCharacteristic *c = services[i]->characteristics[j];
            (*attributes)++;
            *notifying += c->properties.supportsEventNotification;
            /* Unique within the accessory. */
            const HAPService *in;
            CHECK(find_char(services, c->iid, &in) == c);
        }
    }
}

static void test_accessories(void) {
    unsigned a, n;
    count(hk_device_accessories[0].services, &a, &n);
    CHECK_EQ(a, HK_DEVICE_ATTRIBUTES);
    CHECK_EQ(n, HK_DEVICE_NOTIFYING);
    count(hk_zone_accessories[0].services, &a, &n);
    CHECK_EQ(a, HK_ZONE_ATTRIBUTES);
    CHECK_EQ(n, HK_ZONE_NOTIFYING);
    count(hk_hot_water_services, &a, &n);
    CHECK_EQ(a, HK_HOT_WATER_ATTRIBUTES);
    CHECK_EQ(n, HK_HOT_WATER_NOTIFYING);
    /* The bridge's own services notify nothing, so src/homekit/hk_app.c's
     * subscription bits need cover only the zones, the devices and the hot
     * water. */
    const HAPService *const bridge[] = {
        &accessoryInformationService, &hapProtocolInformationService, &pairingService, NULL};
    count(bridge, &a, &n);
    CHECK_EQ(n, 0);

    /* The ADK's own checks, which HAPAccessoryServerStartBridge() asserts,
     * on every zone and device accessory; each aid is its slot's under its
     * generation and no other accessory's (src/devlist.h: a reused slot
     * takes its other generation; zone_add() the same). */
    for (unsigned gen = 0; gen < 2u; gen++) {
        for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
            const HAPAccessory *acc = &hk_device_accessories[HK_DEVICE_ACCESSORY(d, gen)];
            CHECK(HAPBridgedAccessoryIsValid(acc));
            CHECK_EQ(acc->aid, HK_AID_DEVICE0 + d + 64u * gen);
            CHECK_EQ(hk_device_db_dev(acc), d);
            CHECK_EQ(hk_device_db_zone(acc), -1);
            CHECK(acc->aid != 1u && acc->aid != HK_AID_HOT_WATER);
            CHECK(acc->services == hk_device_accessories[0].services);
        }
        for (uint8_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
            const HAPAccessory *acc = &hk_zone_accessories[HK_ZONE_ACCESSORY(i, gen)];
            CHECK(HAPBridgedAccessoryIsValid(acc));
            CHECK_EQ(acc->aid, HK_AID_ZONE0 + i + 16u * gen);
            CHECK_EQ(hk_device_db_zone(acc), i);
            CHECK_EQ(hk_device_db_dev(acc), -1);
            CHECK(acc->aid > HK_AID_DEVICE(2u * BRIDGE_DEVICES_MAX - 1u));
            CHECK(acc->services == hk_zone_accessories[0].services);
        }
    }
    HAPAccessory past = hk_device_accessories[0];
    past.aid          = HK_AID_DEVICE(2u * BRIDGE_DEVICES_MAX);
    CHECK_EQ(hk_device_db_dev(&past), -1);
    past.aid = HK_AID_ZONE(2u * BRIDGE_ZONES_MAX);
    CHECK_EQ(hk_device_db_zone(&past), -1);
    HAPAccessory hw = accessory(HK_AID_HOT_WATER, "Hot water", hk_hot_water_services);
    CHECK(HAPBridgedAccessoryIsValid(&hw));
    CHECK_EQ(hk_device_db_dev(&hw), -1);
    CHECK_EQ(hk_device_db_zone(&hw), -1);
    CHECK(HK_AID_HOT_WATER < HK_AID_DEVICE0);

    /* The demand is Eve's valve position, E863F12E-079E-48FF-8F27-
     * 9C2605A29F52, a percentage that only reads and notifies. */
    const HAPService            *svc;
    const HAPBaseCharacteristic *c       = find_char(hk_zone_accessories[0].services, 0x37, &svc);
    static const uint8_t         eve[16] = {0xE8,
                                            0x63,
                                            0xF1,
                                            0x2E,
                                            0x07,
                                            0x9E,
                                            0x48,
                                            0xFF,
                                            0x8F,
                                            0x27,
                                            0x9C,
                                            0x26,
                                            0x05,
                                            0xA2,
                                            0x9F,
                                            0x52};
    CHECK(c != NULL && c->format == kHAPCharacteristicFormat_UInt8);
    for (size_t i = 0; c && i < 16u; i++) {
        CHECK_EQ(c->characteristicType->bytes[15u - i], eve[i]); /* the ADK keeps it reversed */
    }
    CHECK(c && !HAPUUIDIsAppleDefined(c->characteristicType));
    CHECK(c && c->properties.readable && !c->properties.writable
          && c->properties.supportsEventNotification);
}

/* A string characteristic's read. */
static HAPError read_string(const HAPAccessory *acc, uint64_t iid, char *v, size_t n) {
    const HAPService                  *svc;
    const HAPStringCharacteristic     *c  = (const void *)find_char(acc->services, iid, &svc);
    HAPStringCharacteristicReadRequest rq = {.characteristic = c, .service = svc, .accessory = acc};
    return c->callbacks.handleRead(NULL, &rq, v, n, NULL);
}

static HAPError read_float(const HAPAccessory *acc, uint64_t iid, float *v) {
    const HAPService                 *svc;
    const HAPFloatCharacteristic     *c  = (const void *)find_char(acc->services, iid, &svc);
    HAPFloatCharacteristicReadRequest rq = {.characteristic = c, .service = svc, .accessory = acc};
    return c->callbacks.handleRead(NULL, &rq, v, NULL);
}

static HAPError read_u8(const HAPAccessory *acc, uint64_t iid, uint8_t *v) {
    const HAPService                 *svc;
    const HAPUInt8Characteristic     *c  = (const void *)find_char(acc->services, iid, &svc);
    HAPUInt8CharacteristicReadRequest rq = {.characteristic = c, .service = svc, .accessory = acc};
    return c->callbacks.handleRead(NULL, &rq, v, NULL);
}

#define NEAR(v, x) ((v) > (x) - 0.005f && (v) < (x) + 0.005f)

/* HomeKit's reads come from the model: each device's own readings and
 * battery, each zone's setpoint, mode, readings and demand; and each change
 * bit raises its characteristics' events on the accessory it belongs to. */
static void test_reads_and_events(void) {
    zone_reset();
    device_reset();
    zone_add(5, "Office");
    device_zone_set(7, 5, BRIDGE_KIND_VALVE);
    device_zone_set(8, 5, BRIDGE_KIND_VALVE);
    device_zone_set(63, 5, BRIDGE_KIND_SENSOR);
    device_temp_set(7, 1690);
    device_humidity_set(7, 5900);
    device_temp_set(8, 1750);
    zone_measuring_set(5, 8);
    device_demand_set(8, 42);
    zone_target_set(5, 1500);
    device_battery_set(7, 2600, 0); /* 50 % of 2 AA */
    device_battery_set(8, 2100, 0); /* under 2200: low */
    const HAPAccessory *a7 = &hk_device_accessories[7], *a8 = &hk_device_accessories[8];
    const HAPAccessory *z = &hk_zone_accessories[0];

    char str[65];
    CHECK(read_string(z, 0x05, str, sizeof str) == kHAPError_None && strcmp(str, "Office") == 0);
    CHECK(read_string(z, 0x04, str, sizeof str) == kHAPError_None && strcmp(str, "Zone") == 0);
    CHECK(read_string(z, 0x06, str, sizeof str) == kHAPError_None
          && strcmp(str, "IB0000000000-Z5") == 0);
    CHECK(read_string(a7, 0x05, str, sizeof str) == kHAPError_None
          && strcmp(str, "Office valve") == 0);
    CHECK(read_string(a8, 0x05, str, sizeof str) == kHAPError_None
          && strcmp(str, "Office valve 2") == 0);
    CHECK(read_string(a7, 0x04, str, sizeof str) == kHAPError_None
          && strcmp(str, "Smart Radiator Thermostat") == 0);
    CHECK(read_string(a7, 0x06, str, sizeof str) == kHAPError_None
          && strcmp(str, "70AC08FFFE000007") == 0);
    /* tado's serial once the device has named itself. */
    device_serial_set(7, "VA1234567807");
    CHECK(read_string(a7, 0x06, str, sizeof str) == kHAPError_None
          && strcmp(str, "VA1234567807") == 0);
    device_serial_set(63, "SU0000000063");
    CHECK(read_string(&hk_device_accessories[63], 0x06, str, sizeof str) == kHAPError_None
          && strcmp(str, "SU0000000063") == 0);
    CHECK(read_string(a7, 0x05, str, sizeof str) == kHAPError_None
          && strcmp(str, "tado Smart Radiator Thermostat VA1234567807") == 0);
    memset(port_serials[63], 0, 8); /* the slot went to another device (src/devlist.c) */
    device_clear(63);
    device_zone_set(63, 5, BRIDGE_KIND_SENSOR);
    CHECK(read_string(a7, 0x05, str, 8) == kHAPError_OutOfResources); /* too small a buffer */
    /* A device without a serial number answers with an error. */
    CHECK(read_string(&hk_device_accessories[63], 0x06, str, sizeof str) != kHAPError_None);

    /* Each device its own readings; the zone its measuring device's. */
    float v = 0;
    CHECK(read_float(a7, 0x31, &v) == kHAPError_None && NEAR(v, 16.90f));
    CHECK(read_float(a8, 0x31, &v) == kHAPError_None && NEAR(v, 17.50f));
    CHECK(read_float(a7, 0x39, &v) == kHAPError_None && NEAR(v, 59.00f));
    CHECK(read_float(z, 0x33, &v) == kHAPError_None && NEAR(v, 17.50f));
    CHECK(read_float(z, 0x36, &v) == kHAPError_None && NEAR(v, 59.00f)); /* 8 has none: 7's */
    CHECK(read_float(z, 0x34, &v) == kHAPError_None && NEAR(v, 15.00f));
    uint8_t u = 0xFF;
    CHECK(read_u8(z, 0x37, &u) == kHAPError_None && u == 42);
    CHECK(read_u8(z, 0x32, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_TargetHeatingCoolingState_Heat);
    CHECK(read_u8(z, 0x31, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_CurrentHeatingCoolingState_Heat);
    CHECK(read_u8(a7, 0x41, &u) == kHAPError_None && u == 50);
    CHECK(read_u8(a8, 0x41, &u) == kHAPError_None && u == 0);
    CHECK(read_u8(a7, 0x43, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_StatusLowBattery_Normal);
    CHECK(read_u8(a8, 0x43, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_StatusLowBattery_Low);
    CHECK(read_u8(a8, 0x42, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_ChargingState_NotChargeable);

    /* The ADK's own read, which panics on a value outside a
     * characteristic's limits: a sensor's fault value or a server's setpoint
     * reads as the nearest one within them. */
    static HAPAccessoryServerRef none; /* the ADK wants one, the handlers do not use it */
    static const struct {
        int16_t  temp, setpoint;
        uint16_t humidity;
    } odd[] = {{-1100, 2600, 12000},
               {6100, 0, 0},
               {INT16_MIN, INT16_MIN, UINT16_MAX},
               {INT16_MAX, INT16_MAX, 10001}};
    for (size_t i = 0; i < sizeof odd / sizeof odd[0]; i++) {
        device_temp_set(8, odd[i].temp);
        device_humidity_set(8, odd[i].humidity);
        zone_target_set(5, odd[i].setpoint);
        const struct {
            const HAPAccessory *acc;
            uint64_t            iid;
        } reads[] = {{z, 0x33}, {z, 0x34}, {z, 0x36}, {a8, 0x31}, {a8, 0x39}};
        for (size_t k = 0; k < sizeof reads / sizeof reads[0]; k++) {
            const HAPService             *in;
            const HAPFloatCharacteristic *c =
                (const void *)find_char(reads[k].acc->services, reads[k].iid, &in);
            HAPFloatCharacteristicReadRequest any = {.transportType  = kHAPTransportType_IP,
                                                     .characteristic = c,
                                                     .service        = in,
                                                     .accessory      = reads[k].acc};
            CHECK(HAPFloatCharacteristicHandleRead(&none, &any, &v, NULL) == kHAPError_None);
            CHECK(v >= c->constraints.minimumValue && v <= c->constraints.maximumValue);
        }
    }
    device_temp_set(8, 1750);
    device_humidity_set(8, 5900);
    zone_target_set(5, 1500);

    /* A write on the zone goes through the model to the port. */
    const HAPService                  *svc;
    const HAPFloatCharacteristic      *sp  = (const void *)find_char(z->services, 0x34, &svc);
    HAPFloatCharacteristicWriteRequest wrq = {.characteristic = sp, .service = svc, .accessory = z};
    memset(&cmd, 0, sizeof cmd);
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 21.5f, NULL) == kHAPError_None);
    CHECK(cmd.n == 1 && cmd.zone == 5 && cmd.what == BRIDGE_COMMAND_TARGET && cmd.value == 2150);
    CHECK(read_float(z, 0x34, &v) == kHAPError_None && NEAR(v, 21.50f));

    /* Power and target in one request, as a controller sends them to turn
     * an off room on (Tado CE does, as the stock bridge refuses a second
     * write within seconds): the ADK calls each handler in turn, and both
     * go out and both are read back. */
    const HAPUInt8Characteristic      *ts  = (const void *)find_char(z->services, 0x32, &svc);
    HAPUInt8CharacteristicWriteRequest mrq = {.characteristic = ts, .service = svc, .accessory = z};
    CHECK(ts->callbacks.handleWrite(
              NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Off, NULL)
          == kHAPError_None);
    CHECK(!bridge_zone_get(5)->heat && cmd.n == 2);
    (void)bridge_zone_changes_take(0);
    CHECK(ts->callbacks.handleWrite(
              NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Heat, NULL)
          == kHAPError_None);
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 19.0f, NULL) == kHAPError_None);
    CHECK(cmd.n == 4 && cmd.what == BRIDGE_COMMAND_TARGET && cmd.value == 1900);
    CHECK(bridge_zone_get(5)->heat && bridge_zone_get(5)->target_c100 == 1900);
    CHECK_EQ(bridge_zone_changes_take(0), BRIDGE_CHANGE_MODE | BRIDGE_CHANGE_TARGET);
    CHECK(read_u8(z, 0x32, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_TargetHeatingCoolingState_Heat);
    CHECK(read_float(z, 0x34, &v) == kHAPError_None && NEAR(v, 19.00f));

    /* Auto is the week. With a server it is not offered (the test's own
     * build says which), and a port with no week for the room refuses it. */
    CHECK_EQ(ts->constraints.validValues[2] != NULL, SERVER_MODE_NONE);
    CHECK(ts->callbacks.handleWrite(
              NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Auto, NULL)
          == kHAPError_None);
    CHECK(cmd.n == 5 && cmd.what == BRIDGE_COMMAND_RESUME && cmd.zone == 5);
    CHECK(read_u8(z, 0x32, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_TargetHeatingCoolingState_Auto);
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 19.0f, NULL) == kHAPError_None);
    CHECK(read_u8(z, 0x32, &u) == kHAPError_None
          && u == kHAPCharacteristicValue_TargetHeatingCoolingState_Heat);
    cmd.refuse = true;
    CHECK(ts->callbacks.handleWrite(
              NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Auto, NULL)
          != kHAPError_None);
    cmd.refuse = false;

    /* A device or zone not shown answers with an error, not stale data,
     * and its writes go nowhere. So does the slot's other generation. */
    const HAPAccessory *gone = &hk_device_accessories[9];
    CHECK(read_float(gone, 0x31, &v) != kHAPError_None);
    CHECK(read_string(gone, 0x05, str, sizeof str) != kHAPError_None);
    const HAPAccessory *empty = &hk_zone_accessories[1], *other = &hk_zone_accessories[16];
    CHECK(read_float(empty, 0x33, &v) != kHAPError_None);
    CHECK(read_string(empty, 0x05, str, sizeof str) != kHAPError_None);
    CHECK(read_float(other, 0x33, &v) != kHAPError_None);
    wrq.accessory = other;
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 20.0f, NULL) != kHAPError_None && cmd.n == 7);
    wrq.accessory = empty;
    CHECK(sp->callbacks.handleWrite(NULL, &wrq, 20.0f, NULL) != kHAPError_None && cmd.n == 7);
    /* Auto for a room that is gone must not reach the hot water, which is zone 0. */
    zone_hot_water_add();
    const HAPAccessory *stale[] = {other, empty};
    for (size_t i = 0; i < 2u; i++) {
        mrq.accessory = stale[i];
        CHECK(ts->callbacks.handleWrite(
                  NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Auto, NULL)
              != kHAPError_None);
        CHECK(ts->callbacks.handleWrite(
                  NULL, &mrq, kHAPCharacteristicValue_TargetHeatingCoolingState_Off, NULL)
              != kHAPError_None);
    }
    CHECK_EQ(cmd.n, 7);

    /* Events: each bit raises only the accessory's own characteristics. */
    memset(&raised, 0, sizeof raised);
    hk_device_db_raise(NULL, a7, bridge_device_changes_take(7));
    /* temperature, humidity, battery level and low */
    CHECK(raised.n == 4 && raised.iids[0] == 0x31 && raised.iids[1] == 0x39);
    CHECK(raised.acc == a7);
    memset(&raised, 0, sizeof raised);
    hk_device_db_raise(NULL,
                       z,
                       BRIDGE_CHANGE_TEMP | BRIDGE_CHANGE_TARGET | BRIDGE_CHANGE_HUMIDITY | BRIDGE_CHANGE_HEATING
                           | BRIDGE_CHANGE_DEMAND);
    /* current temperature, setpoint, humidity, heating, demand */
    CHECK_EQ(raised.n, 5);
    CHECK(raised.acc == z);
    memset(&raised, 0, sizeof raised);
    hk_device_db_raise(NULL, z, BRIDGE_CHANGE_MODE | BRIDGE_CHANGE_HEATING | BRIDGE_CHANGE_BATTERY);
    CHECK(raised.n == 2 && raised.iids[0] == 0x32 && raised.iids[1] == 0x31);
    memset(&raised, 0, sizeof raised);
    hk_device_db_raise(NULL, z, BRIDGE_CHANGE_DEMAND);
    CHECK(raised.n == 1 && raised.iids[0] == 0x37);
    memset(&raised, 0, sizeof raised);
    hk_device_db_raise(NULL, a8, BRIDGE_CHANGE_BATTERY | BRIDGE_CHANGE_TARGET | BRIDGE_CHANGE_DEMAND);
    CHECK(raised.n == 2 && raised.iids[0] == 0x41 && raised.iids[1] == 0x43);
}

int main(void) {
    test_accessories();
    test_reads_and_events();
    return TEST_REPORT("test_hk_accessories");
}
