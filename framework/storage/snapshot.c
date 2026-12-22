/* The snapshot of the model (framework/storage/snapshot.h). */
#include "storage/snapshot.h"

#include "messaging/exchange.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "storage/kvs.h"

#include "framework_crc32.h"

#include <string.h>

/* The longest value kept. */
#define KEEP_MAX SYSTEM_SAVE_LEN
_Static_assert(KEEP_MAX >= SNAPSHOT_LAYOUT_LEN && KEEP_MAX >= EXCHANGE_SAVE_LEN, "every value");
_Static_assert(KEEP_MAX <= KVS_VALUE_MAX, "the store takes it");

static uint32_t look_due, looked; /* looked: the CRC of the last look */
static bool     look_timed, unsure;
static unsigned writes_left;
static uint32_t refill_at;

/* Whether the store holds another value; writes it if asked to. */
static bool keep(uint8_t key, const uint8_t *b, size_t n, bool write, uint32_t now_ms) {
    uint8_t old[KEEP_MAX];
    size_t  len   = 0;
    bool    found = false;
    (void)local_kvs_get(LOCAL_KVS_DOMAIN_FRAMEWORK, key, old, sizeof old, &len, &found);
    if (found && len == n && memcmp(old, b, n) == 0) {
        return false;
    }
    if (write) {
        (void)local_kvs_set(LOCAL_KVS_DOMAIN_FRAMEWORK, key, b, n, now_ms);
    }
    return true;
}

/* Everything kept: whether any of it differs from the store, and in *crc
 * what it is now. */
static bool all(bool write, uint32_t now_ms, uint32_t *crc) {
    uint8_t  b[KEEP_MAX];
    uint32_t c[3];
    exchange_save(b);
    c[0]         = framework_crc32(b, EXCHANGE_SAVE_LEN);
    bool differs = keep(SNAPSHOT_KEY_ZONES, b, EXCHANGE_SAVE_LEN, write, now_ms);
    zone_layout_save(b);
    device_slot_generations_get(b + ZONE_LAYOUT_LEN);
    c[1]    = framework_crc32(b, SNAPSHOT_LAYOUT_LEN);
    differs = keep(SNAPSHOT_KEY_LAYOUT, b, SNAPSHOT_LAYOUT_LEN, write, now_ms) || differs;
    system_save(b);
    c[2]    = framework_crc32(b, SYSTEM_SAVE_LEN);
    differs = keep(SNAPSHOT_KEY_SYSTEM, b, SYSTEM_SAVE_LEN, write, now_ms) || differs;
    *crc    = framework_crc32((const uint8_t *)c, sizeof c);
    return differs;
}

unsigned snapshot_load(void) {
    unsigned loaded = 0;
    uint8_t  b[KEEP_MAX];
    size_t   len   = 0;
    bool     found = false;
    /* Nothing known yet is not all zeros: slot 0 is a device, and no demand
     * is not a demand of 0. */
    zone_reset();
    device_reset();
    exchange_reset();
    system_reset();
    if (local_kvs_get(LOCAL_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_LAYOUT, b, sizeof b, &len, &found)
        && found && len == SNAPSHOT_LAYOUT_LEN && zone_layout_load(b, ZONE_LAYOUT_LEN)) {
        device_slot_generations_set(b + ZONE_LAYOUT_LEN);
        loaded |= SNAPSHOT_LOADED_LAYOUT;
        if (local_kvs_get(
                LOCAL_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_SYSTEM, b, sizeof b, &len, &found)
            && found && system_load(b, len)) {
            loaded |= SNAPSHOT_LOADED_SYSTEM;
        }
    }
    if (local_kvs_get(LOCAL_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_ZONES, b, sizeof b, &len, &found)
        && found && exchange_load(b, len)) {
        loaded |= SNAPSHOT_LOADED_ZONES;
    }
    look_timed = unsure = false;
    writes_left         = SNAPSHOT_WRITES;
    return loaded;
}

void snapshot_save(uint32_t now_ms) {
    uint32_t crc;
    (void)all(true, now_ms, &crc);
}

bool snapshot_is_saved(void) {
    uint32_t crc;
    return !all(false, 0, &crc);
}

void snapshot_poll(uint32_t now_ms) {
    if (!look_timed) {
        look_timed = true;
        look_due   = now_ms + SNAPSHOT_LOOK_MS;
        refill_at  = now_ms + SNAPSHOT_REFILL_MS;
    }
    if ((int32_t)(now_ms - refill_at) >= 0) {
        refill_at = now_ms + SNAPSHOT_REFILL_MS;
        writes_left += writes_left < SNAPSHOT_WRITES ? 1u : 0u;
    }
    if ((int32_t)(now_ms - look_due) < 0) {
        return;
    }
    look_due = now_ms + SNAPSHOT_LOOK_MS;
    uint32_t crc;
    if (!all(false, now_ms, &crc)) {
        unsure = false;
        return;
    }
    if (!unsure || crc != looked) { /* new, or still changing */
        unsure = true;
        looked = crc;
        return;
    }
    if (writes_left != 0) {
        writes_left--;
        unsure = false;
        snapshot_save(now_ms);
    }
}
