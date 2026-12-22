/* What the local framework keeps over a restart (src/local/model/local_keep.h). */
#include "local_keep.h"

#include "devices.h"
#include "local_kvs.h"
#include "local_learn.h"
#include "zone_feed.h"

#include "local/framework_crc32.h"

#include <string.h>

/* The longest value kept. */
#define KEEP_MAX LOCAL_LEARN_SAVE_LEN
_Static_assert(KEEP_MAX >= LOCAL_KEEP_LAYOUT_LEN && KEEP_MAX >= ZONE_FEED_SAVE_LEN, "every value");
_Static_assert(KEEP_MAX <= LOCAL_KVS_VALUE_MAX, "the store takes it");

static uint32_t look_due, looked; /* looked: the CRC of the last look */
static bool     look_timed, unsure;
static unsigned writes_left;
static uint32_t refill_at;

/* Whether the store holds another value; writes it if asked to. */
static bool keep(uint8_t key, const uint8_t *b, size_t n, bool write, uint32_t now_ms) {
    uint8_t old[KEEP_MAX];
    size_t  len   = 0;
    bool    found = false;
    (void)local_kvs_get(LOCAL_KEEP_DOMAIN, key, old, sizeof old, &len, &found);
    if (found && len == n && memcmp(old, b, n) == 0) {
        return false;
    }
    if (write) {
        (void)local_kvs_set(LOCAL_KEEP_DOMAIN, key, b, n, now_ms);
    }
    return true;
}

/* Everything kept: whether any of it differs from the store, and in *crc
 * what it is now. */
static bool all(bool write, uint32_t now_ms, uint32_t *crc) {
    uint8_t  b[KEEP_MAX];
    uint32_t c[3];
    zone_feed_save(b);
    c[0]         = framework_crc32(b, ZONE_FEED_SAVE_LEN);
    bool differs = keep(LOCAL_KEEP_KEY_ZONES, b, ZONE_FEED_SAVE_LEN, write, now_ms);
    zone_view_layout_save(b);
    device_gens_get(b + ZONE_VIEW_LAYOUT_LEN);
    c[1]    = framework_crc32(b, LOCAL_KEEP_LAYOUT_LEN);
    differs = keep(LOCAL_KEEP_KEY_LAYOUT, b, LOCAL_KEEP_LAYOUT_LEN, write, now_ms) || differs;
    local_learn_save(b);
    c[2]    = framework_crc32(b, LOCAL_LEARN_SAVE_LEN);
    differs = keep(LOCAL_KEEP_KEY_LEARN, b, LOCAL_LEARN_SAVE_LEN, write, now_ms) || differs;
    *crc    = framework_crc32((const uint8_t *)c, sizeof c);
    return differs;
}

unsigned local_keep_boot(void) {
    unsigned loaded = 0;
    uint8_t  b[KEEP_MAX];
    size_t   len   = 0;
    bool     found = false;
    /* Nothing known yet is not all zeros: slot 0 is a device, and no demand
     * is not a demand of 0. */
    zone_model_reset();
    zone_feed_reset();
    local_learn_reset();
    if (local_kvs_get(LOCAL_KEEP_DOMAIN, LOCAL_KEEP_KEY_LAYOUT, b, sizeof b, &len, &found) && found
        && len == LOCAL_KEEP_LAYOUT_LEN && zone_view_layout_load(b, ZONE_VIEW_LAYOUT_LEN)) {
        device_gens_set(b + ZONE_VIEW_LAYOUT_LEN);
        loaded |= LOCAL_KEEP_LOADED_LAYOUT;
        if (local_kvs_get(LOCAL_KEEP_DOMAIN, LOCAL_KEEP_KEY_LEARN, b, sizeof b, &len, &found)
            && found && local_learn_load(b, len)) {
            loaded |= LOCAL_KEEP_LOADED_LEARN;
        }
    }
    if (local_kvs_get(LOCAL_KEEP_DOMAIN, LOCAL_KEEP_KEY_ZONES, b, sizeof b, &len, &found) && found
        && zone_feed_load(b, len)) {
        loaded |= LOCAL_KEEP_LOADED_ZONES;
    }
    look_timed = unsure = false;
    writes_left         = LOCAL_KEEP_WRITES;
    return loaded;
}

void local_keep_now(uint32_t now_ms) {
    uint32_t crc;
    (void)all(true, now_ms, &crc);
}

bool local_keep_saved(void) {
    uint32_t crc;
    return !all(false, 0, &crc);
}

void local_keep_poll(uint32_t now_ms) {
    if (!look_timed) {
        look_timed = true;
        look_due   = now_ms + LOCAL_KEEP_LOOK_MS;
        refill_at  = now_ms + LOCAL_KEEP_REFILL_MS;
    }
    if ((int32_t)(now_ms - refill_at) >= 0) {
        refill_at = now_ms + LOCAL_KEEP_REFILL_MS;
        writes_left += writes_left < LOCAL_KEEP_WRITES ? 1u : 0u;
    }
    if ((int32_t)(now_ms - look_due) < 0) {
        return;
    }
    look_due = now_ms + LOCAL_KEEP_LOOK_MS;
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
        local_keep_now(now_ms);
    }
}
