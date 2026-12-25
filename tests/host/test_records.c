/* Host test for a local protocol's records (bridge/include/bridge_records.h) on a flash that can
 * lose power at any step. The code that writes them is the schedules' too (storage/flash_pair.c). */
#include "storage/records.h"

#include "board_interface.h"
#include "test.h"

#include <string.h>

/* --- The flash -------------------------------------------------------------------- */
#define SECTORS BOARD_PROTOCOL_UNITS
static struct {
    uint8_t  b[SECTORS][BOARD_FLASH_UNIT];
    unsigned erases;
    int      left; /* erases and programs until the power goes, -1 for never */
    int      bad;  /* a sector that can no longer be erased, -1 for none */
    bool     open, silent;
} fl;

static bool power(void) {
    if (fl.left > 0) {
        fl.left--;
    }
    return fl.left != 0;
}
void board_flash_open(enum board_area a) {
    CHECK(a == BOARD_AREA_PROTOCOL && !fl.open);
    fl.open = true;
}
void board_flash_close(enum board_area a) {
    CHECK(a == BOARD_AREA_PROTOCOL && fl.open);
    fl.open = false;
}
bool board_flash_read(enum board_area a, uint32_t at, uint8_t *dst, size_t n) {
    const uint32_t sector = at / BOARD_FLASH_UNIT, off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_PROTOCOL && sector < SECTORS && off + n <= BOARD_FLASH_UNIT);
    memcpy(dst, &fl.b[sector][off], n);
    return !fl.silent;
}
bool board_flash_program(enum board_area a, uint32_t at, const uint8_t *src, size_t n) {
    const uint32_t sector = at / BOARD_FLASH_UNIT, off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_PROTOCOL && fl.open && sector < SECTORS);
    CHECK(off % BOARD_FLASH_XFER == 0 && n != 0 && n <= BOARD_FLASH_XFER);
    const bool on = fl.left != 0, ok = power();
    unsigned   twice = 0;
    for (size_t i = 0; i < (ok ? n : n / 2u) && on; i++) {
        twice += fl.b[sector][off + i] != 0xFF;
        fl.b[sector][off + i] = src[i];
    }
    CHECK_EQ(twice, 0);
    return ok;
}
bool board_flash_erase(enum board_area a, unsigned sector) {
    CHECK(a == BOARD_AREA_PROTOCOL && fl.open && sector < SECTORS);
    fl.erases++;
    if ((int)sector == fl.bad) {
        return false;
    }
    const bool on = fl.left != 0, ok = power();
    if (on) {
        memset(fl.b[sector], 0xFF, ok ? BOARD_FLASH_UNIT : BOARD_FLASH_UNIT / 2u);
    }
    return ok;
}

static unsigned boot(bool ok) {
    const unsigned n = records_boot(ok);
    records_open();
    return n;
}

/* --- The protocol ----------------------------------------------------------------- */
static uint8_t data[BRIDGE_RECORD_MAX + 1u], out[BRIDGE_RECORD_MAX];
static size_t  out_n;

/* Content that differs with id and turn. */
static void fill(unsigned id, unsigned turn) {
    for (size_t i = 0; i < sizeof data; i++) {
        data[i] = (uint8_t)(id * 37u + turn * 91u + i * 7u + (i >> 8));
    }
}
static enum bridge_io write_parts(unsigned id, const struct bridge_part *p, unsigned count) {
    enum bridge_io r = bridge_record_write(id, p, count);
    if (r == BRIDGE_IO_BUSY) {
        CHECK_EQ(bridge_record_write(id, p, count), BRIDGE_IO_BUSY); /* not before its turn */
        (void)records_run();
        r = bridge_record_write(id, p, count);
    }
    return r;
}
static enum bridge_io write(unsigned id, unsigned turn, size_t n) {
    fill(id, turn);
    return write_parts(id, &(struct bridge_part){data, n}, 1);
}
static enum bridge_io read(unsigned id, size_t max) {
    enum bridge_io r = bridge_record_read(id, out, max, &out_n);
    if (r == BRIDGE_IO_BUSY) {
        CHECK_EQ(out_n, 0);
        (void)records_run();
        r = bridge_record_read(id, out, max, &out_n);
    }
    return r;
}
static enum bridge_io take_away(unsigned id) {
    enum bridge_io r = bridge_record_remove(id);
    if (r == BRIDGE_IO_BUSY) {
        (void)records_run();
        r = bridge_record_remove(id);
    }
    return r;
}
static bool holds(unsigned id, unsigned turn, size_t n) {
    fill(id, turn);
    return read(id, sizeof out) == BRIDGE_IO_DONE && out_n == n && memcmp(out, data, n) == 0;
}
static bool none(unsigned id) {
    return read(id, sizeof out) == BRIDGE_IO_DONE && out_n == 0;
}
static bool is_blank(unsigned sector) {
    for (unsigned i = 0; i < BOARD_FLASH_UNIT; i++) {
        if (fl.b[sector][i] != 0xFFu) {
            return false;
        }
    }
    return true;
}
static void start(void) {
    memset(fl.b, 0xFF, sizeof fl.b);
    fl.left = fl.bad = -1;
    fl.erases = 0;
    fl.open = fl.silent = false;
    CHECK_EQ(boot(true), 0);
}

/* --- Tests ------------------------------------------------------------------------ */
/* Before the flash was looked at nothing is known: not yet, and not "none". */
static void test_first(void) {
    CHECK_EQ(bridge_record_read(0, out, sizeof out, &out_n), BRIDGE_IO_BUSY);
    CHECK(!records_is_due());
    CHECK_EQ(records_boot(true), 0); /* found, but not to be touched yet */
    CHECK_EQ(bridge_record_write(0, &(struct bridge_part){data, 5}, 1), BRIDGE_IO_BUSY);
    CHECK_EQ(bridge_record_read(0, out, sizeof out, &out_n), BRIDGE_IO_BUSY);
    CHECK(!records_is_due());
    CHECK_EQ(boot(false), 0); /* the flash did not answer at the start */
    CHECK_EQ(read(0, sizeof out), BRIDGE_IO_FAILED);
    CHECK_EQ(write(0, 0, 10), BRIDGE_IO_FAILED);
    CHECK_EQ(take_away(0), BRIDGE_IO_FAILED);
    CHECK(!records_erase());
}

/* A full store, each of another length, and again after a restart. */
static void test_full(void) {
    start();
    for (unsigned turn = 0; turn < 3u; turn++) {
        for (unsigned i = 0; i < BRIDGE_RECORDS_MAX; i++) {
            CHECK_EQ(write(i, turn, BRIDGE_RECORD_MAX - 5u * i - turn), BRIDGE_IO_DONE);
        }
        CHECK_EQ(boot(true), BRIDGE_RECORDS_MAX);
        for (unsigned i = 0; i < BRIDGE_RECORDS_MAX; i++) {
            CHECK(holds(i, turn, BRIDGE_RECORD_MAX - 5u * i - turn));
        }
    }
    /* The same again leaves the flash alone. */
    const unsigned e = fl.erases;
    CHECK(write(3, 2, BRIDGE_RECORD_MAX - 17u) == BRIDGE_IO_DONE && fl.erases == e);
    /* One goes, and its neighbours stay. */
    CHECK(take_away(4) == BRIDGE_IO_DONE && none(4) && is_blank(8) && is_blank(9));
    CHECK_EQ(boot(true), BRIDGE_RECORDS_MAX - 1u);
    CHECK(none(4) && holds(3, 2, BRIDGE_RECORD_MAX - 17u) && holds(5, 2, BRIDGE_RECORD_MAX - 27u));
    CHECK(take_away(4) == BRIDGE_IO_DONE); /* there is none: that is well */
    CHECK(write(4, 7, 1) == BRIDGE_IO_DONE && holds(4, 7, 1));
}

/* The parts come out as one, wherever they meet. */
static void test_parts(void) {
    start();
    for (size_t a = 0; a < 140u; a++) {
        fill(1, (unsigned)a);
        const struct bridge_part p[] = {{data, a}, {data + a, 71}, {data + a + 71u, 300u - a}};
        CHECK_EQ(write_parts(1, p, 3), BRIDGE_IO_DONE);
        CHECK(holds(1, (unsigned)a, 371));
    }
}

static void test_refused(void) {
    start();
    const struct bridge_part p[4] = {{data, 1}, {data, 1}, {data, 1}, {data, 1}};
    CHECK_EQ(write_parts(0, p, 4), BRIDGE_IO_FAILED);
    CHECK_EQ(write_parts(0, NULL, 0), BRIDGE_IO_FAILED);
    CHECK_EQ(write(0, 0, 0), BRIDGE_IO_FAILED);
    CHECK_EQ(write(0, 0, BRIDGE_RECORD_MAX + 1u), BRIDGE_IO_FAILED);
    const struct bridge_part q[2] = {{data, 1}, {data, SIZE_MAX}};
    CHECK_EQ(write_parts(0, q, 2), BRIDGE_IO_FAILED);
    CHECK_EQ(write(BRIDGE_RECORDS_MAX, 0, 1), BRIDGE_IO_FAILED);
    CHECK_EQ(read(BRIDGE_RECORDS_MAX, sizeof out), BRIDGE_IO_FAILED);
    CHECK_EQ(take_away(BRIDGE_RECORDS_MAX), BRIDGE_IO_FAILED);
    CHECK(!records_is_due() && fl.erases == 0);
    /* No room for it: nothing past the room is written. */
    CHECK_EQ(write(0, 0, 100), BRIDGE_IO_DONE);
    memset(out, 0xEE, sizeof out);
    CHECK(read(0, 99) == BRIDGE_IO_FAILED && out_n == 0 && out[99] == 0xEE);
    CHECK_EQ(read(0, 100), BRIDGE_IO_DONE);
    /* An answer nobody fetched is not taken for that to another request. */
    CHECK_EQ(bridge_record_remove(0), BRIDGE_IO_BUSY);
    (void)records_run();
    CHECK(none(0));
    /* Nor to one for the same record with other data, or another place for it. */
    const struct bridge_part a = {"first", 5}, b = {"other", 5};
    CHECK_EQ(bridge_record_write(0, &a, 1), BRIDGE_IO_BUSY);
    (void)records_run();
    CHECK_EQ(write_parts(0, &b, 1), BRIDGE_IO_DONE);
    uint8_t elsewhere[8];
    CHECK_EQ(bridge_record_read(0, elsewhere, sizeof elsewhere, &out_n), BRIDGE_IO_BUSY);
    (void)records_run();
    memset(out, 0, sizeof out);
    CHECK(read(0, sizeof out) == BRIDGE_IO_DONE && out_n == 5 && memcmp(out, "other", 5) == 0);
}

/* The power goes at each step of a write: the old record or the new one, whole. */
static void test_power_write(void) {
    unsigned before = 0, after = 0;
    for (unsigned turns = 0; turns < 3u; turns++) { /* none before, then in either sector */
        for (int cut = 1; cut < 21; cut++) {
            start();
            for (unsigned i = 0; i < turns; i++) {
                CHECK_EQ(write(2, i, 900), BRIDGE_IO_DONE);
            }
            fl.left                = cut;
            const enum bridge_io r = write(2, 9, 1024);
            fl.left                = -1;
            (void)boot(true);
            const bool new = holds(2, 9, 1024), old = turns ? holds(2, turns - 1u, 900) : none(2);
            CHECK(old != new);
            CHECK_EQ(r == BRIDGE_IO_DONE, new);
            before += old;
            after += new;
            CHECK(write(2, 5, 40) == BRIDGE_IO_DONE && holds(2, 5, 40));
        }
    }
    CHECK(before != 0 && after != 0);
}

/* ... and of a removal: the last record or none, never the one before, and doing it again
 * finishes. */
static void test_power_remove(void) {
    for (unsigned turns = 1; turns < 4u; turns++) {
        for (int cut = 1; cut < 4; cut++) {
            for (unsigned all = 0; all < 2u; all++) {
                start();
                for (unsigned i = 0; i < turns; i++) {
                    CHECK_EQ(write(2, i, 900), BRIDGE_IO_DONE);
                }
                fl.left       = cut;
                const bool ok = all ? records_erase() : take_away(2) == BRIDGE_IO_DONE;
                fl.left       = -1;
                (void)boot(true);
                const bool gone = none(2);
                CHECK(gone || holds(2, turns - 1u, 900));
                CHECK(gone || !ok);
                CHECK(all ? records_erase() : take_away(2) == BRIDGE_IO_DONE);
                (void)boot(true);
                CHECK(none(2) && is_blank(4) && is_blank(5));
            }
        }
    }
}

/* A sector that fails. Record 1 is in sector 3, the one before it in 2. */
static void test_failing(void) {
    for (int bad = 2; bad < 4; bad++) {
        start();
        CHECK(write(1, 0, 500) == BRIDGE_IO_DONE && write(1, 1, 500) == BRIDGE_IO_DONE);
        CHECK(!is_blank(2) && !is_blank(3));
        fl.bad = bad;
        /* Said to have failed, and never the older one instead. */
        CHECK_EQ(take_away(1), BRIDGE_IO_FAILED);
        CHECK(holds(1, 1, 500));
        (void)boot(true);
        CHECK(holds(1, 1, 500));
        CHECK_EQ(write(1, 2, 500), bad == 2 ? BRIDGE_IO_FAILED : BRIDGE_IO_DONE);
        CHECK(holds(1, bad == 2 ? 1 : 2, 500));
        /* A reset takes what it can. */
        CHECK(write(0, 0, 10) == BRIDGE_IO_DONE && write(9, 0, 10) == BRIDGE_IO_DONE);
        CHECK(!records_erase());
        for (unsigned s = 0; s < SECTORS; s++) {
            CHECK(is_blank(s) || (int)s == bad);
        }
    }
    /* Changed in the flash since the start: it is not given out. */
    start();
    CHECK_EQ(write(6, 0, 500), BRIDGE_IO_DONE);
    fl.b[12][200] ^= 1u;
    CHECK(read(6, sizeof out) == BRIDGE_IO_FAILED && out_n == 0);
    CHECK_EQ(boot(true), 0);
    /* A flash that no longer answers. */
    CHECK_EQ(write(6, 0, 500), BRIDGE_IO_DONE);
    fl.silent = true;
    CHECK(read(6, sizeof out) == BRIDGE_IO_FAILED && write(6, 1, 5) == BRIDGE_IO_FAILED);
    CHECK(take_away(6) == BRIDGE_IO_FAILED && !records_erase());
}

int main(void) {
    test_first();
    test_full();
    test_parts();
    test_refused();
    test_power_write();
    test_power_remove();
    test_failing();
    return TEST_REPORT("test_records");
}
