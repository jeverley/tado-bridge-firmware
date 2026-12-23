/* The zones' schedules in the external flash (bridge/storage/schedule_store.h). */
#include "storage/schedule_store.h"

#include "board_interface.h"

#include "bridge_crc32.h"

#include <string.h>

_Static_assert(2u * SCHEDULE_STORE_SLOTS == BOARD_SCHEDULES_UNITS, "two units a slot");
_Static_assert(SCHEDULE_STORE_HDR + SCHEDULE_STORE_MAX + 4u <= BOARD_FLASH_UNIT,
               "a record fits one");

static struct slot {
    uint8_t  zone;
    bool     found;  /* a valid record */
    uint8_t  newest; /* which of its two sectors holds it */
    uint32_t seq;
} slots[SCHEDULE_STORE_SLOTS];

static bool    ready, flash;
static uint8_t state; /* 0 no job, 1 posted; the buffer is its owner's by it */
static struct {
    unsigned slot;
    bool     write, ok;
    size_t   n;
} job;
/* The whole record, as it is in the flash. */
static uint8_t rec[SCHEDULE_STORE_HDR + SCHEDULE_STORE_MAX + 4u];

static void put(uint8_t *p, uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        p[i] = (uint8_t)(v >> (8u * i));
    }
}

static uint32_t get(const uint8_t *p, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        v |= (uint32_t)p[i] << (8u * i);
    }
    return v;
}

/* --- Radio task ------------------------------------------------------------------- */
/* A sector's record into rec, if it is whole; its payload's length in *n. */
static bool load(unsigned sector, size_t *n) {
    if (!board_flash_read(BOARD_AREA_SCHEDULES, sector * BOARD_FLASH_UNIT, rec, SCHEDULE_STORE_HDR)
        || get(rec, 4) != SCHEDULE_STORE_MAGIC || get(rec + 4, 2) != SCHEDULE_STORE_VERSION
        || get(rec + 6, 2) > SCHEDULE_STORE_MAX) {
        return false;
    }
    *n = get(rec + 6, 2);
    return board_flash_read(BOARD_AREA_SCHEDULES,
                            sector * BOARD_FLASH_UNIT + SCHEDULE_STORE_HDR,
                            rec + SCHEDULE_STORE_HDR,
                            *n + 4u)
           && get(rec + SCHEDULE_STORE_HDR + *n, 4) == bridge_crc32(rec, SCHEDULE_STORE_HDR + *n);
}

void schedule_store_boot(bool flash_ok) {
    flash = flash_ok;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        struct slot *s = &slots[i];
        *s             = (struct slot){.zone = SCHEDULE_STORE_NONE};
        for (unsigned k = 0; k < 2u && flash; k++) {
            size_t n;
            if (load(2u * i + k, &n) && (!s->found || get(rec + 8, 4) > s->seq)) {
                s->found  = true;
                s->newest = (uint8_t)k;
                s->seq    = get(rec + 8, 4);
                s->zone   = n != 0 ? rec[SCHEDULE_STORE_HDR] : SCHEDULE_STORE_NONE;
            }
        }
    }
    state = 0;
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

/* The sector holds rec, len bytes of it. */
static bool same(unsigned sector, size_t len) {
    uint8_t b[BOARD_FLASH_XFER];
    for (size_t at = 0; at < len; at += sizeof b) {
        const size_t k = len - at < sizeof b ? len - at : sizeof b;
        if (!board_flash_read(BOARD_AREA_SCHEDULES, sector * BOARD_FLASH_UNIT + (uint32_t)at, b, k)
            || memcmp(b, rec + at, k) != 0) {
            return false;
        }
    }
    return true;
}

static void seal(uint32_t seq) {
    put(rec, SCHEDULE_STORE_MAGIC, 4);
    put(rec + 4, SCHEDULE_STORE_VERSION, 2);
    put(rec + 6, (uint32_t)job.n, 2);
    put(rec + 8, seq, 4);
    put(rec + SCHEDULE_STORE_HDR + job.n, bridge_crc32(rec, SCHEDULE_STORE_HDR + job.n), 4);
}

static bool save(bool *erased) {
    struct slot   *s      = &slots[job.slot];
    const unsigned sector = 2u * job.slot + (s->found ? 1u - s->newest : 0u);
    const size_t   len    = SCHEDULE_STORE_HDR + job.n + 4u;
    if (s->found) {
        seal(s->seq);
        if (same(2u * job.slot + s->newest, len)) {
            return true;
        }
    } else if (job.n == 0) {
        return true;
    }
    seal(s->found ? s->seq + 1u : 1u);
    board_flash_open(BOARD_AREA_SCHEDULES);
    *erased = true;
    bool ok = board_flash_erase(BOARD_AREA_SCHEDULES, sector);
    for (size_t at = 0; at < len && ok; at += BOARD_FLASH_XFER) {
        const size_t k = len - at < BOARD_FLASH_XFER ? len - at : BOARD_FLASH_XFER;
        ok             = board_flash_program(
            BOARD_AREA_SCHEDULES, sector * BOARD_FLASH_UNIT + (uint32_t)at, rec + at, k);
    }
    board_flash_close(BOARD_AREA_SCHEDULES);
    if (!ok || !same(sector, len)) {
        return false;
    }
    s->newest = s->found ? (uint8_t)(1u - s->newest) : 0u;
    s->found  = true;
    s->seq    = get(rec + 8, 4);
    s->zone   = job.n != 0 ? rec[SCHEDULE_STORE_HDR] : SCHEDULE_STORE_NONE;
    return true;
}

bool schedule_store_is_due(void) {
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) != 0;
}

bool schedule_store_run(void) {
    bool erased = false;
    if (!schedule_store_is_due()) {
        return false;
    }
    const struct slot *s = &slots[job.slot];
    job.ok =
        flash && (job.write ? save(&erased) : s->found && load(2u * job.slot + s->newest, &job.n));
    __atomic_store_n(&state, 0u, __ATOMIC_RELEASE);
    return erased;
}

static bool blank(unsigned sector) {
    uint8_t b[BOARD_FLASH_XFER];
    for (uint32_t at = 0; at < BOARD_FLASH_UNIT; at += sizeof b) {
        if (!board_flash_read(BOARD_AREA_SCHEDULES, sector * BOARD_FLASH_UNIT + at, b, sizeof b)) {
            return false;
        }
        for (size_t i = 0; i < sizeof b; i++) {
            if (b[i] != 0xFFu) {
                return false;
            }
        }
    }
    return true;
}

bool schedule_store_erase(void) {
    bool ok = flash;
    board_flash_open(BOARD_AREA_SCHEDULES);
    for (unsigned i = 0; i < 2u * SCHEDULE_STORE_SLOTS && flash; i++) {
        const unsigned sector = (i & ~1u) + ((i & 1u) ^ (slots[i / 2u].newest ^ 1u));
        if (!blank(sector)) {
            ok = board_flash_erase(BOARD_AREA_SCHEDULES, sector) && blank(sector) && ok;
        }
    }
    board_flash_close(BOARD_AREA_SCHEDULES);
    return ok;
}

/* --- Net task --------------------------------------------------------------------- */
bool schedule_store_is_ready(void) {
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE);
}

bool schedule_store_is_busy(void) {
    return schedule_store_is_due();
}

uint8_t schedule_store_zone_get(unsigned slot) {
    return slots[slot].zone;
}

uint8_t *schedule_store_payload_get(void) {
    return rec + SCHEDULE_STORE_HDR;
}

static void post(unsigned slot, bool write, size_t n) {
    job.slot  = slot;
    job.write = write;
    job.n     = n;
    __atomic_store_n(&state, 1u, __ATOMIC_RELEASE);
}

void schedule_store_read(unsigned slot) {
    post(slot, false, 0);
}

void schedule_store_write(unsigned slot, size_t n) {
    post(slot, true, n);
}

bool schedule_store_is_ok(size_t *n) {
    *n = job.ok ? job.n : 0u;
    return job.ok;
}
