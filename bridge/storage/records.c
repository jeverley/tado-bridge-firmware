/* A local protocol's records in the external flash (bridge/include/bridge_records.h). */
#include "storage/records.h"

#include "storage/flash_pair.h"

#include <string.h>

_Static_assert(2u * BRIDGE_RECORDS_MAX == BOARD_PROTOCOL_UNITS, "two units a record");
_Static_assert(FLASH_PAIR_EXTRA + BRIDGE_RECORD_MAX <= BOARD_FLASH_UNIT, "a record fits one");

static struct flash_pair        pair[BRIDGE_RECORDS_MAX];
static const struct flash_pairs store = {.area    = BOARD_AREA_PROTOCOL,
                                         .magic   = RECORDS_MAGIC,
                                         .version = RECORDS_VERSION,
                                         .max     = BRIDGE_RECORD_MAX,
                                         .count   = BRIDGE_RECORDS_MAX,
                                         .pair    = pair};

enum what { READ, WRITE, REMOVE };
/* The job is its owner's by the state: the framework's task fills it in when it is IDLE and reads
 * the answer when it is DONE; the flash's task has it when it is POSTED. */
enum { IDLE, POSTED, DONE };
static uint8_t state;
static bool    ready, flash;
struct request {
    enum what          what;
    unsigned           id, count;
    void              *out;
    size_t             max;
    struct bridge_part part[BRIDGE_RECORD_PARTS_MAX];
};
static struct {
    struct request asked;
    size_t         n; /* what a read found */
    bool           ok;
} job;

/* --- The flash's task ------------------------------------------------------------- */
unsigned records_boot(bool flash_ok) {
    unsigned n = 0;
    flash      = flash_ok;
    memset(pair, 0, sizeof pair);
    for (unsigned i = 0; i < BRIDGE_RECORDS_MAX && flash; i++) {
        flash_pair_boot(&store, i);
        n += pair[i].found;
    }
    __atomic_store_n(&ready, false, __ATOMIC_RELAXED);
    __atomic_store_n(&state, (uint8_t)IDLE, __ATOMIC_RELAXED);
    return n;
}

void records_open(void) {
    __atomic_store_n(&ready, true, __ATOMIC_RELEASE);
}

bool records_is_due(void) {
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == POSTED;
}

bool records_run(void) {
    bool erased = false;
    if (!records_is_due()) {
        return false;
    }
    const struct request *r = &job.asked;
    job.n                   = 0;
    if (!flash) {
        job.ok = false;
    } else if (r->what == WRITE) {
        job.ok = flash_pair_write(&store, r->id, r->part, r->count, &erased);
    } else if (r->what == REMOVE) {
        job.ok = flash_pair_erase(&store, r->id, &erased);
    } else {
        job.ok = !pair[r->id].found || flash_pair_read(&store, r->id, r->out, r->max, &job.n);
    }
    __atomic_store_n(&state, (uint8_t)DONE, __ATOMIC_RELEASE);
    return erased;
}

bool records_erase(void) {
    return flash && flash_pair_erase_all(&store);
}

/* --- The framework's task --------------------------------------------------------- */
static bool same(const struct request *a, const struct request *b) {
    bool is = a->what == b->what && a->id == b->id && a->count == b->count && a->out == b->out
              && a->max == b->max;
    for (unsigned i = 0; i < BRIDGE_RECORD_PARTS_MAX; i++) {
        is = is && a->part[i].p == b->part[i].p && a->part[i].n == b->part[i].n;
    }
    return is;
}

/* The answer to this very request, or it is posted once the job is free. */
static enum bridge_io ask(const struct request *r) {
    if (r->id >= BRIDGE_RECORDS_MAX) {
        return BRIDGE_IO_FAILED;
    }
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) {
        return BRIDGE_IO_BUSY;
    }
    const uint8_t s = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (s == POSTED) {
        return BRIDGE_IO_BUSY;
    }
    if (s == DONE && same(r, &job.asked)) {
        __atomic_store_n(&state, (uint8_t)IDLE, __ATOMIC_RELAXED);
        return job.ok ? BRIDGE_IO_DONE : BRIDGE_IO_FAILED;
    }
    job.asked = *r;
    __atomic_store_n(&state, (uint8_t)POSTED, __ATOMIC_RELEASE);
    return BRIDGE_IO_BUSY;
}

enum bridge_io bridge_record_read(unsigned id, void *out, size_t max, size_t *n) {
    const struct request r  = {.what = READ, .id = id, .out = out, .max = max};
    const enum bridge_io io = ask(&r);
    *n                      = io == BRIDGE_IO_DONE ? job.n : 0u;
    return io;
}

enum bridge_io bridge_record_write(unsigned id, const struct bridge_part *parts, unsigned count) {
    struct request r = {.what = WRITE, .id = id, .count = count};
    size_t         n = 0;
    if (count > BRIDGE_RECORD_PARTS_MAX) {
        return BRIDGE_IO_FAILED;
    }
    for (unsigned i = 0; i < count; i++) {
        if (parts[i].n > BRIDGE_RECORD_MAX - n) {
            return BRIDGE_IO_FAILED;
        }
        n += parts[i].n;
        r.part[i] = parts[i];
    }
    return n != 0 ? ask(&r) : BRIDGE_IO_FAILED;
}

enum bridge_io bridge_record_remove(unsigned id) {
    const struct request r = {.what = REMOVE, .id = id};
    return ask(&r);
}
