/* The zones' schedules in the external flash (bridge/storage/schedule_store.h). */
#include "storage/schedule_store.h"

#include "storage/flash_pair.h"

_Static_assert(2u * SCHEDULE_STORE_SLOTS == BOARD_SCHEDULES_UNITS, "two units a slot");
_Static_assert(FLASH_PAIR_EXTRA + SCHEDULE_STORE_MAX <= BOARD_FLASH_UNIT, "a record fits one");

static struct flash_pair        pair[SCHEDULE_STORE_SLOTS];
static uint8_t                  zone[SCHEDULE_STORE_SLOTS];
static const struct flash_pairs store = {.area    = BOARD_AREA_SCHEDULES,
                                         .magic   = SCHEDULE_STORE_MAGIC,
                                         .version = SCHEDULE_STORE_VERSION,
                                         .max     = SCHEDULE_STORE_MAX,
                                         .count   = SCHEDULE_STORE_SLOTS,
                                         .pair    = pair};

static bool    ready, flash;
static uint8_t state; /* 0 no job, 1 posted; the buffer is its owner's by it */
static struct {
    unsigned slot;
    bool     write, ok;
    size_t   n;
} job;
static uint8_t payload[SCHEDULE_STORE_MAX];

/* --- Radio task ------------------------------------------------------------------- */
void schedule_store_boot(bool flash_ok) {
    flash = flash_ok;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        size_t n = 0;
        pair[i]  = (struct flash_pair){0};
        if (flash) {
            flash_pair_boot(&store, i);
        }
        zone[i] = flash_pair_read(&store, i, payload, sizeof payload, &n) && n != 0
                      ? payload[0]
                      : SCHEDULE_STORE_NONE;
    }
    state = 0;
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

static bool save(bool *erased) {
    const struct bridge_part all = {payload, job.n};
    if (job.n == 0 && !pair[job.slot].found) {
        return true;
    }
    if (!flash_pair_write(&store, job.slot, &all, 1, erased)) {
        return false;
    }
    zone[job.slot] = job.n != 0 ? payload[0] : SCHEDULE_STORE_NONE;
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
    job.ok = flash
             && (job.write ? save(&erased)
                           : flash_pair_read(&store, job.slot, payload, sizeof payload, &job.n));
    __atomic_store_n(&state, 0u, __ATOMIC_RELEASE);
    return erased;
}

bool schedule_store_erase(void) {
    return flash && flash_pair_erase_all(&store);
}

/* --- Net task --------------------------------------------------------------------- */
bool schedule_store_is_ready(void) {
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE);
}

bool schedule_store_is_busy(void) {
    return schedule_store_is_due();
}

uint8_t schedule_store_zone_get(unsigned slot) {
    return zone[slot];
}

uint8_t *schedule_store_payload_get(void) {
    return payload;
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
