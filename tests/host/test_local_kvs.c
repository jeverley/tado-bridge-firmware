/* Host tests for the framework's key-value store (framework/model/local_kvs.h) against a
 * NOR flash model with power cuts and failing programs. Checked: the store
 * operations the ADK relies on; nothing is written while nothing changed or
 * before the settle time; after a cut at any step of a write a boot loads
 * the old contents or the new ones, never anything else; a change made
 * during a write leaves that slot invalid and is written next time; nothing
 * outside the framework's two sectors is ever erased or programmed, and only
 * while the framework's area is selected; no byte is programmed twice without
 * an erase. The module is included whole, so a "reboot" can clear its
 * state. */
#include "model/local_kvs.c"

#include "flash_layout.h"
#include "mx25r.h"
#include "store.h"

#include "test.h"

#include <stdlib.h>

/* --- Flash model -------------------------------------------------------------- */
static uint8_t mem[FLASH_SIZE];
static bool    programmed[FLASH_SIZE];

static struct {
    bool     area;
    long     cut_in; /* program/erase steps until the cut; 0: none */
    bool     dead;
    bool     prog_fail;
    unsigned programs, erases, locks;
    /* The net task's turn during a program cycle: the next program first
     * runs this. */
    void (*during_program)(void);
    /* A passing read error: the read of this slot's header (its first
     * bytes) on the given visit fails, once. 0: none. */
    uint32_t fail_base;
    unsigned fail_visit, visits;
} fm;

enum mx25r_area mx25r_area(enum mx25r_area a) {
    CHECK(a == (fm.area ? MX25R_AREA_RECORDS : MX25R_AREA_LOCAL));
    fm.area = !fm.area;
    return a;
}

void port_lock(void) {
    CHECK_EQ(fm.locks, 0); /* never nested */
    fm.locks++;
}

void port_unlock(void) {
    CHECK_EQ(fm.locks, 1);
    fm.locks--;
}

static bool in_hk(uint32_t addr, size_t n) {
    return addr >= FLASH_LOCAL_BEGIN && n <= FLASH_LOCAL_END - addr;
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
    memcpy(dst, mem + addr, n);
    return true;
}

bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    CHECK(fm.area && in_hk(addr, n));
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
    CHECK(fm.area && in_hk(addr, FLASH_SECTOR) && addr % FLASH_SECTOR == 0);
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
static void reboot(bool flash, struct local_kvs_boot_info *info) {
    memset(arena, 0, sizeof arena);
    used  = 0;
    ready = flash_ok = have_newest = false;
    gen = written_gen = changed_at = 0;
    newest                         = 0;
    newest_seq                     = 0;
    fm.dead                        = false;
    fm.cut_in                      = 0;
    fm.prog_fail                   = false;
    struct local_kvs_boot_info i;
    local_kvs_boot(flash, info ? info : &i);
}

static void blank_flash(void) {
    memset(mem, 0xFF, sizeof mem);
    memset(programmed, 0, sizeof programmed);
}

/* --- Helpers ---------------------------------------------------------------- */
static bool has(uint8_t d, uint8_t k, const void *want, size_t n) {
    uint8_t buf[LOCAL_KVS_VALUE_MAX];
    size_t  len   = 0;
    bool    found = false;
    CHECK(local_kvs_get(d, k, buf, sizeof buf, &len, &found));
    return found && len == n && memcmp(buf, want, n) == 0;
}

static bool absent(uint8_t d, uint8_t k) {
    bool found = true;
    CHECK(local_kvs_get(d, k, NULL, 0, NULL, &found));
    return !found;
}

static uint32_t now = 1000;

static void settle_and_write(void) {
    now += LOCAL_KVS_SETTLE_MS;
    CHECK(local_kvs_due(now));
    uint32_t seq;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
    CHECK(!local_kvs_due(now));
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
        CHECK(local_kvs_remove(0xA0, key, now));
    }
    return true;
}

/* --- Tests ---------------------------------------------------------------------- */
static void test_ops(void) {
    blank_flash();
    struct local_kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.flash && !info.found);
    CHECK(local_kvs_ready());
    CHECK(!local_kvs_due(now + 100000)); /* nothing changed */

    uint8_t ltsk[32], pair[70], big[LOCAL_KVS_VALUE_MAX + 1];
    for (unsigned i = 0; i < sizeof ltsk; i++) {
        ltsk[i] = (uint8_t)(i * 7u + 1u);
    }
    memset(pair, 0x5A, sizeof pair);
    CHECK(absent(0x90, 0x21));
    CHECK(local_kvs_set(0x90, 0x21, ltsk, sizeof ltsk, now));
    CHECK(has(0x90, 0x21, ltsk, sizeof ltsk));
    CHECK(!local_kvs_set(0x90, 0x01, big, sizeof big, now)); /* too long */

    /* Same value again: no change, nothing to write. */
    settle_and_write();
    CHECK(local_kvs_set(0x90, 0x21, ltsk, sizeof ltsk, now));
    CHECK(!local_kvs_due(now + LOCAL_KVS_SETTLE_MS));

    /* Replace with a different length, then with the same length. */
    CHECK(local_kvs_set(0x90, 0x21, ltsk, 16, now));
    CHECK(has(0x90, 0x21, ltsk, 16));
    ltsk[0] ^= 0xFF;
    CHECK(local_kvs_set(0x90, 0x21, ltsk, 16, now));
    CHECK(has(0x90, 0x21, ltsk, 16));

    /* The settle time: not due until LOCAL_KVS_SETTLE_MS after the last change. */
    CHECK(!local_kvs_due(now + LOCAL_KVS_SETTLE_MS - 1));
    CHECK(local_kvs_due(now + LOCAL_KVS_SETTLE_MS));

    /* Pairings: each, remove during each, purge. */
    for (uint8_t k = 0; k < 4; k++) {
        pair[0] = k;
        CHECK(local_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    CHECK(local_kvs_set(0x92, 0, pair, 3, now));
    struct each_ctx e = {0};
    CHECK(local_kvs_each(0xA0, each_fn, &e));
    CHECK_EQ(e.n, 4);
    CHECK(e.keys[0] == 0 && e.keys[3] == 3);
    struct each_ctx r = {.remove = true};
    CHECK(local_kvs_each(0xA0, each_fn, &r));
    CHECK_EQ(r.n, 4);
    for (uint8_t k = 0; k < 4; k++) {
        CHECK(absent(0xA0, k));
    }
    CHECK(has(0x92, 0, pair, 3));
    for (uint8_t k = 0; k < 3; k++) {
        CHECK(local_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    CHECK(local_kvs_purge(0xA0, now));
    CHECK(absent(0xA0, 0) && absent(0xA0, 2));
    CHECK(has(0x90, 0x21, ltsk, 16) && has(0x92, 0, pair, 3));

    /* The arena fills: 16 pairings and the setup information fit, then a
     * value that does not is refused and changes nothing. */
    uint8_t setup[420];
    memset(setup, 0x11, sizeof setup);
    CHECK(local_kvs_set(0x00, 0x00, setup, 400, now));
    for (uint8_t k = 0; k < 16; k++) {
        CHECK(local_kvs_set(0xA0, k, pair, sizeof pair, now));
    }
    size_t before = local_kvs_used();
    CHECK(before <= LOCAL_KVS_ARENA);
    for (unsigned k = 0; k < 256u && local_kvs_set(0x40, (uint8_t)k, pair, sizeof pair, now); k++) {
    }
    size_t full = local_kvs_used();
    CHECK(full + ENTRY_HDR + sizeof pair > LOCAL_KVS_ARENA);
    CHECK(!local_kvs_set(0x41, 0, pair, sizeof pair, now));
    CHECK_EQ(local_kvs_used(), full);

    /* Written, then a reboot loads exactly it. */
    settle_and_write();
    uint8_t snapshot[LOCAL_KVS_ARENA];
    memcpy(snapshot, arena, sizeof snapshot);
    uint16_t snap_used = used;
    reboot(true, &info);
    CHECK(info.found && info.used == snap_used);
    CHECK(memcmp(arena, snapshot, snap_used) == 0);
    CHECK(has(0x00, 0x00, setup, 400));

    /* Without the flash: a RAM store that never writes. */
    reboot(false, &info);
    CHECK(!info.flash && local_kvs_ready() && local_kvs_used() == 0);
    CHECK(local_kvs_set(0x90, 0x21, ltsk, 32, now));
    CHECK(!local_kvs_due(now + 100000));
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
        CHECK(local_kvs_set(0x90, 0x21, oldv, sizeof oldv, now));
        settle_and_write();
        /* Two writes so both slots have held a record. */
        CHECK(local_kvs_set(0x90, 0x22, oldv, 1, now));
        settle_and_write();
        CHECK(local_kvs_set(0x90, 0x21, newv, sizeof newv, now));
        now += LOCAL_KVS_SETTLE_MS;
        fm.cut_in = cut;
        uint32_t                   seq;
        enum local_kvs_run_rc      rc       = local_kvs_run(now, &seq);
        bool                       finished = !fm.dead;
        struct local_kvs_boot_info info;
        reboot(true, &info);
        CHECK(info.found);
        bool is_old = has(0x90, 0x21, oldv, sizeof oldv);
        bool is_new = has(0x90, 0x21, newv, sizeof newv);
        CHECK(is_old != is_new);
        CHECK(has(0x90, 0x22, oldv, 1));
        if (finished) {
            CHECK_EQ(rc, LOCAL_KVS_WROTE);
            CHECK(is_new);
            break;
        }
        CHECK(rc == LOCAL_KVS_FLASH_FAIL);
        CHECK(cut < 100);
    }
}

/* A change while the radio task writes: the net task runs while the radio
 * task waits on a program cycle, between its chunks, outside the lock. */
static uint8_t during_val[8] = {9, 9, 9, 9, 9, 9, 9, 9};

static void net_turn(void) {
    CHECK_EQ(fm.locks, 0);
    CHECK(local_kvs_set(0x90, 0x30, during_val, sizeof during_val, now));
}

static void test_change_during_write(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t v[200];
    memset(v, 0x42, sizeof v);
    CHECK(local_kvs_set(0x90, 0x21, v, sizeof v, now));
    settle_and_write();
    CHECK(local_kvs_set(0x90, 0x22, v, sizeof v, now));
    now += LOCAL_KVS_SETTLE_MS;
    fm.during_program = net_turn; /* after the header, before the arena's chunks */
    uint32_t seq;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_CHANGED);
    /* The interrupted slot is not a record: a boot now finds the first write. */
    uint8_t keep[LOCAL_KVS_ARENA];
    memcpy(keep, arena, sizeof keep);
    uint16_t keep_used = used;
    uint32_t keep_gen = gen, keep_written = written_gen, keep_changed = changed_at;
    bool     keep_have   = have_newest;
    unsigned keep_newest = newest;
    uint32_t keep_seq    = newest_seq;
    struct local_kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.found && absent(0x90, 0x22) && absent(0x90, 0x30));
    /* Back to the running state: the next write carries both changes. */
    memcpy(arena, keep, sizeof arena);
    used        = keep_used;
    gen         = keep_gen;
    written_gen = keep_written;
    changed_at  = keep_changed;
    have_newest = keep_have;
    newest      = keep_newest;
    newest_seq  = keep_seq;
    CHECK(local_kvs_due(now + LOCAL_KVS_SETTLE_MS));
    now += LOCAL_KVS_SETTLE_MS;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
    reboot(true, &info);
    CHECK(has(0x90, 0x22, v, sizeof v) && has(0x90, 0x30, during_val, sizeof during_val));
}

/* A failed program is retried after another settle time. */
static void test_fail_and_retry(void) {
    blank_flash();
    reboot(true, NULL);
    uint8_t v[10] = {1};
    CHECK(local_kvs_set(0x90, 0x21, v, sizeof v, now));
    now += LOCAL_KVS_SETTLE_MS;
    fm.prog_fail = true;
    uint32_t seq;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_FLASH_FAIL);
    /* Retried after another settle time, not at once. */
    CHECK(!local_kvs_due(now + 1));
    fm.prog_fail = false;
    now += LOCAL_KVS_SETTLE_MS;
    CHECK(local_kvs_due(now));
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
}

/* A change undone before its write erases nothing, unless the record it would
 * rely on has been damaged. */
static void test_undone(void) {
    blank_flash();
    struct local_kvs_boot_info info;
    reboot(true, NULL);
    uint8_t v[90] = {1}, w[90] = {2};
    CHECK(local_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(!local_kvs_saved());
    settle_and_write();
    CHECK(local_kvs_saved() && local_kvs_writes() == 1u);
    static uint8_t before[sizeof mem];
    memcpy(before, mem, sizeof mem);
    CHECK(local_kvs_set(0x90, 0x21, w, sizeof w, now));
    CHECK(local_kvs_set(0x90, 0x21, v, sizeof v, now));
    CHECK(!local_kvs_saved());
    now += LOCAL_KVS_SETTLE_MS;
    CHECK(local_kvs_due(now));
    uint32_t seq;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_SAME);
    CHECK(seq == 1u && local_kvs_saved() && !local_kvs_due(now + 100000u));
    CHECK(memcmp(before, mem, sizeof mem) == 0);
    reboot(true, &info);
    CHECK(info.seq == 1u && has(0x90, 0x21, v, sizeof v));
    /* The newest record is damaged since: the same contents are written. */
    CHECK(local_kvs_set(0x90, 0x21, w, sizeof w, now));
    CHECK(local_kvs_set(0x90, 0x21, v, sizeof v, now));
    mem[FLASH_LOCAL_A + 40u] ^= 1u;
    now += LOCAL_KVS_SETTLE_MS;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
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
            CHECK(local_kvs_set(0x90, 0x21, &v, 1, now));
        }
        if (local_kvs_due(now)) {
            CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_FLASH_FAIL);
            tries++;
        }
    }
    CHECK(tries > 100u && tries < 160u);
    fm.prog_fail = false;
    now += LOCAL_KVS_RETRY_MAX_MS;
    CHECK(local_kvs_due(now));
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
    CHECK(local_kvs_set(0x90, 0x22, &v, 1, now)); /* and back to normal */
    settle_and_write();
}

/* A reboot clears the reset's state too. */
static void reboot_all(bool flash, struct local_kvs_boot_info *info) {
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
    CHECK(local_kvs_set(0x00, 0x00, setup_v, sizeof setup_v, now));
    CHECK(local_kvs_set(0x90, 0x21, ltsk_v, sizeof ltsk_v, now));
    settle_and_write();
    CHECK(local_kvs_set(0xA0, 0x00, pairing_v, sizeof pairing_v, now));
    CHECK(local_kvs_set(0x92, 0x01, ltsk_v, 4, now));
    settle_and_write();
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
    local_kvs_reset_request(drop, sizeof drop);
    CHECK(local_kvs_reset_pending() && !local_kvs_reset_applied());
    CHECK(!local_kvs_reset_finish(now)); /* not before the net task applied it */
    local_kvs_reset_apply(now);
    CHECK(local_kvs_reset_applied() && !local_kvs_reset_pending());
    /* Frozen: the ADK cannot put a pairing back. */
    CHECK(!local_kvs_set(0xA0, 0x01, pairing_v, sizeof pairing_v, now));
    CHECK(!local_kvs_remove(0x00, 0x00, now));
    CHECK(!local_kvs_purge(0x00, now));
    CHECK(has(0x00, 0x00, setup_v, sizeof setup_v) && absent(0x90, 0x21) && absent(0xA0, 0x00));
    CHECK(local_kvs_reset_finish(now));
    CHECK(!slot_has_bytes(FLASH_LOCAL_A, pairing_v, sizeof pairing_v));
    CHECK(!slot_has_bytes(FLASH_LOCAL_B, pairing_v, sizeof pairing_v));
    CHECK(!slot_has_bytes(FLASH_LOCAL_A, ltsk_v, sizeof ltsk_v));
    CHECK(!slot_has_bytes(FLASH_LOCAL_B, ltsk_v, sizeof ltsk_v));
    struct local_kvs_boot_info info;
    reboot_all(true, &info);
    CHECK(info.found);
    CHECK(has(0x00, 0x00, setup_v, sizeof setup_v));
    CHECK(absent(0x90, 0x21) && absent(0x92, 0x01) && absent(0xA0, 0x00));
    /* Working again after the restart. */
    CHECK(local_kvs_set(0xA0, 0x00, pairing_v, sizeof pairing_v, now));
    settle_and_write();
}

/* The factory reset drops the local framework's domain too, which a
 * protocol's own reset leaves: nothing of it stays in either slot. */
static void test_reset_everything(void) {
    static const uint8_t zones_v[24] = {0x01, 0x5A, 0xC3, 9, 8, 7};
    static const uint8_t all[]       = {0x90, 0x92, 0xA0, 0x01};
    _Static_assert(sizeof all <= LOCAL_KVS_RESET_DROP_MAX, "every domain is dropped");
    for (unsigned k = 0; k < 2u; k++) {
        paired_store();
        CHECK(local_kvs_set(0x01, 0x03, zones_v, sizeof zones_v, now));
        settle_and_write();
        local_kvs_reset_request(k ? all : drop, k ? sizeof all : sizeof drop);
        local_kvs_reset_apply(now);
        CHECK(local_kvs_reset_finish(now));
        reboot_all(true, NULL);
        CHECK(has(0x00, 0x00, setup_v, sizeof setup_v) && absent(0xA0, 0x00));
        CHECK_EQ(absent(0x01, 0x03), k == 1u);
        CHECK_EQ(slot_has_bytes(FLASH_LOCAL_A, zones_v, sizeof zones_v)
                     || slot_has_bytes(FLASH_LOCAL_B, zones_v, sizeof zones_v),
                 k == 0u);
    }
}

/* A power cut at any step of the reset's flash work: a boot finds the
 * paired store or the reset one, and the setup information either way. */
static void test_reset_cuts(void) {
    for (long cut = 1;; cut++) {
        paired_store();
        local_kvs_reset_request(drop, sizeof drop);
        local_kvs_reset_apply(now);
        fm.cut_in                           = cut;
        bool                       done     = local_kvs_reset_finish(now);
        bool                       finished = !fm.dead;
        struct local_kvs_boot_info info;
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
    fm.fail_base  = FLASH_LOCAL_B;
    fm.fail_visit = 2; /* the first check passes, the read into the arena fails */
    fm.visits     = 0;
    struct local_kvs_boot_info info;
    reboot(true, &info);
    CHECK(info.found && info.seq == 1);
    CHECK(has(0x90, 0x21, ltsk_v, sizeof ltsk_v) && absent(0xA0, 0x00));
    CHECK(local_kvs_set(0xA0, 0x05, pairing_v, sizeof pairing_v, now));
    now += LOCAL_KVS_SETTLE_MS;
    uint32_t seq = 0;
    CHECK_EQ(local_kvs_run(now, &seq), LOCAL_KVS_WROTE);
    CHECK_EQ(seq, 3); /* above slot B's 2, though slot A was loaded */
    reboot(true, &info);
    CHECK(info.found && info.seq == 3);
    CHECK(has(0xA0, 0x05, pairing_v, sizeof pairing_v) && absent(0xA0, 0x00));
    /* Slot B, written over the record that read badly, is the newest. */
    CHECK(slot_has_bytes(FLASH_LOCAL_B, pairing_v, sizeof pairing_v));
}

/* The net task and the radio task's fallback both try to apply the reset:
 * only the first applies it, and the store takes no change from the
 * request on (review finding, 2026-12-21). */
static void test_reset_claimed_once(void) {
    paired_store();
    local_kvs_reset_request(drop, sizeof drop);
    /* Requested, not applied: the ADK can no longer change the store. */
    CHECK(!local_kvs_set(0xA0, 0x01, pairing_v, sizeof pairing_v, now));
    CHECK(!local_kvs_remove(0x00, 0x00, now));
    uint32_t g = gen;
    local_kvs_reset_apply(now); /* the net task */
    CHECK(local_kvs_reset_applied());
    uint32_t g2 = gen;
    CHECK(g2 != g);
    local_kvs_reset_apply(now); /* the radio task's fallback: nothing more */
    CHECK_EQ(gen, g2);
    /* A task that finds it being applied leaves it alone. */
    reset_state = 3u;
    local_kvs_reset_apply(now);
    CHECK_EQ(reset_state, 3u);
    CHECK(!local_kvs_reset_pending() && !local_kvs_reset_applied());
    reset_state = 2u;
    CHECK(local_kvs_reset_finish(now));
    reboot_all(true, NULL);
}

/* Without the flash nothing is written and the reset reports failure. */
static void test_reset_no_flash(void) {
    reboot_all(false, NULL);
    CHECK(local_kvs_set(0x00, 0x00, setup_v, sizeof setup_v, now));
    local_kvs_reset_request(drop, sizeof drop);
    local_kvs_reset_apply(now);
    CHECK(!local_kvs_reset_finish(now));
    reboot_all(true, NULL);
}

/* A unit that is not the area's is refused, also one so high that its
 * address would wrap back into it. */
static void test_erase_bounds(void) {
    port_flash_open(PORT_AREA_RECORD);
    CHECK(!port_flash_erase(PORT_AREA_RECORD, PORT_RECORD_UNITS));
    CHECK(!port_flash_erase(PORT_AREA_RECORD, 0x100000u));
    port_flash_close(PORT_AREA_RECORD);
}

int main(void) {
    test_ops();
    test_cuts();
    test_change_during_write();
    test_fail_and_retry();
    test_undone();
    test_fail_backs_off();
    test_reset_keeps_setup();
    test_reset_cuts();
    test_reset_everything();
    test_reset_no_flash();
    test_boot_reread_fails();
    test_reset_claimed_once();
    test_erase_bounds();
    CHECK_EQ(fm.locks, 0);
    return TEST_REPORT("test_local_kvs");
}
