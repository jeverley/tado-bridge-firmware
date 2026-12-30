/* HomeKit on the net task (src/local_protocol.h): the platform, the accessory
 * server's storage and the bridge accessory. */
#include "bridge.h"
#include "bridge_manage.h"
#include "local_protocol.h"

#include "hap_crypto_port.h"
#include "hk_config.h"
#include "hk_db.h"
#include "hk_device_db.h"
#include "hk_mfi.h"
#include "hk_pal.h"
#include "hk_runloop.h"
#include "hk_sd.h"
#include "hk_tcp.h"

#include "HAP+KeyValueStoreDomains.h"
#include "HAP.h"
#include "HAPAccessorySetup.h"

#include "crc32.h"
#include "devlist.h"
#include "log.h"
#include "lwip/netif.h"
#include "net.h"
#include "server/tls.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>
#include <string.h>

/* --- Storage -------------------------------------------------------------------- */
/* Sized for what can change, not for every attribute (docs/homekit.md "Why
 * this fits the IB01"). A controller can subscribe only to characteristics
 * that notify, and patches/HomeKitADK/0001-events.patch keeps a session's
 * subscriptions as two bits for each, 32 to a HAPIPEventNotificationRef:
 * HK_EVENT_REFS covers every zone and device shown and the hot water. The bridge's
 * own services have none. That patch also sends a session's events
 * HK_READS at a time, the rest a second later, so the read contexts need
 * not cover every subscription. HK_READS also bounds one read request:
 * a larger one is answered "out of resources" (HAPIPAccessoryServer.c:1835),
 * which the bench checks against the Home app and Home Assistant (question
 * Q1). Writes come a few at a time; a larger write request is refused the
 * same way (:1399). */
#define HK_NOTIFYING                                                                 \
    (BRIDGE_ZONES_MAX * HK_ZONE_NOTIFYING + BRIDGE_DEVICES_MAX * HK_DEVICE_NOTIFYING \
     + HK_HOT_WATER_NOTIFYING)
#define HK_EVENT_REFS ((HK_NOTIFYING + 31u) / 32u)
#define HK_READS      16u
#define HK_WRITES     8u

static HAPIPSession              sessions[HK_IP_SESSIONS];
static uint8_t                   inbound[HK_IP_SESSIONS][HK_IP_INBOUND];
static uint8_t                   outbound[HK_IP_SESSIONS][HK_IP_OUTBOUND];
static HAPIPEventNotificationRef events[HK_IP_SESSIONS][HK_EVENT_REFS];
static HAPIPReadContextRef       reads[HK_READS];
static HAPIPWriteContextRef      writes[HK_WRITES];
static uint8_t                   scratch[HK_IP_SCRATCH];

static HAPIPAccessoryServerStorage ip_storage = {
    .sessions         = sessions,
    .numSessions      = HK_IP_SESSIONS,
    .readContexts     = reads,
    .numReadContexts  = HK_READS,
    .writeContexts    = writes,
    .numWriteContexts = HK_WRITES,
    .scratchBuffer    = {.bytes = scratch, .numBytes = sizeof scratch},
};

static HAPAccessoryServerRef server;
static HAPPlatform           platform;
static bool                  booted, started;

/* --- The bridge accessory ------------------------------------------------------------ */
/* Named as the stock bridge names itself, "tado Internet Bridge IB...":
 * the name is how a controller tells a tado bridge from other bridges
 * (Tado CE pairs only a bridge whose name has "tado" in it). */
static char name[48], serial[24], firmware[16];

static HAPError
identify(HAPAccessoryServerRef *s, const HAPAccessoryIdentifyRequest *r, void *ctx) {
    (void)s;
    (void)r;
    (void)ctx;
    LOG("homekit: identify");
    return kHAPError_None;
}

/* The manufacturer names this firmware, not tado: the bridge is tado's
 * hardware running other software, and Apple Home shows the field as the
 * maker of what answers. The model names the hardware it runs on. */
static HAPAccessory bridge = {
    .aid             = 1,
    .category        = kHAPAccessoryCategory_Bridges,
    .name            = name,
    .manufacturer    = "tado-bridge-firmware",
    .model           = "IB01",
    .serialNumber    = serial,
    .firmwareVersion = firmware,
    .hardwareVersion = "1",
    .services =
        (const HAPService *const[]){
            &accessoryInformationService, &hapProtocolInformationService, &pairingService, NULL},
    .callbacks = {.identify = identify},
};

/* --- Zones, devices and hot water (bridge/include/bridge.h) ----------------------- */
/* The zone and device accessories are const (src/homekit/hk_device_db.h);
 * only this list of those shown is RAM, and listed and zones_listed mark
 * them, as only a listed accessory may raise events. A zone or device
 * shown later is listed at the next
 * start: when what HomeKit would show has differed from what it shows for
 * HK_RELAYOUT_MS, the server stops and starts again with a new
 * configuration number (relayout()). */
static char                hot_water_serial[20];
static HAPAccessory        hot_water_acc;
static const HAPAccessory *bridged[BRIDGE_ZONES_MAX + BRIDGE_DEVICES_MAX + 2u];
static uint64_t            listed;       /* device slots shown at the start */
static uint64_t            gens;         /* ... and their generations */
static uint16_t            zones_listed; /* zone slots shown at the start */
static uint16_t            zone_gens;    /* ... and theirs */
_Static_assert(BRIDGE_ZONES_MAX <= 16u, "zones_listed has a bit for each zone");
_Static_assert(BRIDGE_DEVICES_MAX <= 64u, "listed has a bit for each device");

/* The zone slots HomeKit would show now, and their generations. */
static void zones_now(uint16_t *l, uint16_t *g) {
    *l = *g = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (bridge_zone_is_shown(i)) {
            *l |= (uint16_t)(1u << i);
            *g |= (uint16_t)(bridge_zone_slot_get(i)->gen << i);
        }
    }
}

/* The device slots HomeKit would show now, and their generations. A device
 * that was removed is not shown; it keeps its slot, and its aid,
 * should it pair again (src/devlist.h). */
static void shown_now(uint64_t *l, uint64_t *g) {
    *l = *g = 0;
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        struct devlist_slot s;
        if (bridge_device_is_shown(d) && devlist_slot(d, &s) && !s.removed) {
            *l |= (uint64_t)1 << d;
            *g |= (uint64_t)s.gen << d;
        }
    }
}

static void build_bridged(void) {
    size_t n = 0;
    if (bridge_hot_water_get()) {
        snprintf(hot_water_serial, sizeof hot_water_serial, "%s-HW", serial);
        hot_water_acc = (HAPAccessory){
            .aid             = HK_AID_HOT_WATER,
            .category        = kHAPAccessoryCategory_BridgedAccessory,
            .name            = "Hot water",
            .manufacturer    = "tado-bridge-firmware",
            .model           = "Hot water",
            .serialNumber    = hot_water_serial,
            .firmwareVersion = firmware,
            .hardwareVersion = "1",
            .services        = hk_hot_water_services,
            .callbacks       = {.identify = identify},
        };
        bridged[n++] = &hot_water_acc;
    }
    zones_now(&zones_listed, &zone_gens);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (zones_listed >> i & 1u) {
            bridged[n++] = &hk_zone_accessories[HK_ZONE_ACCESSORY(i, zone_gens >> i & 1u)];
        }
    }
    shown_now(&listed, &gens);
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        if (listed >> d & 1u) {
            bridged[n++] = &hk_device_accessories[HK_DEVICE_ACCESSORY(d, gens >> d & 1u)];
        }
    }
    bridged[n] = NULL;
}

/* A zone's serial number is the bridge's with the zone number: the zone
 * has no hardware of its own, and its number is the one identity tado
 * gives it. */
bool hk_device_db_port_zone_serial(uint8_t zone, char *buf, size_t n) {
    int w = snprintf(buf, n, "%s-Z%u", serial, (unsigned)zone);
    return w > 0 && (size_t)w < n;
}

/* A device's is its EUI-64 from the device list, the one identity the
 * bridge has for it, until the device names itself with tado's serial
 * (bridge_device_serial_get()) a few minutes after a start. */
bool hk_device_db_port_serial(uint8_t dev, char *buf, size_t n) {
    uint8_t eui[8];
    if (!devlist_entry(dev, eui) || n < 17u) {
        return false;
    }
    for (size_t i = 0; i < 8u; i++) {
        snprintf(buf + 2u * i, 3, "%02X", (unsigned)eui[i]);
    }
    return true;
}

/* Domain 0x00 is the firmware's own (src/homekit/hk_pal.c keys 0-2): the
 * hash of the last start's zones, kept over a HomeKit reset like the setup
 * information. The layout it is worked out from is the bridge framework's
 * (bridge/storage/snapshot.h). */
#define KVS_DOMAIN_OWN      0x00u
#define KVS_KEY_CONFIG_HASH 0x03u
#define HK_RELAYOUT_MS      30000u

/* The model's, which holds the zones shown and their generations, and
 * which device slots are shown under which generation, as an accessory's
 * aid follows its generation. */
static uint32_t config_hash_of(uint64_t l, uint64_t g) {
    uint32_t h = bridge_layout_hash_get();
    uint8_t  b[sizeof h + 2u * sizeof l];
    memcpy(b, &h, sizeof h);
    memcpy(b + sizeof h, &l, sizeof l);
    memcpy(b + sizeof h + sizeof l, &g, sizeof g);
#if BRIDGE_CONFIGURABLE
    b[0] ^= 1u; /* this image offers Auto too, which a paired controller must learn */
#endif
    return crc32_ieee(b, sizeof b);
}

static uint32_t config_hash(void) {
    return config_hash_of(listed, gens);
}

static bool config_changed(void) {
    uint32_t now_hash = config_hash(), old_hash = 0;
    size_t   len   = 0;
    bool     found = false;
    bridge_kvs_get(KVS_DOMAIN_OWN, KVS_KEY_CONFIG_HASH, &old_hash, sizeof old_hash, &len, &found);
    bool changed = !found || len != sizeof old_hash || old_hash != now_hash;
    if (changed) {
        bridge_kvs_set(
            KVS_DOMAIN_OWN, KVS_KEY_CONFIG_HASH, &now_hash, sizeof now_hash, xTaskGetTickCount());
    }
    return changed;
}

static bool relayout_stopping, restart_due;

static void state_changed(HAPAccessoryServerRef *s, void *ctx) {
    (void)ctx;
    switch (HAPAccessoryServerGetState(s)) {
        case kHAPAccessoryServerState_Idle:
            LOG("homekit: server idle");
            restart_due = relayout_stopping;
            break;
        case kHAPAccessoryServerState_Running:
            LOG("homekit: server running on port %u, %s",
                (unsigned)HK_TCP_PORT,
                HAPAccessoryServerIsPaired(s) ? "paired" : "not paired");
            break;
        case kHAPAccessoryServerState_Stopping:
            LOG("homekit: server stopping");
            break;
    }
}

static void log_setup(void) {
    HAPSetupPayload payload;
    HAPAccessorySetupGetSetupPayload(&payload,
                                     hk_pal_setup_code(),
                                     hk_pal_setup_id(),
                                     (HAPAccessorySetupSetupPayloadFlags){.ipSupported = true},
                                     kHAPAccessoryCategory_Bridges);
    /* Logged over RTT only, for the owner on the bench. Stage H5 uses the
     * label's code instead and stops logging it. */
    LOG("homekit: not paired: setup code %s, QR payload %s",
        hk_pal_setup_code()->stringValue,
        payload.stringValue);
}

void hap_crypto_port_pause(void) {
    watchdog_make_room(WDG_NET, 20);
}

void hap_crypto_port_breathe(void) {
    watchdog_make_room(WDG_NET, 600);
}

/* --- Net task --------------------------------------------------------------------- */
void local_protocol_boot(void) {
    while (!bridge_kvs_is_ready()) {
        watchdog_checkin(WDG_NET);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    struct bridge_info info;
    bridge_info_get(&info);
    snprintf(serial, sizeof serial, "%s", info.serial[0] ? info.serial : "unknown");
    snprintf(name, sizeof name, "tado Internet Bridge %s", serial);
    snprintf(firmware, sizeof firmware, "%lu", (unsigned long)info.run_ver);

    for (size_t i = 0; i < HK_IP_SESSIONS; i++) {
        sessions[i] = (HAPIPSession){
            .inboundBuffer         = {.bytes = inbound[i], .numBytes = sizeof inbound[i]},
            .outboundBuffer        = {.bytes = outbound[i], .numBytes = sizeof outbound[i]},
            .eventNotifications    = events[i],
            .numEventNotifications = HK_EVENT_REFS,
        };
    }
    /* Made before the network is up: the verifier's SRP work then has the
     * heap to itself (docs/homekit.md "Why this fits the IB01"). */
    platform.keyValueStore  = hk_pal_kvs();
    platform.accessorySetup = hk_pal_setup_boot();
    /* The MFi coprocessor, if it answers (src/homekit/hk_mfi.h); without
     * it the ADK pairs with the setup code alone. */
    platform.authentication.mfiHWAuth = hk_mfi_probe();
    booted                            = true;
}

/* A new configuration number when the devices or zones changed since
 * the last start, so controllers read the attribute database again. */
static uint32_t started_hash;

static void start_bridge(void) {
    build_bridged();
    bool changed = config_changed();
    started_hash = config_hash();
    HAPAccessoryServerStartBridge(&server, &bridge, bridged, changed);
    if (!HAPAccessoryServerIsPaired(&server)) {
        log_setup();
    }
}

/* What HomeKit would show has changed: once it has stayed so for
 * HK_RELAYOUT_MS (devices come in one by one after a boot), stop the
 * server; state_changed() then sees it idle and local_protocol_poll() starts it with
 * the new list. A controller connected meanwhile reconnects. */
static void relayout(void) {
    static uint32_t since;
    static uint32_t last_check;
    static bool     differs;
    uint32_t        now = xTaskGetTickCount();
    if (relayout_stopping) {
        if (restart_due) {
            relayout_stopping = restart_due = false;
            LOG("homekit: devices or zones changed: starting again with the new list");
            start_bridge();
        }
        return;
    }
    if (now - last_check < pdMS_TO_TICKS(1000)) {
        return;
    }
    last_check = now;
    uint64_t l, g;
    shown_now(&l, &g);
    if (config_hash_of(l, g) == started_hash) {
        differs = false;
        return;
    }
    if (!differs) {
        differs = true;
        since   = now;
        return;
    }
    if (now - since >= pdMS_TO_TICKS(HK_RELAYOUT_MS)) {
        differs           = false;
        relayout_stopping = true;
        HAPAccessoryServerStop(&server);
    }
}

static void start(struct netif *netif) {
    platform.ip.tcpStreamManager = hk_tcp_manager(HK_TCP_PORT);
    platform.ip.serviceDiscovery = hk_sd_init(netif, netif_get_hostname(netif));

    static const HAPAccessoryServerCallbacks callbacks = {.handleUpdatedState = state_changed};
    HAPAccessoryServerOptions                options   = {
                         .maxPairings = kHAPPairingStorage_MinElements,
                         .ip          = {.transport              = &kHAPAccessoryServerTransport_IP,
                                         .accessoryServerStorage = &ip_storage},
    };
    HAPAccessoryServerCreate(&server, &options, &platform, &callbacks, NULL);
    start_bridge();
}

void local_protocol_reset_request(bool everything) {
    /* The domains HAPRestoreFactorySettings() purges
     * (HAPAccessoryServer+Reset.c); provisioning and the manufacturer's
     * domains, the setup information among them, stay. */
    static const uint8_t drop[] = {
        kHAPKeyValueStoreDomain_Configuration,
        kHAPKeyValueStoreDomain_CharacteristicConfiguration,
        kHAPKeyValueStoreDomain_Pairings,
        BRIDGE_KVS_DOMAIN_FRAMEWORK, /* last: only with everything */
    };
    bridge_kvs_reset_request(drop, everything ? sizeof drop : sizeof drop - 1u);
    net_wake();
}

bool local_protocol_poll(struct netif *netif, bool has_addr) {
    if (bridge_kvs_reset_is_pending()) {
        bridge_kvs_reset_apply(xTaskGetTickCount());
    }
    if (bridge_kvs_reset_is_applied()) {
        return false; /* the bridge restarts in a moment; the ADK runs no more */
    }
    if (!booted) {
        return false;
    }
    if (!started && has_addr) {
        started = true;
        start(netif);
    }
    if (!started) {
        return false;
    }
    bool more = false;
#if !SERVER_MODE_NONE
    /* Pair setup and the server's TLS handshake each need most of the heap,
     * so the first controller waits for the handshake to end. */
    if (tls_handshaking() && !HAPAccessoryServerIsPaired(&server)) {
        hk_runloop_poll();
        return false;
    }
#endif
    more = hk_tcp_poll();
    hk_runloop_poll();
    relayout();
    /* A zone's changes go to its zone accessory, a device's to its own. */
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        uint8_t c = bridge_zone_changes_take(i);
        if (c && !relayout_stopping && (zones_listed >> i & 1u)) {
            hk_device_db_raise(
                &server, &hk_zone_accessories[HK_ZONE_ACCESSORY(i, zone_gens >> i & 1u)], c);
        }
    }
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        uint8_t c = bridge_device_changes_take(d);
        if (c && !relayout_stopping && (listed >> d & 1u)) {
            hk_device_db_raise(
                &server, &hk_device_accessories[HK_DEVICE_ACCESSORY(d, gens >> d & 1u)], c);
        }
    }
    uint8_t c = bridge_hot_water_changes_take();
    if (c && !relayout_stopping && hot_water_acc.aid) {
        hk_device_db_raise(&server, &hot_water_acc, c);
    }
    return more || hk_runloop_callbacks() != 0;
}

uint32_t local_protocol_next_ms(void) {
    return started && !bridge_kvs_reset_is_applied() ? hk_runloop_next_ms() : UINT32_MAX;
}

void local_protocol_address_changed(void) {
    if (started) {
        hk_sd_netif_changed();
    }
}
