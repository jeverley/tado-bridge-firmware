/* The rest of the ADK's platform on the bridge: identification, abort, log,
 * random numbers, the key-value store's interface over src/local/model/local_kvs.h,
 * the accessory setup information, and the platform parts this bridge does
 * not have (setup display, NFC, token
 * authentication). */
#include "hk_pal.h"

#include "local/local.h"

#include "HAP.h"
#include "HAPAccessorySetup.h"
#include "HAPCrypto.h"

#include "log.h"
#include "rng.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

/* --- Identification -------------------------------------------------------------- */
uint32_t HAPPlatformGetCompatibilityVersion(void) {
    return HAP_PLATFORM_COMPATIBILITY_VERSION;
}

const char *HAPPlatformGetIdentification(void) {
    return "tado-bridge-firmware";
}

const char *HAPPlatformGetVersion(void) {
    return "1";
}

const char *HAPPlatformGetBuild(void) {
    return "IB01";
}

/* --- Abort, log, random numbers ------------------------------------------------- */
void HAPPlatformAbort(void) {
    fw_panic("homekit: ADK abort", __FILE__, __LINE__);
}

/* The ADK's own messages are compiled out (HAP_LOG_LEVEL 0, to keep it in
 * flash, docs/homekit.md); faults and errors still reach here if a build
 * turns them on. Buffers are never logged: they can hold key material. */
HAPPlatformLogEnabledTypes HAPPlatformLogGetEnabledTypes(const HAPLogObject *log) {
    (void)log;
    return kHAPPlatformLogEnabledTypes_Default;
}

void HAPPlatformLogCapture(const HAPLogObject *log,
                           HAPLogType          type,
                           const char         *message,
                           const void         *bufferBytes,
                           size_t              numBufferBytes) {
    (void)bufferBytes;
    (void)numBufferBytes;
    if (type == kHAPLogType_Error || type == kHAPLogType_Fault || type == kHAPLogType_Default) {
        LOG("hap: %s: %s", log->category ? log->category : "", message);
    }
}

void HAPPlatformRandomNumberFill(void *bytes, size_t numBytes) {
    rng_bytes(bytes, numBytes); /* never weak: panics instead (src/rng.h) */
}

/* --- Key-value store ------------------------------------------------------------------ */
struct HAPPlatformKeyValueStore {
    int unused;
};
static HAPPlatformKeyValueStore kvs;

HAPPlatformKeyValueStoreRef hk_pal_kvs(void) {
    return &kvs;
}

static uint32_t now_ms(void) {
    return (uint32_t)xTaskGetTickCount();
}

HAPError HAPPlatformKeyValueStoreGet(HAPPlatformKeyValueStoreRef    s,
                                     HAPPlatformKeyValueStoreDomain domain,
                                     HAPPlatformKeyValueStoreKey    key,
                                     void                          *bytes,
                                     size_t                         maxBytes,
                                     size_t                        *numBytes,
                                     bool                          *found) {
    HAPPrecondition(s == &kvs && found);
    size_t len = 0;
    if (!local_kvs_get(domain, key, bytes, bytes ? maxBytes : 0u, &len, found)) {
        return kHAPError_Unknown;
    }
    if (numBytes) {
        *numBytes = len < maxBytes ? len : maxBytes;
    }
    return kHAPError_None;
}

HAPError HAPPlatformKeyValueStoreSet(HAPPlatformKeyValueStoreRef    s,
                                     HAPPlatformKeyValueStoreDomain domain,
                                     HAPPlatformKeyValueStoreKey    key,
                                     const void                    *bytes,
                                     size_t                         numBytes) {
    HAPPrecondition(s == &kvs);
    if (!local_kvs_set(domain, key, bytes, numBytes, now_ms())) {
        LOG("homekit: store full or not ready: %u bytes for %02x/%02x refused",
            (unsigned)numBytes,
            (unsigned)domain,
            (unsigned)key);
        return kHAPError_Unknown;
    }
    return kHAPError_None;
}

HAPError HAPPlatformKeyValueStoreRemove(HAPPlatformKeyValueStoreRef    s,
                                        HAPPlatformKeyValueStoreDomain domain,
                                        HAPPlatformKeyValueStoreKey    key) {
    HAPPrecondition(s == &kvs);
    return local_kvs_remove(domain, key, now_ms()) ? kHAPError_None : kHAPError_Unknown;
}

struct each {
    HAPPlatformKeyValueStoreEnumerateCallback cb;
    void                                     *ctx;
    uint8_t                                   domain;
    HAPError                                  err;
};

static bool each_fn(void *c, uint8_t key) {
    struct each *e    = c;
    bool         more = true;
    e->err            = e->cb(e->ctx, &kvs, e->domain, key, &more);
    return e->err == kHAPError_None && more;
}

HAPError HAPPlatformKeyValueStoreEnumerate(HAPPlatformKeyValueStoreRef               s,
                                           HAPPlatformKeyValueStoreDomain            domain,
                                           HAPPlatformKeyValueStoreEnumerateCallback callback,
                                           void                                     *context) {
    HAPPrecondition(s == &kvs && callback);
    struct each e = {.cb = callback, .ctx = context, .domain = domain, .err = kHAPError_None};
    if (!local_kvs_each(domain, each_fn, &e)) {
        return kHAPError_Unknown;
    }
    return e.err;
}

HAPError HAPPlatformKeyValueStorePurgeDomain(HAPPlatformKeyValueStoreRef    s,
                                             HAPPlatformKeyValueStoreDomain domain) {
    HAPPrecondition(s == &kvs);
    return local_kvs_purge(domain, now_ms()) ? kHAPError_None : kHAPError_Unknown;
}

/* --- Accessory setup ---------------------------------------------------------------- */
/* In the manufacturer's domain of the store (0x00-0x3F, HAPPlatformKeyValueStore.h). */
#define DOMAIN_SETUP 0x00u
#define KEY_INFO     0x00u /* HAPSetupInfo: SRP salt and verifier */
#define KEY_CODE     0x01u /* HAPSetupCode, stage H1 only (see hk_pal_setup_boot) */
#define KEY_ID       0x02u /* HAPSetupID */

/* The salt and verifier (400 bytes) stay in the store alone: the ADK asks
 * for them when a controller starts to pair, and keeps its own copy then. */
struct HAPPlatformAccessorySetup {
    HAPSetupCode code;
    HAPSetupID   id;
};
static HAPPlatformAccessorySetup setup;

static bool load(uint8_t key, void *out, size_t n) {
    size_t len   = 0;
    bool   found = false;
    return local_kvs_get(DOMAIN_SETUP, key, out, n, &len, &found) && found && len == n;
}

/* The setup code's salt and verifier, made new. */
static void make_info(HAPSetupInfo *info) {
    static const uint8_t user[] = "Pair-Setup";
    HAPPlatformRandomNumberFill(info->salt, sizeof info->salt);
    HAP_srp_verifier(info->verifier,
                     info->salt,
                     user,
                     sizeof user - 1u,
                     (const uint8_t *)setup.code.stringValue,
                     sizeof setup.code.stringValue - 1u);
}

/* In a function of its own, so its 400 bytes of stack are gone after it. */
__attribute__((noinline)) static bool boot_info(bool make) {
    HAPSetupInfo info;
    if (!make) {
        return load(KEY_INFO, &info, sizeof info);
    }
    make_info(&info);
    return local_kvs_set(DOMAIN_SETUP, KEY_INFO, &info, sizeof info, now_ms());
}

HAPPlatformAccessorySetupRef hk_pal_setup_boot(void) {
    bool have = boot_info(false) && load(KEY_CODE, &setup.code, sizeof setup.code)
                && load(KEY_ID, &setup.id, sizeof setup.id)
                && HAPAccessorySetupIsValidSetupCode(setup.code.stringValue)
                && HAPAccessorySetupIsValidSetupID(setup.id.stringValue);
    if (!have) {
        /* Stage H1: a code of the bridge's own, made from the DRBG as the
         * ADK requires (HAPPlatformAccessorySetup.h), and kept so the owner
         * can read it from the log. Stage H5 replaces it with the label's
         * code and setup ID from the identity record, and keeps only the
         * salt and verifier (docs/homekit.md "Setup code and QR code"). */
        HAPAccessorySetupGenerateRandomSetupCode(&setup.code);
        HAPAccessorySetupGenerateRandomSetupID(&setup.id);
        uint32_t t = now_ms();
        if (!boot_info(true)
            || !local_kvs_set(DOMAIN_SETUP, KEY_CODE, &setup.code, sizeof setup.code, t)
            || !local_kvs_set(DOMAIN_SETUP, KEY_ID, &setup.id, sizeof setup.id, t)) {
            LOG("homekit: setup information could not be stored");
        }
        LOG("homekit: new setup code made");
    }
    return &setup;
}

const HAPSetupCode *hk_pal_setup_code(void) {
    return &setup.code;
}

const HAPSetupID *hk_pal_setup_id(void) {
    return &setup.id;
}

void HAPPlatformAccessorySetupLoadSetupInfo(HAPPlatformAccessorySetupRef s,
                                            HAPSetupInfo                *setupInfo) {
    HAPPrecondition(s == &setup && setupInfo);
    if (!load(KEY_INFO, setupInfo, sizeof *setupInfo)) {
        /* It could not be stored at boot. Any salt goes with the code, so a
         * new pair serves this attempt. */
        make_info(setupInfo);
    }
}

void HAPPlatformAccessorySetupLoadSetupCode(HAPPlatformAccessorySetupRef s,
                                            HAPSetupCode                *setupCode) {
    (void)s;
    (void)setupCode;
    HAPFatalError(); /* only for a programmable NFC tag, which the bridge has not */
}

void HAPPlatformAccessorySetupLoadSetupID(HAPPlatformAccessorySetupRef s,
                                          bool                        *valid,
                                          HAPSetupID                  *setupID) {
    HAPPrecondition(s == &setup && valid && setupID);
    *valid   = true;
    *setupID = setup.id;
}

HAPPlatformAccessorySetupCapabilities
HAPPlatformAccessorySetupGetCapabilities(HAPPlatformAccessorySetupRef s) {
    (void)s;
    return (HAPPlatformAccessorySetupCapabilities){.supportsDisplay         = false,
                                                   .supportsProgrammableNFC = false};
}

void HAPPlatformAccessorySetupUpdateSetupPayload(HAPPlatformAccessorySetupRef s,
                                                 const HAPSetupPayload       *payload,
                                                 const HAPSetupCode          *code) {
    (void)s;
    (void)payload;
    (void)code;
}

/* --- What the bridge does not have ------------------------------------------------ */
/* The ADK reaches these only when HAPPlatform names the module, and the
 * bridge's names none of them: no display, no NFC tag, no software token.
 * They are here because the ADK's code refers to them. */
void HAPPlatformAccessorySetupDisplayUpdateSetupPayload(HAPPlatformAccessorySetupDisplayRef d,
                                                        const HAPSetupPayload              *p,
                                                        const HAPSetupCode                 *c) {
    (void)d;
    (void)p;
    (void)c;
    HAPFatalError();
}

void HAPPlatformAccessorySetupDisplayHandleStartPairing(HAPPlatformAccessorySetupDisplayRef d) {
    (void)d;
    HAPFatalError();
}

void HAPPlatformAccessorySetupDisplayHandleStopPairing(HAPPlatformAccessorySetupDisplayRef d) {
    (void)d;
    HAPFatalError();
}

void HAPPlatformAccessorySetupNFCUpdateSetupPayload(HAPPlatformAccessorySetupNFCRef n,
                                                    const HAPSetupPayload          *p,
                                                    bool                            isPairable) {
    (void)n;
    (void)p;
    (void)isPairable;
    HAPFatalError();
}

HAPError HAPPlatformMFiTokenAuthLoad(HAPPlatformMFiTokenAuthRef   t,
                                     bool                        *valid,
                                     HAPPlatformMFiTokenAuthUUID *uuid,
                                     void                        *bytes,
                                     size_t                       maxBytes,
                                     size_t                      *numBytes) {
    (void)t;
    (void)uuid;
    (void)bytes;
    (void)maxBytes;
    (void)numBytes;
    *valid = false;
    return kHAPError_None;
}

/* The MFi coprocessor's HAPPlatformMFiHWAuth is src/homekit/hk_mfi.c (H5). */

HAPError
HAPPlatformMFiTokenAuthUpdate(HAPPlatformMFiTokenAuthRef t, const void *bytes, size_t numBytes) {
    (void)t;
    (void)bytes;
    (void)numBytes;
    HAPFatalError(); /* only with a software token */
}
