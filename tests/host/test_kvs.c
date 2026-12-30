/* Host tests for the framework's key-value store (bridge/storage/kvs.h) against a
 * NOR flash model with power cuts and failing programs. Checked: the store
 * operations the ADK relies on; nothing is written while nothing changed or
 * before the settle time; after a cut at any step of a write a boot loads
 * the old contents or the new ones, never anything else; a change made
 * during a write leaves that slot invalid and is written next time; nothing
 * outside a store's own two sectors is ever erased or programmed, and only
 * while its area is selected; a protocol's keys are never in the framework's
 * sectors, nor the other way round; no byte is programmed twice without an erase. The module is included whole, so a "reboot" can clear its
 * state. */
#include "storage/kvs.c"

#include "flash_layout.h"
#include "mx25r.h"
#include "store.h"

#include "test.h"

#include <stdlib.h>

/* Most tests use the protocol's store. */
#define P         (&stores[KVS_PROTOCOL])
#define SLOT_A    FLASH_PROTOCOL_BEGIN
#define SLOT_B    (SLOT_A + FLASH_SECTOR)

/* --- Flash model -------------------------------------------------------------- */
static uint8_t mem[FLASH_SIZE];
static bool    programmed[FLASH_SIZE];

static struct {
    enum mx25r_area area;
    enum mx25r_area fails; /* no sector of this one erases; the default: none */
    long            cut_in; /* program/erase steps until the cut; 0: none */
    bool            dead;
    bool            prog_fail;
    unsigned        programs, erases, locks;
    /* The net task's turn during a program cycle: the next program first
     * runs this. */
    void (*during_program)(void);
    /* The same, once the record is complete and is read back. */
    void (*late)(void);
    unsigned late_from; /* programs until then */
    /* A passing read error: the read of this slot's header (its first
     * bytes) on the given visit fails, once. 0: none. */
    uint32_t fail_base;
    unsigned fail_visit, visits;
} fm;

enum mx25r_area mx25r_area(enum mx25r_area a) {
    const enum mx25r_area was = fm.area;
    CHECK(was == MX25R_AREA_RECORDS ? a == MX25R_AREA_LOCAL || a == MX25R_AREA_PROTOCOL
                                    : a == MX25R_AREA_RECORDS);
    fm.area = a;
    return was;
}

void board_lock(void) {
    CHECK_EQ(fm.locks, 0); /* never nested */
    fm.locks++;
}

void board_unlock(void) {
    CHECK_EQ(fm.locks, 1);
    fm.locks--;
}

static bool in_store(uint32_t addr, size_t n) {
    return fm.area == MX25R_AREA_LOCAL ? addr >= FLASH_LOCAL_BEGIN && n <= FLASH_LOCAL_END - addr
                                       : fm.area == MX25R_AREA_PROTOCOL && addr >= SLOT_A
                                             && n <= SLOT_B + FLASH_SECTOR - addr;
}

static bool cut_now(void) {
    if (fm.cut_in > 0 && --fm.cut_in == 0) {
        fm.dead = true;
    }
    return fm.dead;
}

bool store_port_read(uint32_t addr, uint8_t *dst, size_t n) {
    CHECK(addr < FLASH_SIZE && n <= FLASH_SIZE - addr);
    if (fm.dead) {
        return false;
    }
    if (fm.fail_visit && addr == fm.fail_base && ++fm.visits == fm.fail_visit) {
        fm.fail_visit = 0;
        return false;
    }
    if (fm.late && fm.programs != fm.late_from) {
        void (*f)(void) = fm.late;
        fm.late         = NULL;
        f();
    }
    memcpy(dst, mem + addr, n);
    return true;
}

bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    CHECK(in_store(addr, n));
    CHECK(n >= 1 && n <= STORE_XFER_MAX && addr % FLASH_PAGE + n <= FLASH_PAGE);
    if (fm.during_program) {
        void (*f)(void)   = fm.during_program;
        fm.during_program = NULL;
        f();
    }
    if (cut_now()) {
        /* Cut mid-program: half the bytes made it. */
        for (size_t i = 0; i < n / 2; i++) {
            mem[addr + i] &= src[i];
        }
        return false;
    }
    if (fm.prog_fail) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        CHECK(!programmed[addr + i]);
        programmed[addr + i] = true;
        mem[addr + i] &= src[i];
    }
    fm.programs++;
    return true;
}

bool store_port_erase(uint32_t addr) {
    CHECK(in_store(addr, FLASH_SECTOR) && addr % FLASH_SECTOR == 0);
    if (fm.fails != MX25R_AREA_RECORDS && fm.area == fm.fails) {
        return false;
    }
    if (cut_now()) {
        memset(mem + addr, 0x00, FLASH_SECTOR / 2); /* cut mid-erase: garbage */
        return false;
    }
    memset(mem + addr, 0xFF, FLASH_SECTOR);
    memset(programmed + addr, 0, FLASH_SECTOR);
    fm.erases++;
    return true;
}

/* A reboot: the module's RAM is gone, the flash stays. */
static void reboot(bool flash, struct kvs_boot_info *info) {
    for (unsigned i = 0; i < KVS_STORES; i++) {
        struct store *k = &stores[i];
        memset(k->arena, 0, k->size);
        k->used = 0;
        k->have_newest = false;
        k->gen = k->written_gen = k->changed_at = 0;
        k->newest = 0;
        k->newest_seq = 0;
    }
    ready = flash_ok = false;
    fm.dead                        = false;
    fm.cut_in                      = 0;
    fm.prog_fail                   = false;
    struct kvs_boot_info i[KVS_STORES];
    kvs_boot(flash, i);
    if (info) {
        *info = i[KVS_PROTOCOL];
    }
}

static void blank_flash(void) {
    memset(mem, 0xFF, sizeof mem);
    memset(programmed, 0, sizeof programmed);
}

/* --- Helpers ---------------------------------------------------------------- */
static bool has(uint8_t d, uint8_t k, const void *want, size_t n) {
    uint8_t buf[KVS_VALUE_MAX];
    size_t  len   = 0;
    bool    found = false;
    CHECK(bridge_kvs_get(d, k, buf, sizeof buf, &len, &found));
    return found && len == n && memcmp(buf, want, n) == 0;
}

static bool absent(uint8_t d, uint8_t k) {
    bool found = true;
    CHECK(bridge_kvs_get(d, k, NULL, 0, NULL, &found));
    return !found;
}

static uint32_t now = 1000;

static void settle_and_write(void) {
    now += KVS_SETTLE_MS;
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    uint32_t seq;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(!kvs_is_due(KVS_PROTOCOL, now));
}

struct each_ctx {
    unsigned n;
    uint8_t  keys[16];
    bool     remove;
};

static bool each_fn(void *c, uint8_t key) {
    struct each_ctx *e = c;
    e->keys[e->n++]    = key;
    if (e->remove) {
        CHECK(bridge_kvs_remove(0xA0, key, now));
    }
    return true;
}

/* --- Tests ---------------------------------------------------------------------- */
static void test_ops(void) {
    blank_flash();
    struct kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.flash && !info.found);
    CHECK(bridge_kvs_is_ready());
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + 100000)); /* nothing changed */

    uint8_t ltsk[32], pair[70], big[KVS_VALUE_MAX + 1];
    for (unsigned i = 0; i < sizeof ltsk; i++) {
        ltsk[i] = (uint8_t)(i * 7u + 1u);
    }
    memset(pair, 0x5A, sizeof pair);
    CHECK(absent(0x90, 0x21));
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk, sizeof ltsk, now));
    CHECK(has(0x90, 0x21, ltsk, sizeof ltsk));
    CHECK(!bridge_kvs_set(0x90, 0x01, big, sizeof big, now)); /* too long */

    /* Same value again: no change, nothing to write. */
    settle_and_write();
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk, sizeof ltsk, now));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + KVS_SETTLE_MS));

    /* Part of a value, compared in place. */
    CHECK(kvs_is_same(0x90, 0x21, sizeof ltsk, 0, ltsk, sizeof ltsk));
    CHECK(kvs_is_same(0x90, 0x21, sizeof ltsk, 27, ltsk + 27, 5));
    CHECK(!kvs_is_same(0x90, 0x21, sizeof ltsk, 26, ltsk + 27, 5));
    CHECK(!kvs_is_same(0x90, 0x21, sizeof ltsk, 28, ltsk + 27, 5));
    CHECK(!kvs_is_same(0x90, 0x21, 31, 0, ltsk, 5));
    CHECK(!kvs_is_same(0x90, 0x22, sizeof ltsk, 0, ltsk, 5));

    /* Replace with a different length, then with the same length. */
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk, 16, now));
    CHECK(has(0x90, 0x21, ltsk, 16));
    ltsk[0] ^= 0xFF;
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk, 16, now));
    CHECK(has(0x90, 0x21, ltsk, 16));

    /* The settle time: not due until KVS_SETTLE_MS after the last change. */
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + KVS_SETTLE_MS - 1));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now - 1)); /* a time read before the change */
    CHECK(kvs_is_due(KVS_PROTOCOL, now + KVS_SETTLE_MS));

    /* Pairings: each, remove during each, purge. */
    for (uint8_t k = 0; k < 4; k++) {
        pair[0] = k;
        CHECK(bridge_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    CHECK(bridge_kvs_set(0x92, 0, pair, 3, now));
    struct each_ctx e = {0};
    CHECK(bridge_kvs_visit(0xA0, each_fn, &e));
    CHECK_EQ(e.n, 4);
    CHECK(e.keys[0] == 0 && e.keys[3] == 3);
    struct each_ctx r = {.remove = true};
    CHECK(bridge_kvs_visit(0xA0, each_fn, &r));
    CHECK_EQ(r.n, 4);
    for (uint8_t k = 0; k < 4; k++) {
        CHECK(absent(0xA0, k));
    }
    CHECK(has(0x92, 0, pair, 3));
    for (uint8_t k = 0; k < 3; k++) {
        CHECK(bridge_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    CHECK(bridge_kvs_purge(0xA0, now));
    CHECK(absent(0xA0, 0) && absent(0xA0, 2));
    CHECK(has(0x90, 0x21, ltsk, 16) && has(0x92, 0, pair, 3));

    /* The arena fills: 16 pairings and the setup information fit, then a
     * value that does not is refused and changes nothing. */
    uint8_t setup[420];
    memset(setup, 0x11, sizeof setup);
    CHECK(bridge_kvs_set(0x00, 0x00, setup, 400, now));
    for (uint8_t k = 0; k < 16; k++) {
        CHECK(bridge_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    size_t before = kvs_used_get(KVS_PROTOCOL);
    CHECK(before <= KVS_PROTOCOL_ARENA);
    for (unsigned k = 0; k < 256u && bridge_kvs_set(0x40, (uint8_t)k, pair, sizeof pair, now); k++) {
    }
    size_t full = kvs_used_get(KVS_PROTOCOL);
    CHECK(full + ENTRY_HDR + sizeof pair > KVS_PROTOCOL_ARENA);
    CHECK(!bridge_kvs_set(0x41, 0, pair, sizeof pair, now));
    CHECK_EQ(kvs_used_get(KVS_PROTOCOL), full);

    /* Written, then a reboot loads exactly it. */
    settle_and_write();
    uint8_t snapshot[KVS_PROTOCOL_ARENA];
    memcpy(snapshot, P->arena, sizeof snapshot);
    uint16_t snap_used = P->used;
    reboot(true, &info);
    CHECK(info.found && info.used == snap_used);
    CHECK(memcmp(P->arena, snapshot, snap_used) == 0);
    CHECK(has(0x00, 0x00, setup, 400));

    /* Without the flash: a RAM store that never writes. */
    reboot(false, &info);
    CHECK(!info.flash && bridge_kvs_is_ready() && kvs_used_get(KVS_PROTOCOL) == 0);
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk, 32, now));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + 100000));
}

/* After a cut at any step of a write, a boot finds the old contents or the
 * new ones. */
static void test_cuts(void) {
    uint8_t oldv[40], newv[300];
    memset(oldv, 0x33, sizeof oldv);
    memset(newv, 0x77, sizeof newv);
    for (long cut = 1;; cut++) {
        blank_flash();
        reboot(true, NULL);
        CHECK(bridge_kvs_set(0x90, 0x21, oldv, sizeof oldv, now));
        settle_and_write();
        /* Two writes so both slots have held a record. */
        CHECK(bridge_kvs_set(0x90, 0x22, oldv, 1, now));
        settle_and_write();
        CHECK(bridge_kvs_set(0x90, 0x21, newv, sizeof newv, now));
        now += KVS_SETTLE_MS;
        fm.cut_in = cut;
        uint32_t                   seq;
        enum kvs_run_rc      rc       = kvs_run(KVS_PROTOCOL, now, &seq);
        bool                       finished = !fm.dead;
        struct kvs_boot_info info;
        reboot(true, &info);
        CHECK(info.found);
        bool is_old = has(0x90, 0x21, oldv, sizeof oldv);
        bool is_new = has(0x90, 0x21, newv, sizeof newv);
        CHECK(is_old != is_new);
        CHECK(has(0x90, 0x22, oldv, 1));
        if (finished) {
            CHECK_EQ(rc, KVS_WROTE);
            CHECK(is_new);
            break;
        }
        CHECK(rc == KVS_FLASH_FAIL);
        CHECK(cut < 100);
    }
}

/* A change while the radio task writes: the net task runs while the radio
 * task waits on a program cycle, between its chunks, outside the lock. */
static uint8_t during_val[8] = {9, 9, 9, 9, 9, 9, 9, 9};

static void net_turn(void) {
    CHECK_EQ(fm.locks, 0);
    CHECK(bridge_kvs_set(0x90, 0x30, during_val, sizeof during_val, now));
}

static void late_turn(void) {
    during_val[0]++;
    net_turn();
    (void)kvs_hurry(KVS_PROTOCOL);
}

static void test_change_during_write(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t v[200];
    memset(v, 0x42, sizeof v);
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    settle_and_write();
    CHECK(bridge_kvs_set(0x90, 0x22, v, sizeof v, now));
    now += KVS_SETTLE_MS;
    fm.during_program = net_turn; /* after the header, before the arena's chunks */
    uint32_t seq;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_CHANGED);
    /* The interrupted slot is not a record: a boot now finds the first write. */
    uint8_t keep[KVS_PROTOCOL_ARENA];
    memcpy(keep, P->arena, sizeof keep);
    uint16_t keep_used = P->used;
    uint32_t keep_gen = P->gen, keep_written = P->written_gen, keep_changed = P->changed_at;
    bool     keep_have   = P->have_newest;
    unsigned keep_newest = P->newest;
    uint32_t keep_seq    = P->newest_seq;
    struct kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.found && absent(0x90, 0x22) && absent(0x90, 0x30));
    /* Back to the running state: the next write carries both changes. */
    memcpy(P->arena, keep, KVS_PROTOCOL_ARENA);
    P->used        = keep_used;
    P->gen         = keep_gen;
    P->written_gen = keep_written;
    P->changed_at  = keep_changed;
    P->have_newest = keep_have;
    P->newest      = keep_newest;
    P->newest_seq  = keep_seq;
    CHECK(kvs_is_due(KVS_PROTOCOL, now + KVS_SETTLE_MS));
    now += KVS_SETTLE_MS;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    reboot(true, &info);
    CHECK(has(0x90, 0x22, v, sizeof v) && has(0x90, 0x30, during_val, sizeof during_val));
}

/* A write that somebody waits for does not wait for more changes. */
static void test_hurry(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t  v[200];
    uint32_t seq;
    memset(v, 0x42, sizeof v);
    CHECK(kvs_is_written(KVS_PROTOCOL, kvs_hurry(KVS_PROTOCOL)) && !kvs_is_due(KVS_PROTOCOL, now));
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now));
    uint32_t is = kvs_hurry(KVS_PROTOCOL);
    CHECK(kvs_is_due(KVS_PROTOCOL, now) && !kvs_is_written(KVS_PROTOCOL, is));
    CHECK(!kvs_is_due(KVS_FRAMEWORK, now)); /* the other store */
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(kvs_is_written(KVS_PROTOCOL, is));
    /* The next change waits for more again. */
    CHECK(bridge_kvs_set(0x90, 0x22, v, sizeof v, now));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + KVS_SETTLE_MS - 1u) && kvs_is_written(KVS_PROTOCOL, is));
    /* Something changes during the write: it starts over at once, and has both. */
    is                = kvs_hurry(KVS_PROTOCOL);
    fm.during_program = net_turn;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_CHANGED);
    CHECK(!kvs_is_written(KVS_PROTOCOL, is) && kvs_is_due(KVS_PROTOCOL, now));
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(kvs_is_written(KVS_PROTOCOL, is) && kvs_is_saved());
    /* Another one waits for its write, and this one is already past the look for changes. */
    v[1] = 1;
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    is           = kvs_hurry(KVS_PROTOCOL);
    fm.late      = late_turn;
    fm.late_from = fm.programs;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(kvs_is_written(KVS_PROTOCOL, is) && !kvs_is_saved() && fm.late == NULL);
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    /* A failed one is tried again no sooner than any other. */
    v[0] = 1;
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    is           = kvs_hurry(KVS_PROTOCOL);
    fm.prog_fail = true;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_FLASH_FAIL);
    fm.prog_fail = false;
    CHECK(!kvs_is_written(KVS_PROTOCOL, is) && !kvs_is_due(KVS_PROTOCOL, now + 1u));
    now += KVS_SETTLE_MS;
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(kvs_is_written(KVS_PROTOCOL, is));
    /* Nothing to wait for with no flash. */
    reboot(false, NULL);
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(kvs_is_written(KVS_PROTOCOL, kvs_hurry(KVS_PROTOCOL)));
}

/* A failed program is retried after another settle time. */
static void test_fail_and_retry(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t v[10] = {1};
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    now += KVS_SETTLE_MS;
    fm.prog_fail = true;
    uint32_t seq;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_FLASH_FAIL);
    /* Retried after another settle time, not at once. */
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + 1));
    fm.prog_fail = false;
    now += KVS_SETTLE_MS;
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
}

/* A change undone before its write erases nothing, unless the record it would
 * rely on has been damaged. */
static void test_undone(void) {
    blank_flash();
    struct kvs_boot_info info;
    reboot(true, NULL);
    uint8_t v[90] = {1}, w[90] = {2};
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(!kvs_is_saved());
    settle_and_write();
    CHECK(kvs_is_saved() && P->newest_seq == 1u);
    static uint8_t before[sizeof mem];
    memcpy(before, mem, sizeof mem);
    CHECK(bridge_kvs_set(0x90, 0x21, w, sizeof w, now));
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(!kvs_is_saved());
    now += KVS_SETTLE_MS;
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    uint32_t seq;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_SAME);
    CHECK(seq == 1u && kvs_is_saved() && !kvs_is_due(KVS_PROTOCOL, now + 100000u));
    CHECK(memcmp(before, mem, sizeof mem) == 0);
    reboot(true, &info);
    CHECK(info.seq == 1u && has(0x90, 0x21, v, sizeof v));
    /* The newest record is damaged since: the same contents are written. */
    CHECK(bridge_kvs_set(0x90, 0x21, w, sizeof w, now));
    CHECK(bridge_kvs_set(0x90, 0x21, v, sizeof v, now));
    mem[SLOT_A + 40u] ^= 1u;
    now += KVS_SETTLE_MS;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    reboot(true, &info);
    CHECK(info.seq == 2u && has(0x90, 0x21, v, sizeof v));
}

/* A flash that keeps failing is erased ever less often, also while the
 * contents keep changing. */
static void test_fail_backs_off(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t  v     = 0;
    unsigned tries = 0;
    uint32_t seq;
    fm.prog_fail = true;
    for (uint32_t t = 0; t < 24u * 3600u; t++, now += 1000u) {
        if (t % 5u == 0) {
            v++;
            CHECK(bridge_kvs_set(0x90, 0x21, &v, 1, now));
        }
        if (kvs_is_due(KVS_PROTOCOL, now)) {
            CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_FLASH_FAIL);
            tries++;
        }
    }
    CHECK(tries > 100u && tries < 160u);
    fm.prog_fail = false;
    now += KVS_RETRY_MAX_MS;
    CHECK(kvs_is_due(KVS_PROTOCOL, now));
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK(bridge_kvs_set(0x90, 0x22, &v, 1, now)); /* and back to normal */
    settle_and_write();
}

/* A reboot clears the reset's state too. */
static void reboot_all(bool flash, struct kvs_boot_info *info) {
    reset_state = 0;
    reset_ndrop = 0;
    frozen      = false;
    reboot(flash, info);
}

static const uint8_t setup_v[20]   = {0x5e, 1, 2, 3};
static const uint8_t pairing_v[70] = {0xA0, 7};
static const uint8_t ltsk_v[32]    = {0x90, 9};
static const uint8_t drop[]        = {0x90, 0x92, 0xA0};

/* The store as a paired bridge has it, written to both slots. */
static void paired_store(void) {
    blank_flash();
    reboot_all(true, NULL);
    CHECK(bridge_kvs_set(0x00, 0x00, setup_v, sizeof setup_v, now));
    CHECK(bridge_kvs_set(0x90, 0x21, ltsk_v, sizeof ltsk_v, now));
    settle_and_write();
    CHECK(bridge_kvs_set(0xA0, 0x00, pairing_v, sizeof pairing_v, now));
    CHECK(bridge_kvs_set(0x92, 0x01, ltsk_v, 4, now));
    settle_and_write();
}

/* Writes the framework's store when it is due. */
static void write_framework(void) {
    uint32_t seq;
    now += KVS_SETTLE_MS;
    CHECK(kvs_is_due(KVS_FRAMEWORK, now));
    CHECK_EQ(kvs_run(KVS_FRAMEWORK, now, &seq), KVS_WROTE);
}

static bool slot_has_bytes(uint32_t base, const uint8_t *v, size_t n) {
    for (uint32_t at = base; at + n <= base + FLASH_SECTOR; at++) {
        if (memcmp(mem + at, v, n) == 0) {
            return true;
        }
    }
    return false;
}

/* The reset drops the ADK's domains, keeps the setup information, and
 * leaves no dropped key in either slot. */
static void test_reset_keeps_setup(void) {
    paired_store();
    bridge_kvs_reset_request(drop, sizeof drop);
    CHECK(bridge_kvs_reset_is_pending() && !bridge_kvs_reset_is_applied());
    CHECK(!kvs_reset_finish(now)); /* not before the net task applied it */
    bridge_kvs_reset_apply(now);
    CHECK(bridge_kvs_reset_is_applied() && !bridge_kvs_reset_is_pending());
    /* Frozen: the ADK cannot put a pairing back. */
    CHECK(!bridge_kvs_set(0xA0, 0x01, pairing_v, sizeof pairing_v, now));
    CHECK(!bridge_kvs_remove(0x00, 0x00, now));
    CHECK(!bridge_kvs_purge(0x00, now));
    CHECK(has(0x00, 0x00, setup_v, sizeof setup_v) && absent(0x90, 0x21) && absent(0xA0, 0x00));
    CHECK(kvs_reset_finish(now));
    CHECK(!slot_has_bytes(SLOT_A, pairing_v, sizeof pairing_v));
    CHECK(!slot_has_bytes(SLOT_B, pairing_v, sizeof pairing_v));
    CHECK(!slot_has_bytes(SLOT_A, ltsk_v, sizeof ltsk_v));
    CHECK(!slot_has_bytes(SLOT_B, ltsk_v, sizeof ltsk_v));
    struct kvs_boot_info info;
    reboot_all(true, &info);
    CHECK(info.found);
    CHECK(has(0x00, 0x00, setup_v, sizeof setup_v));
    CHECK(absent(0x90, 0x21) && absent(0x92, 0x01) && absent(0xA0, 0x00));
    /* Working again after the restart. */
    CHECK(bridge_kvs_set(0xA0, 0x00, pairing_v, sizeof pairing_v, now));
    settle_and_write();
}

/* The factory reset drops the bridge framework's domain too, which a
 * protocol's own reset leaves: nothing of it stays in either slot. */
static void test_reset_everything(void) {
    static const uint8_t zones_v[24] = {0x01, 0x5A, 0xC3, 9, 8, 7};
    static const uint8_t all[]       = {0x90, 0x92, 0xA0, 0x01};
    _Static_assert(sizeof all <= KVS_RESET_DROP_MAX, "every domain is dropped");
    for (unsigned k = 0; k < 2u; k++) {
        paired_store();
        CHECK(bridge_kvs_set(0x01, 0x03, zones_v, sizeof zones_v, now));
        write_framework();
        bridge_kvs_reset_request(k ? all : drop, k ? sizeof all : sizeof drop);
        bridge_kvs_reset_apply(now);
        CHECK(kvs_reset_finish(now));
        reboot_all(true, NULL);
        CHECK(has(0x00, 0x00, setup_v, sizeof setup_v) && absent(0xA0, 0x00));
        CHECK_EQ(absent(0x01, 0x03), k == 1u);
        CHECK_EQ(slot_has_bytes(FLASH_LOCAL_A, zones_v, sizeof zones_v)
                     || slot_has_bytes(FLASH_LOCAL_B, zones_v, sizeof zones_v),
                 k == 0u);
    }
}

/* The framework's sectors never have a protocol's keys, the protocol's never the framework's
 * record, and each store is written for its own changes alone. */
static void test_apart(void) {
    static const uint8_t zones_v[24] = {0x01, 0x5A, 0xC3, 9, 8, 7};
    paired_store();
    CHECK(!kvs_is_due(KVS_FRAMEWORK, now + 100000u));
    CHECK(kvs_is_saved());
    CHECK(bridge_kvs_set(0x01, 0x03, zones_v, sizeof zones_v, now));
    CHECK(!kvs_is_due(KVS_PROTOCOL, now + 100000u) && !kvs_is_saved());
    CHECK_EQ(kvs_used_get(KVS_FRAMEWORK), ENTRY_HDR + sizeof zones_v);
    write_framework();
    CHECK(kvs_is_saved());
    for (uint32_t s = 0; s < 2u; s++) {
        CHECK(!slot_has_bytes(FLASH_LOCAL_A + s * FLASH_SECTOR, ltsk_v, sizeof ltsk_v));
        CHECK(!slot_has_bytes(FLASH_LOCAL_A + s * FLASH_SECTOR, pairing_v, sizeof pairing_v));
        CHECK(!slot_has_bytes(SLOT_A + s * FLASH_SECTOR, zones_v, sizeof zones_v));
    }
    reboot_all(true, NULL);
    CHECK(has(0x01, 0x03, zones_v, sizeof zones_v) && has(0x90, 0x21, ltsk_v, sizeof ltsk_v));
    /* One store that cannot be read leaves the other. */
    memset(mem + SLOT_A, 0, 2u * FLASH_SECTOR);
    reboot_all(true, NULL);
    CHECK(has(0x01, 0x03, zones_v, sizeof zones_v) && absent(0x90, 0x21));
}

/* A record that fits in another image only is said to be there, unless a newer one that fits is. */
static void test_too_long(void) {
    static const uint8_t v[4] = {1, 2, 3, 4};
    struct kvs_boot_info i[KVS_STORES];
    for (uint32_t seq = 1; seq <= 3u; seq += 2u) {
        blank_flash();
        reboot_all(true, NULL);
        CHECK(bridge_kvs_set(0x01, 0x03, v, sizeof v, now));
        write_framework(); /* slot A, seq 1 */
        CHECK(bridge_kvs_set(0x01, 0x04, v, sizeof v, now));
        write_framework(); /* slot B, seq 2 */
        put16(mem + FLASH_LOCAL_A + 6, KVS_ARENA + 1u);
        put32(mem + FLASH_LOCAL_A + 8, seq);
        reboot_all(true, NULL);
        kvs_boot(true, i);
        CHECK(i[KVS_FRAMEWORK].found && i[KVS_FRAMEWORK].seq == 2);
        CHECK_EQ(i[KVS_FRAMEWORK].too_long, seq == 3u);
        put16(mem + FLASH_LOCAL_A + 6, KVS_ARENA_MAX + 1u); /* no image's */
        kvs_boot(true, i);
        CHECK(!i[KVS_FRAMEWORK].too_long && !i[KVS_PROTOCOL].too_long);
    }
}

/* One store's sectors do not erase: the reset says so, and the other store is cleared still. */
static void test_reset_one_fails(void) {
    static const uint8_t zones_v[24] = {0x01, 0x5A, 0xC3, 9, 8, 7};
    static const uint8_t all[]       = {0x90, 0x92, 0xA0, 0x01};
    for (int k = 0; k < 2; k++) {
        paired_store();
        CHECK(bridge_kvs_set(0x01, 0x03, zones_v, sizeof zones_v, now));
        write_framework();
        bridge_kvs_reset_request(all, sizeof all);
        bridge_kvs_reset_apply(now);
        fm.fails = k ? MX25R_AREA_LOCAL : MX25R_AREA_PROTOCOL;
        CHECK(!kvs_reset_finish(now));
        fm.fails = MX25R_AREA_RECORDS;
        reboot_all(true, NULL);
        CHECK_EQ(absent(0x01, 0x03), !k);
        CHECK_EQ(absent(0xA0, 0x00), k);
        CHECK(has(0x00, 0x00, setup_v, sizeof setup_v));
    }
}

/* The protocol's keys go first: with the power gone in the framework's part they are gone. */
static void test_reset_order(void) {
    static const uint8_t zones_v[24] = {0x01, 0x5A, 0xC3, 9, 8, 7};
    static const uint8_t all[]       = {0x90, 0x92, 0xA0, 0x01};
    bool                 between     = false;
    for (long cut = 1; cut < 100; cut++) {
        paired_store();
        CHECK(bridge_kvs_set(0x01, 0x03, zones_v, sizeof zones_v, now));
        write_framework();
        bridge_kvs_reset_request(all, sizeof all);
        bridge_kvs_reset_apply(now);
        fm.cut_in       = cut;
        const bool done = kvs_reset_finish(now);
        reboot_all(true, NULL);
        CHECK(!absent(0x01, 0x03) || absent(0xA0, 0x00));
        between = between || (absent(0xA0, 0x00) && !absent(0x01, 0x03));
        if (done) {
            break;
        }
    }
    CHECK(between);
}

/* What another protocol's image left in the same sectors is not read as a store, and the first
 * writes go over it. */
static void test_other_protocol(void) {
    static const uint8_t record[16] = {'R', 'E', 'C', '1', 1, 0, 200, 0, 9};
    blank_flash();
    memset(mem + SLOT_A, 0x5A, 2u * FLASH_SECTOR);
    memcpy(mem + SLOT_A, record, sizeof record);
    memcpy(mem + SLOT_B, record, sizeof record);
    struct kvs_boot_info info;
    reboot_all(true, &info);
    CHECK(info.flash && !info.found && info.used == 0);
    for (uint8_t i = 1; i <= 2u; i++) {
        CHECK(bridge_kvs_set(0x90, 0x21, &i, 1, now));
        settle_and_write();
    }
    CHECK(!slot_has_bytes(SLOT_A, record, sizeof record));
    CHECK(!slot_has_bytes(SLOT_B, record, sizeof record));
    reboot_all(true, &info);
    CHECK(info.found && info.seq == 2u);
}

/* A power cut at any step of the reset's flash work: a boot finds the
 * paired store or the reset one, and the setup information either way. */
static void test_reset_cuts(void) {
    for (long cut = 1;; cut++) {
        paired_store();
        bridge_kvs_reset_request(drop, sizeof drop);
        bridge_kvs_reset_apply(now);
        fm.cut_in                           = cut;
        bool                       done     = kvs_reset_finish(now);
        bool                       finished = !fm.dead;
        struct kvs_boot_info info;
        reboot_all(true, &info);
        CHECK(info.found);
        CHECK(has(0x00, 0x00, setup_v, sizeof setup_v));
        bool paired = has(0xA0, 0x00, pairing_v, sizeof pairing_v);
        CHECK(paired == has(0x90, 0x21, ltsk_v, sizeof ltsk_v));
        if (finished) {
            CHECK(done && !paired);
            break;
        }
        CHECK(!done);
        CHECK(cut < 100);
    }
}

/* A read error on the newest record's second read at boot: the older
 * record loads instead, and the next write goes over the newest, with a
 * seq above both, so the boot after it takes the new one (review finding,
 * 2026-12-21). */
static void test_boot_reread_fails(void) {
    paired_store(); /* slot A: setup and LTSK, seq 1; slot B: all four, seq 2 */
    fm.fail_base  = SLOT_B;
    fm.fail_visit = 2; /* the first check passes, the read into the arena fails */
    fm.visits     = 0;
    struct kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.found && info.seq == 1);
    CHECK(has(0x90, 0x21, ltsk_v, sizeof ltsk_v) && absent(0xA0, 0x00));
    CHECK(bridge_kvs_set(0xA0, 0x05, pairing_v, sizeof pairing_v, now));
    now += KVS_SETTLE_MS;
    uint32_t seq = 0;
    CHECK_EQ(kvs_run(KVS_PROTOCOL, now, &seq), KVS_WROTE);
    CHECK_EQ(seq, 3); /* above slot B's 2, though slot A was loaded */
    reboot(true, &info);
    CHECK(info.found && info.seq == 3);
    CHECK(has(0xA0, 0x05, pairing_v, sizeof pairing_v) && absent(0xA0, 0x00));
    /* Slot B, written over the record that read badly, is the newest. */
    CHECK(slot_has_bytes(SLOT_B, pairing_v, sizeof pairing_v));
}

/* The net task and the radio task's fallback both try to apply the reset:
 * only the first applies it, and the store takes no change from the
 * request on (review finding, 2026-12-21). */
static void test_reset_claimed_once(void) {
    paired_store();
    bridge_kvs_reset_request(drop, sizeof drop);
    /* Requested, not applied: the ADK can no longer change the store. */
    CHECK(!bridge_kvs_set(0xA0, 0x01, pairing_v, sizeof pairing_v, now));
    CHECK(!bridge_kvs_remove(0x00, 0x00, now));
    uint32_t g = P->gen;
    bridge_kvs_reset_apply(now); /* the net task */
    CHECK(bridge_kvs_reset_is_applied());
    uint32_t g2 = P->gen;
    CHECK(g2 != g);
    bridge_kvs_reset_apply(now); /* the radio task's fallback: nothing more */
    CHECK_EQ(P->gen, g2);
    /* A task that finds it being applied leaves it alone. */
    reset_state = 3u;
    bridge_kvs_reset_apply(now);
    CHECK_EQ(reset_state, 3u);
    CHECK(!bridge_kvs_reset_is_pending() && !bridge_kvs_reset_is_applied());
    reset_state = 2u;
    CHECK(kvs_reset_finish(now));
    reboot_all(true, NULL);
}

/* Without the flash nothing is written and the reset reports failure. */
static void test_reset_no_flash(void) {
    reboot_all(false, NULL);
    CHECK(bridge_kvs_set(0x00, 0x00, setup_v, sizeof setup_v, now));
    bridge_kvs_reset_request(drop, sizeof drop);
    bridge_kvs_reset_apply(now);
    CHECK(!kvs_reset_finish(now));
    reboot_all(true, NULL);
}

/* A unit that is not the area's is refused, also one so high that its
 * address would wrap back into it. */
static void test_erase_bounds(void) {
    board_flash_open(BOARD_AREA_RECORD);
    CHECK(!board_flash_erase(BOARD_AREA_RECORD, BOARD_RECORD_UNITS));
    CHECK(!board_flash_erase(BOARD_AREA_RECORD, 0x100000u));
    board_flash_close(BOARD_AREA_RECORD);
}

int main(void) {
    test_ops();
    test_cuts();
    test_change_during_write();
    test_hurry();
    test_fail_and_retry();
    test_undone();
    test_fail_backs_off();
    test_reset_keeps_setup();
    test_reset_cuts();
    test_reset_everything();
    test_apart();
    test_other_protocol();
    test_too_long();
    test_reset_one_fails();
    test_reset_order();
    test_reset_no_flash();
    test_boot_reread_fails();
    test_reset_claimed_once();
    test_erase_bounds();
    CHECK_EQ(fm.locks, 0);
    return TEST_REPORT("test_kvs");
}
