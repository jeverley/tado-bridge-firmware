/* Host tests for patches/HomeKitADK, 0002 at the end and first 0001: a session's
 * subscriptions kept as bits. The patched HAPIPAccessoryServer.c is built
 * into this file, so its static functions can be called on the bridge's
 * real attribute database (src/homekit/hk_device_db.h), all 16 zone and
 * 64 device accessories and the hot water: each characteristic that notifies gets
 * one index, subscribing and unsubscribing set and clear its bit, a raised
 * event reaches only the sessions subscribed, and a characteristic past the
 * indexes a session holds is refused. Sending the events needs a secured
 * session, so the bench checks that part (docs/homekit.md, question Q1). */
#include "HAPIPAccessoryServer.c"

#include "hk_db.h"
#include "hk_device_db.h"
#include "bridge_internal.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

/* --- Stand-ins ----------------------------------------------------------------------- */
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
    (void)zone;
    (void)what;
    (void)value;
    return true;
}

bool hk_device_db_port_serial(uint8_t dev, char *buf, size_t n) {
    snprintf(buf, n, "%02X", (unsigned)dev);
    return true;
}

bool hk_device_db_port_zone_serial(uint8_t zone, char *buf, size_t n) {
    snprintf(buf, n, "Z%u", (unsigned)zone);
    return true;
}

bool HAPSessionIsTransient(const HAPSessionRef *session) {
    (void)session;
    return false;
}

static unsigned subscribes, unsubscribes;
void            HAPAccessoryServerHandleSubscribe(HAPAccessoryServerRef   *s,
                                                  HAPSessionRef           *ss,
                                                  const HAPCharacteristic *c,
                                                  const HAPService        *svc,
                                                  const HAPAccessory      *a) {
    subscribes++;
}
void HAPAccessoryServerHandleUnsubscribe(HAPAccessoryServerRef   *s,
                                         HAPSessionRef           *ss,
                                         const HAPCharacteristic *c,
                                         const HAPService        *svc,
                                         const HAPAccessory      *a) {
    unsubscribes++;
}

/* As HAPAccessoryServer.c has it. */
bool HAPAccessoryServerSupportsService(HAPAccessoryServerRef *s,
                                       HAPTransportType       t,
                                       const HAPService      *service) {
    return !(t == kHAPTransportType_IP
             && HAPUUIDAreEqual(service->serviceType, &kHAPServiceType_Pairing));
}

static unsigned timers;
HAPError        HAPPlatformTimerRegister(HAPPlatformTimerRef     *timer,
                                         HAPTime                  deadline,
                                         HAPPlatformTimerCallback cb,
                                         void                    *ctx) {
    timers++;
    *timer = 1;
    return kHAPError_None;
}
void HAPPlatformTimerDeregister(HAPPlatformTimerRef timer) {}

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

/* --- The bridge -------------------------------------------------------------------------- */
#define NOTIFYING                                                                \
    (BRIDGE_ZONES_MAX * HK_ZONE_NOTIFYING + BRIDGE_DEVICES_MAX * HK_DEVICE_NOTIFYING \
     + HK_HOT_WATER_NOTIFYING)
#define REFS ((NOTIFYING + 31u) / 32u) /* as src/homekit/hk_app.c */

static HAPAccessory bridge = {
    .aid             = 1,
    .category        = kHAPAccessoryCategory_Bridges,
    .name            = "Bridge",
    .manufacturer    = "tado-bridge-firmware",
    .model           = "IB01",
    .serialNumber    = "IB0000000000",
    .firmwareVersion = "1",
    .services =
        (const HAPService *const[]){
            &accessoryInformationService, &hapProtocolInformationService, &pairingService, NULL},
};
static HAPAccessory hot_water = {
    .aid             = HK_AID_HOT_WATER,
    .category        = kHAPAccessoryCategory_BridgedAccessory,
    .name            = "Hot water",
    .manufacturer    = "tado-bridge-firmware",
    .model           = "Hot water",
    .serialNumber    = "IB0000000000-HW",
    .firmwareVersion = "1",
    .services        = hk_hot_water_services,
};

static HAPAccessoryServer          srv;
static const HAPAccessory         *bridged[BRIDGE_ZONES_MAX + BRIDGE_DEVICES_MAX + 2u];
static HAPIPSession                sessions[2];
static HAPIPEventNotificationRef   events[2][REFS];
static HAPIPAccessoryServerStorage storage = {.sessions = sessions, .numSessions = 2};

/* The hot water, the zones and the devices in the lists, as
 * build_bridged() in src/homekit/hk_app.c lists them. */
static void setup(const uint8_t *zones, size_t nz, const uint8_t *devs, size_t n, size_t refs) {
    memset(&srv, 0, sizeof srv);
    memset(sessions, 0, sizeof sessions);
    memset(events, 0, sizeof events);
    size_t k     = 0;
    bridged[k++] = &hot_water;
    for (size_t i = 0; i < nz; i++) {
        bridged[k++] = &hk_zone_accessories[zones[i]];
    }
    for (size_t i = 0; i < n; i++) {
        bridged[k++] = &hk_device_accessories[devs[i]];
    }
    bridged[k]                = NULL;
    srv.primaryAccessory      = &bridge;
    srv.ip.bridgedAccessories = bridged;
    srv.ip.storage            = &storage;
    for (size_t i = 0; i < 2; i++) {
        HAPIPSessionDescriptor *d    = (HAPIPSessionDescriptor *)&sessions[i].descriptor;
        d->server                    = (HAPAccessoryServerRef *)&srv;
        d->securitySession.type      = kHAPIPSecuritySessionType_HAP;
        d->securitySession.isOpen    = true;
        d->securitySession.isSecured = true;
        d->eventNotifications        = events[i];
        d->maxEventNotifications     = refs * kHAPIPEventNotification_NumIndexes;
    }
    subscribes = unsubscribes = timers = 0;
}

static HAPIPSessionDescriptor *session(size_t i) {
    return (HAPIPSessionDescriptor *)&sessions[i].descriptor;
}

static bool lookup(uint64_t                  aid,
                   uint64_t                  iid,
                   const HAPCharacteristic **c,
                   const HAPService        **s,
                   const HAPAccessory      **a) {
    get_db_ctx((HAPAccessoryServerRef *)&srv, aid, iid, c, s, a);
    return *c != NULL;
}

/* A PUT /characteristics entry with only "ev". */
static int32_t subscribe(size_t si, uint64_t aid, uint64_t iid, bool on) {
    const HAPCharacteristic *c;
    const HAPService        *s;
    const HAPAccessory      *a;
    CHECK(lookup(aid, iid, &c, &s, &a));
    HAPIPWriteContextRef ref;
    HAPIPWriteContext   *w = (HAPIPWriteContext *)&ref;
    memset(&ref, 0, sizeof ref);
    w->aid  = aid;
    w->iid  = iid;
    w->type = kHAPIPWriteValueType_None;
    w->ev   = on ? kHAPIPEventNotificationState_Enabled : kHAPIPEventNotificationState_Disabled;
    char            scratch[64];
    HAPIPByteBuffer buf = {.data = scratch, .capacity = sizeof scratch, .limit = sizeof scratch};
    handle_characteristic_write_request(session(si), c, s, a, &ref, &buf);
    return w->status;
}

static bool enabled(size_t si, uint64_t aid, uint64_t iid) {
    const HAPCharacteristic *c;
    const HAPService        *s;
    const HAPAccessory      *a;
    CHECK(lookup(aid, iid, &c, &s, &a));
    return HAPIPSessionAreEventNotificationsEnabled(
        (HAPIPSessionDescriptorRef *)session(si), c, s, a);
}

static void raise_event(uint64_t aid, uint64_t iid) {
    const HAPCharacteristic *c;
    const HAPService        *s;
    const HAPAccessory      *a;
    CHECK(lookup(aid, iid, &c, &s, &a));
    CHECK(engine_raise_event((HAPAccessoryServerRef *)&srv, c, s, a) == kHAPError_None);
}

/* --- Tests ------------------------------------------------------------------------------- */
/* Every characteristic that notifies has one index, in database order;
 * nothing else has one. */
static uint8_t all[BRIDGE_DEVICES_MAX];

static void setup_all(size_t refs) {
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        all[d] = d;
    }
    setup(all, BRIDGE_ZONES_MAX, all, BRIDGE_DEVICES_MAX, refs);
}

static void test_indexes(void) {
    setup_all(REFS);
    HAPIPEventCursor cursor;
    event_cursor_init(&cursor);
    const HAPCharacteristic *c;
    const HAPService        *s;
    const HAPAccessory      *a;
    size_t                   n = 0;
    while (event_cursor_next((HAPAccessoryServerRef *)&srv, &cursor, &c, &s, &a)) {
        CHECK_EQ(cursor.index, n);
        CHECK(((const HAPBaseCharacteristic *)c)->properties.supportsEventNotification);
        size_t index = SIZE_MAX;
        CHECK(event_index((HAPAccessoryServerRef *)&srv,
                          a->aid,
                          ((const HAPBaseCharacteristic *)c)->iid,
                          &index));
        CHECK_EQ(index, n);
        n++;
    }
    CHECK_EQ(n, NOTIFYING);
    /* The hot water comes first, then the zones; the last device's
     * battery last. */
    size_t index;
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_HOT_WATER, 0x51, &index) && index == 0);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_ZONE(0), 0x31, &index) && index == 1);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_ZONE(15), 0x37, &index)
          && index == BRIDGE_ZONES_MAX * HK_ZONE_NOTIFYING);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(0), 0x31, &index)
          && index == 1u + BRIDGE_ZONES_MAX * HK_ZONE_NOTIFYING);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(63), 0x43, &index)
          && index == NOTIFYING - 1u);
    /* Display units, charging state, a name, the bridge's own: no index. */
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, HK_AID_ZONE(0), 0x35, &index));
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(0), 0x42, &index));
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(0), 0x05, &index));
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, 1, 0x02, &index));
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, 999, 0x33, &index));
    /* A session holds them all in REFS structures of 8 bytes. */
    CHECK_EQ(sizeof(HAPIPEventNotificationRef), 8);
    CHECK(REFS * kHAPIPEventNotification_NumIndexes >= NOTIFYING);

    /* Only the zones and devices listed count, so the indexes stay dense. */
    const uint8_t some[] = {3, 10, 63}, zone[] = {2};
    setup(zone, 1, some, 3, REFS);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(10), 0x31, &index)
          && index == 1u + HK_ZONE_NOTIFYING + HK_DEVICE_NOTIFYING);
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, HK_AID_DEVICE(4), 0x31, &index));
    CHECK(!event_index((HAPAccessoryServerRef *)&srv, HK_AID_ZONE(3), 0x31, &index));
}

static void test_subscriptions(void) {
    const uint8_t some[] = {3, 10, 63}, zone[] = {2};
    setup(zone, 1, some, 3, REFS);
    uint64_t z2 = HK_AID_ZONE(2), d63 = HK_AID_DEVICE(63);

    CHECK_EQ(subscribe(0, z2, 0x33, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK_EQ(subscribe(0, z2, 0x34, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK_EQ(subscribe(1, z2, 0x33, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK_EQ(subscribe(0, d63, 0x43, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK(session(0)->numEventNotifications == 3 && session(1)->numEventNotifications == 1);
    CHECK_EQ(subscribes, 4);
    /* Again: no change. */
    CHECK_EQ(subscribe(0, z2, 0x33, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK(session(0)->numEventNotifications == 3 && subscribes == 4);
    /* A characteristic that does not notify is refused before the bits. */
    CHECK_EQ(subscribe(0, z2, 0x35, true),
             kHAPIPAccessoryServerStatusCode_NotificationNotSupported);
    CHECK(enabled(0, z2, 0x33) && enabled(0, z2, 0x34) && enabled(1, z2, 0x33));
    CHECK(!enabled(1, z2, 0x34) && !enabled(0, z2, 0x36) && !enabled(1, d63, 0x43));

    /* An event reaches the sessions subscribed, once until it is sent. */
    raise_event(z2, 0x33);
    CHECK(session(0)->numEventNotificationFlags == 1 && session(1)->numEventNotificationFlags == 1);
    CHECK_EQ(timers, 1);
    raise_event(z2, 0x33);
    CHECK(session(0)->numEventNotificationFlags == 1 && session(1)->numEventNotificationFlags == 1);
    raise_event(z2, 0x34);
    CHECK(session(0)->numEventNotificationFlags == 2 && session(1)->numEventNotificationFlags == 1);
    raise_event(z2, 0x36); /* no one subscribed */
    CHECK(session(0)->numEventNotificationFlags == 2 && session(1)->numEventNotificationFlags == 1);
    CHECK_EQ(timers, 2);

    /* Unsubscribing drops a raised event with the subscription. */
    CHECK_EQ(subscribe(0, z2, 0x34, false), kHAPIPAccessoryServerStatusCode_Success);
    CHECK(session(0)->numEventNotifications == 2 && session(0)->numEventNotificationFlags == 1);
    CHECK(!enabled(0, z2, 0x34) && unsubscribes == 1);
    CHECK_EQ(subscribe(0, z2, 0x34, false), kHAPIPAccessoryServerStatusCode_Success);
    CHECK(session(0)->numEventNotifications == 2 && unsubscribes == 1);
    /* The other session's bits are its own. */
    CHECK(enabled(1, z2, 0x33) && session(1)->numEventNotificationFlags == 1);
    /* Neighbouring bits stay: 0x33 and 0x43 of other words. */
    CHECK(enabled(0, z2, 0x33) && enabled(0, d63, 0x43));
}

/* A session that holds fewer indexes than the database has refuses the
 * rest, as the ADK refused a full list. */
static void test_capacity(void) {
    setup_all(1);
    size_t index;
    /* Zone 5's current state is index 1 + 5 * 6 = 31, its target state 32. */
    uint64_t z5 = HK_AID_ZONE(5);
    CHECK(event_index((HAPAccessoryServerRef *)&srv, z5, 0x31, &index) && index == 31);
    CHECK_EQ(subscribe(0, z5, 0x31, true), kHAPIPAccessoryServerStatusCode_Success);
    CHECK_EQ(subscribe(0, z5, 0x32, true), kHAPIPAccessoryServerStatusCode_OutOfResources);
    CHECK(!enabled(0, z5, 0x32) && session(0)->numEventNotifications == 1);
    raise_event(z5, 0x32); /* past the indexes: nothing */
    CHECK_EQ(session(0)->numEventNotificationFlags, 0);
    raise_event(z5, 0x31);
    CHECK_EQ(session(0)->numEventNotificationFlags, 1);
}

/* patches/HomeKitADK/0002-folded-header.patch: a header value continued on
 * the next line is a bad request, in one piece or byte by byte. Before the
 * patch it stopped the bridge. */
static bool http_error(const char *text, size_t step) {
    static char             in[256];
    HAPIPSessionDescriptor *d = session(0);
    const size_t            n = strlen(text);
    CHECK(n <= sizeof in);
    memcpy(in, text, n);
    d->inboundBuffer = (HAPIPByteBuffer){.data = in, .capacity = sizeof in, .limit = sizeof in};
    prepare_reading_request(d);
    while (d->inboundBuffer.position < n && !d->httpParserError) {
        size_t left = n - d->inboundBuffer.position;
        d->inboundBuffer.position += left < step ? left : step;
        read_http(d);
    }
    return d->httpParserError || d->httpReader.state == util_HTTP_READER_STATE_ERROR;
}

static void test_folded_header(void) {
    setup_all(REFS);
    for (size_t step = 1; step < 64u; step++) {
        CHECK(http_error("GET / HTTP/1.1\r\nA: b\r\n c\r\n\r\n", step));
        CHECK(http_error("GET / HTTP/1.1\r\nA: b\r\n\tc\r\nD: e\r\n\r\n", step));
        CHECK(http_error("GET / HTTP/1.1\r\nContent-Length: 1\r\n 2\r\n\r\n", step));
        CHECK(!http_error("GET / HTTP/1.1\r\nA: b\r\nContent-Length: 0\r\n\r\n", step));
        CHECK(session(0)->httpReader.state == util_HTTP_READER_STATE_DONE);
    }
}

int main(void) {
    zone_reset();
    device_reset();
    test_indexes();
    test_subscriptions();
    test_capacity();
    test_folded_header();
    return TEST_REPORT("test_hk_events");
}
