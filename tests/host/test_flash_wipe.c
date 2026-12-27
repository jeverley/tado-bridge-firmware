/* The factory reset of an image without the bridge framework's model, which clears what a local
 * protocol kept in an earlier image (bridge/include/bridge_protocol_storage.h), over the board's
 * storage and a flash that can fail or lose power; and the start of an image with a protocol,
 * which clears what another one kept. */
#include "storage/flash_wipe.c"

#include "flash_layout.h"
#include "mx25r.h"
#include "store.h"

#include "test.h"

static uint8_t         mem[FLASH_SIZE], before[FLASH_SIZE];
static enum mx25r_area selected;
static unsigned        erases;
static int             left = -1; /* erases until the power goes; -1: it stays */
static uint32_t        bad;       /* a sector that does not erase; 0: none */
static uint32_t        misread;   /* the next read here goes wrong, once; 0: none */
static bool            misread_data; /* wrong bytes, instead of a read that fails */

enum mx25r_area mx25r_area(enum mx25r_area a) {
    const enum mx25r_area was = selected;
    selected                  = a;
    return was;
}
bool store_port_read(uint32_t addr, uint8_t *dst, size_t n) {
    CHECK(addr < FLASH_SIZE && n <= FLASH_SIZE - addr);
    memcpy(dst, mem + addr, n);
    if (misread != 0 && addr == misread) {
        misread = 0;
        dst[0] ^= 0x10u;
        return misread_data;
    }
    return left != 0;
}
bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    (void)addr, (void)src, (void)n;
    CHECK(false); /* a reset writes nothing here */
    return false;
}
bool store_port_erase(uint32_t addr) {
    CHECK(selected == MX25R_AREA_PROTOCOL && addr % FLASH_SECTOR == 0);
    CHECK(addr >= FLASH_PROTOCOL_BEGIN && addr < FLASH_PROTOCOL_END);
    if (left == 0 || (bad != 0 && addr == bad)) {
        return false;
    }
    left -= left > 0;
    erases++;
    memset(mem + addr, 0xFF, FLASH_SECTOR);
    return true;
}

/* Another protocol's keys in some sectors, and the rest of the flash in use. */
static unsigned fill(void) {
    unsigned n = 0;
    memset(mem, 0x5A, sizeof mem);
    memset(mem + FLASH_PROTOCOL_BEGIN, 0xFF, FLASH_PROTOCOL_END - FLASH_PROTOCOL_BEGIN);
    for (uint32_t s = FLASH_PROTOCOL_BEGIN; s < FLASH_PROTOCOL_END; s += 3u * FLASH_SECTOR, n++) {
        mem[s + (n * 509u) % FLASH_SECTOR] = 0; /* never in the last sector */
    }
    mem[FLASH_PROTOCOL_END - 1u] = 0x7F; /* the last byte of all, in a sector of its own */
    n++;
    memcpy(before, mem, sizeof mem);
    erases = 0;
    left   = -1;
    bad    = 0;
    return n;
}
static bool is_blank(uint32_t from, uint32_t to) {
    for (uint32_t at = from; at < to; at++) {
        if (mem[at] != 0xFFu) {
            return false;
        }
    }
    return true;
}
static bool others_kept(void) {
    return memcmp(mem, before, FLASH_PROTOCOL_BEGIN) == 0
           && memcmp(mem + FLASH_PROTOCOL_END,
                     before + FLASH_PROTOCOL_END,
                     sizeof mem - FLASH_PROTOCOL_END)
                  == 0;
}

/* What the units of the area hold: each is one of these, by a pattern that covers all orders. */
/* TORN: a power cut in an erase left the rest of it. */
enum { BLANK, OWN, OTHER, TORN, KINDS };
#define MARK 0x31534B48u
static unsigned kind_of(unsigned u) {
    return (u + u / KINDS) % KINDS;
}
static void put(unsigned u, unsigned kind) {
    static const uint8_t begin[KINDS][5] = {[OWN]   = {'H', 'K', 'S', '1', 1},
                                            [OTHER] = {'R', 'E', 'C', '1', 1},
                                            [TORN]  = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    uint8_t             *p               = mem + FLASH_PROTOCOL_BEGIN + u * FLASH_SECTOR;
    memset(p, 0xFF, FLASH_SECTOR);
    if (kind != BLANK) {
        memcpy(p, begin[kind], sizeof begin[kind]);
        memset(p + 500, (int)u, 100);
    }
}
static unsigned fill_mixed(void) {
    unsigned n = 0;
    (void)fill();
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
        put(u, kind_of(u));
        n += kind_of(u) >= OTHER;
    }
    memcpy(before, mem, sizeof mem);
    return n;
}
/* This image's units are as they were, the others blank but for bad. */
static bool claimed(void) {
    bool ok = others_kept();
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
        const uint32_t at = FLASH_PROTOCOL_BEGIN + u * FLASH_SECTOR;
        ok                = ok
             && (kind_of(u) == OWN || at == bad ? memcmp(mem + at, before + at, FLASH_SECTOR) == 0
                                                : is_blank(at, at + FLASH_SECTOR));
    }
    return ok;
}
static unsigned claim(unsigned *still) {
    unsigned n = 0;
    *still     = 0;
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
        const enum flash_claim c = flash_unit_claim(BOARD_AREA_PROTOCOL, u, MARK);
        n += c == FLASH_CLAIM_ERASED;
        *still += c == FLASH_CLAIM_FAILED;
    }
    return n;
}
static bool all_own(void) {
    return flash_units_are_own(BOARD_AREA_PROTOCOL, BOARD_PROTOCOL_UNITS, MARK);
}

static void test_claim(void) {
    unsigned       still;
    const unsigned n = fill_mixed();
    CHECK(!all_own());
    CHECK_EQ(claim(&still), n);
    CHECK(still == 0 && claimed() && all_own());
    misread      = FLASH_PROTOCOL_BEGIN;
    misread_data = false;
    CHECK(!all_own()); /* not known is not yes */
    CHECK_EQ(claim(&still), 0); /* the next start finds nothing to do */
    CHECK_EQ(erases, n);
    CHECK_EQ(selected, MX25R_AREA_RECORDS);

    /* The power goes at any erase: the next start ends it. */
    for (int cut = 0; cut < (int)n; cut++) {
        (void)fill_mixed();
        left = cut;
        /* The last one went, but the read that checks it did not answer. */
        CHECK_EQ(claim(&still), cut > 0 ? cut - 1 : 0);
        left = -1;
        CHECK_EQ(claim(&still), (int)n - cut);
        CHECK(still == 0 && claimed());
    }

    /* One that does not erase is said, and tried again at the next start. */
    (void)fill_mixed();
    bad = FLASH_PROTOCOL_BEGIN + 2u * FLASH_SECTOR;
    CHECK_EQ(kind_of(2), OTHER);
    CHECK_EQ(claim(&still), n - 1u);
    CHECK(still == 1 && claimed());
    bad = 0;
    CHECK_EQ(claim(&still), 1);
    CHECK(still == 0 && claimed());

    /* A read that fails or is wrong once costs nothing of this image's own. */
    for (int wrong = 0; wrong < 2; wrong++) {
        for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
            (void)fill_mixed();
            misread      = FLASH_PROTOCOL_BEGIN + u * FLASH_SECTOR;
            misread_data = wrong != 0;
            (void)claim(&still);
            CHECK_EQ(misread, 0);
            (void)claim(&still);
            CHECK(still == 0 && claimed());
        }
    }
}

int main(void) {
    /* All of it goes, nothing else, and blank sectors cost no erase. */
    const unsigned used = fill();
    CHECK(bridge_protocol_storage_erase());
    CHECK(is_blank(FLASH_PROTOCOL_BEGIN, FLASH_PROTOCOL_END) && others_kept());
    CHECK_EQ(erases, used);
    CHECK_EQ(selected, MX25R_AREA_RECORDS); /* the default again */
    CHECK(bridge_protocol_storage_erase());
    CHECK_EQ(erases, used);

    /* Cut at any erase: it is said to have failed, and the next one ends it. */
    for (int cut = 0; cut < (int)used; cut++) {
        (void)fill();
        left = cut;
        CHECK(!bridge_protocol_storage_erase());
        left = -1;
        CHECK(bridge_protocol_storage_erase());
        CHECK(is_blank(FLASH_PROTOCOL_BEGIN, FLASH_PROTOCOL_END) && others_kept());
    }

    /* A sector that does not erase: the rest goes still. */
    (void)fill();
    bad = FLASH_PROTOCOL_BEGIN + 3u * FLASH_SECTOR;
    CHECK(!bridge_protocol_storage_erase());
    CHECK(is_blank(FLASH_PROTOCOL_BEGIN, bad)
          && is_blank(bad + FLASH_SECTOR, FLASH_PROTOCOL_END) && others_kept());
    CHECK_EQ(selected, MX25R_AREA_RECORDS);
    test_claim();
    return TEST_REPORT("test_flash_wipe");
}
