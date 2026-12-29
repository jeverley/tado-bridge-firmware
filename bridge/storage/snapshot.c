/* The snapshot of the model (bridge/storage/snapshot.h). */
#include "storage/snapshot.h"

#include "board_interface.h"
#include "messaging/exchange.h"
#include "model/system.h"
#include "storage/kvs.h"

#include "bridge_crc32.h"

#include <string.h>

/* What is learned, each value with a header of 4, fits in the smallest store. */
_Static_assert(3u * 4u + EXCHANGE_SAVE_LEN + SNAPSHOT_LAYOUT_LEN + SYSTEM_SAVE_LEN <= KVS_ARENA,
               "storage/kvs.h");

/* The longest value kept. */
#define KEEP_MAX (SNAPSHOT_LAYOUT_LEN > SYSTEM_SAVE_LEN ? SNAPSHOT_LAYOUT_LEN : SYSTEM_SAVE_LEN)
_Static_assert(KEEP_MAX >= SYSTEM_SAVE_LEN && KEEP_MAX >= EXCHANGE_SAVE_LEN, "every value");
_Static_assert(KEEP_MAX <= KVS_VALUE_MAX, "the store takes it");

static uint32_t look_due, looked; /* looked: the CRC of the last look */
static bool     look_timed, unsure;
static bool     unchecked; /* loaded, not yet compared with the device list */
static unsigned writes_left;
static uint32_t refill_at;

/* The id of slot i's device in the layout's value. */
#define ID_AT(i) (ZONE_LAYOUT_LEN + (size_t)DEVICE_SLOT_ID_LEN * (i))

/* Whether the store holds another value; writes it if asked to. */
static bool keep(uint8_t key, const uint8_t *b, size_t n, bool write, uint32_t now_ms) {
    if (kvs_is_same(BRIDGE_KVS_DOMAIN_FRAMEWORK, key, n, 0, b, n)) {
        return false;
    }
    if (write) {
        (void)bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, key, b, n, now_ms);
    }
    return true;
}

/* Everything kept: whether any of it differs from the store, and in *crc
 * what it is now. */
static bool all(bool write, uint32_t now_ms, uint32_t *crc) {
    uint8_t  b[KEEP_MAX];
    uint32_t c[3];
    exchange_save(b);
    c[0]         = bridge_crc32(b, EXCHANGE_SAVE_LEN);
    bool differs = keep(SNAPSHOT_KEY_ZONES, b, EXCHANGE_SAVE_LEN, write, now_ms);
    zone_layout_save(b);
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        device_slot_id_get(i, b + ID_AT(i));
    }
    c[1]           = bridge_crc32(b, SNAPSHOT_LAYOUT_LEN);
    differs        = keep(SNAPSHOT_KEY_LAYOUT, b, SNAPSHOT_LAYOUT_LEN, write, now_ms) || differs;
    const size_t n = system_save(b);
    c[2]           = bridge_crc32(b, n);
    differs        = keep(SNAPSHOT_KEY_SYSTEM, b, n, write, now_ms) || differs;
    *crc           = bridge_crc32((const uint8_t *)c, sizeof c);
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
    if (bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_LAYOUT, b, sizeof b, &len, &found)
        && found && len == SNAPSHOT_LAYOUT_LEN && zone_layout_load(b, ZONE_LAYOUT_LEN)) {
        loaded |= SNAPSHOT_LOADED_LAYOUT;
        if (bridge_kvs_get(
                BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_SYSTEM, b, sizeof b, &len, &found)
            && found && system_load(b, len)) {
            loaded |= SNAPSHOT_LOADED_SYSTEM;
        }
    }
    if (bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_ZONES, b, sizeof b, &len, &found)
        && found && exchange_load(b, len)) {
        loaded |= SNAPSHOT_LOADED_ZONES;
    }
    unchecked  = true;
    look_timed = unsure = false;
    writes_left         = SNAPSHOT_WRITES;
    return loaded;
}

bool snapshot_is_checked(void) {
    return !unchecked;
}

uint64_t snapshot_devices_check(void) {
    if (!unchecked || !board_devices_is_ready() || !board_network_is_active()) {
        return 0;
    }
    unchecked      = false;
    uint64_t other = 0;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        static const uint8_t none[DEVICE_SLOT_ID_LEN];
        uint8_t              id[DEVICE_SLOT_ID_LEN];
        device_slot_watch(i); /* before the id is read, so no change is missed */
        device_slot_id_get(i, id);
        if (memcmp(id, none, sizeof id) == 0
            || !kvs_is_same(BRIDGE_KVS_DOMAIN_FRAMEWORK,
                            SNAPSHOT_KEY_LAYOUT,
                            SNAPSHOT_LAYOUT_LEN,
                            ID_AT(i),
                            id,
                            sizeof id)) {
            other |= (uint64_t)1 << i;
        }
    }
    return other;
}

void snapshot_save(uint32_t now_ms) {
    uint32_t crc;
    if (!unchecked) {
        (void)all(true, now_ms, &crc);
    }
}

bool snapshot_is_saved(void) {
    uint32_t crc;
    return unchecked || !all(false, 0, &crc);
}

void snapshot_poll(uint32_t now_ms) {
    if (unchecked) {
        return;
    }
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
