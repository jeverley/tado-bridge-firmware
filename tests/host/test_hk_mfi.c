/* Host test for src/homekit/hk_mfi.c: the MFi coprocessor's probe and the
 * read-and-sign rule (CLAUDE.md hard rules). The bus is a fake chip that
 * keeps a register pointer, as the coprocessor does
 * (HomeKitADK/HAP/HAPMFiHWAuth+Types.h). */
#include "hk_mfi.h"

#include "test.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* --- The fake chip ------------------------------------------------------------------ */
static struct {
    uint8_t  addr;    /* where it answers; 0: nowhere */
    uint8_t  version; /* register 0x00 */
    unsigned asleep;  /* transfers it leaves unanswered before it wakes */
    bool     hang;    /* the bus hangs */
    uint8_t  ptr;     /* the register pointer */
    unsigned writes, reads, waits, refused;
    uint8_t  last[64];
    size_t   last_len;
    char     log[256];
} fake;

void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fake.log, sizeof fake.log, fmt, ap);
    va_end(ap);
    if (strstr(fake.log, "refused")) {
        fake.refused++;
    }
}

void hk_mfi_bus_init(void) {}

void hk_mfi_port_wait_ms(unsigned ms) {
    (void)ms;
    fake.waits++;
}

static enum hk_mfi_bus answer(uint8_t addr) {
    if (fake.hang) {
        return HK_MFI_BUS_FAIL;
    }
    if (addr != fake.addr) {
        return HK_MFI_BUS_NACK;
    }
    if (fake.asleep) {
        fake.asleep--;
        return HK_MFI_BUS_NACK;
    }
    return HK_MFI_BUS_OK;
}

enum hk_mfi_bus hk_mfi_bus_write(uint8_t addr, const uint8_t *bytes, size_t n) {
    enum hk_mfi_bus r = answer(addr);
    if (r != HK_MFI_BUS_OK) {
        return r;
    }
    CHECK(n >= 1u && n <= sizeof fake.last);
    fake.writes++;
    fake.ptr = bytes[0];
    memcpy(fake.last, bytes, n);
    fake.last_len = n;
    return HK_MFI_BUS_OK;
}

enum hk_mfi_bus hk_mfi_bus_read(uint8_t addr, uint8_t *bytes, size_t n) {
    enum hk_mfi_bus r = answer(addr);
    if (r != HK_MFI_BUS_OK) {
        return r;
    }
    fake.reads++;
    for (size_t i = 0; i < n; i++) {
        bytes[i] = fake.ptr == 0x00u && i == 0 ? fake.version : (uint8_t)(fake.ptr + i);
    }
    return HK_MFI_BUS_OK;
}

static void chip_at(uint8_t addr, uint8_t version) {
    memset(&fake, 0, sizeof fake);
    fake.addr    = addr;
    fake.version = version;
}

/* --- Tests ------------------------------------------------------------------------ */
static void test_probe(void) {
    /* None: both addresses are tried, each for HK_MFI_RETRY_MS, and only the
     * version register's pointer would have been written. */
    chip_at(0, 0);
    CHECK(hk_mfi_probe() == NULL);
    CHECK_EQ(fake.writes, 0u);
    CHECK_EQ(fake.waits, 2u * (HK_MFI_RETRY_MS + 1u));
    CHECK(strstr(fake.log, "no answer at 0x10 or 0x11") != NULL);

    /* At the first address, a 2.0C. */
    chip_at(HK_MFI_ADDR_A, 0x05);
    HAPPlatformMFiHWAuthRef a = hk_mfi_probe();
    CHECK(a != NULL);
    CHECK(fake.writes == 1u && fake.last_len == 1u && fake.last[0] == 0x00u);
    CHECK(strstr(fake.log, "a 2.0C at 0x10") != NULL);

    /* At the second, a 3.0, asleep at first. */
    chip_at(HK_MFI_ADDR_B, 0x07);
    fake.asleep = 5;
    a           = hk_mfi_probe();
    CHECK(a != NULL);
    CHECK(strstr(fake.log, "a 3.0 at 0x11") != NULL);
    /* Its reads go to the address that answered. */
    uint8_t b[4];
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x30, b, 2) == kHAPError_None && b[0] == 0x30);

    /* A version the ADK does not know, or a hung bus: none. */
    chip_at(HK_MFI_ADDR_A, 0x09);
    CHECK(hk_mfi_probe() == NULL);
    CHECK(strstr(fake.log, "unknown version") != NULL);
    chip_at(HK_MFI_ADDR_B, 0x05);
    fake.hang = true;
    CHECK(hk_mfi_probe() == NULL && fake.waits == 0u);
    CHECK(strstr(fake.log, "hung at 0x10") != NULL);
}

/* Only the writes that make a signature reach the chip
 * (HomeKitADK/HAP/HAPMFiHWAuth.c:455-512). */
static void test_writes(void) {
    chip_at(HK_MFI_ADDR_A, 0x05);
    HAPPlatformMFiHWAuthRef a = hk_mfi_probe();
    CHECK(a != NULL);
    unsigned w = fake.writes;

    static const uint8_t len2[]     = {0x20, 0x00, 20};
    static const uint8_t resp2[]    = {0x11, 0x00, 0x80};
    static const uint8_t control[]  = {0x10, 0x01};
    uint8_t              sha1[21]   = {0x21};
    uint8_t              sha256[33] = {0x21};
    CHECK(HAPPlatformMFiHWAuthWrite(a, len2, sizeof len2) == kHAPError_None);
    CHECK(HAPPlatformMFiHWAuthWrite(a, sha1, sizeof sha1) == kHAPError_None);
    CHECK(HAPPlatformMFiHWAuthWrite(a, resp2, sizeof resp2) == kHAPError_None);
    CHECK(HAPPlatformMFiHWAuthWrite(a, sha256, sizeof sha256) == kHAPError_None);
    CHECK(HAPPlatformMFiHWAuthWrite(a, control, sizeof control) == kHAPError_None);
    CHECK_EQ(fake.writes, w + 5u);
    CHECK_EQ(fake.refused, 0u);

    /* Everything else is refused before the bus. */
    static const uint8_t self_test[]  = {0x40, 0x01};
    static const uint8_t other_ctl[]  = {0x10, 0x02};
    static const uint8_t bad_len[]    = {0x20, 0x00, 32};
    static const uint8_t bad_resp[]   = {0x11, 0x01, 0x00};
    static const uint8_t device_id[]  = {0x04, 0x00};
    static const uint8_t error_code[] = {0x05, 0x00};
    static const uint8_t cert[]       = {0x31, 0x00};
    static const uint8_t ptr_only[]   = {0x00};
    uint8_t              short_ch[20] = {0x21};
    uint8_t              long_ch[34]  = {0x21};
    const struct {
        const uint8_t *b;
        size_t         n;
    } refuse[] = {
        {self_test, sizeof self_test},
        {other_ctl, sizeof other_ctl},
        {bad_len, sizeof bad_len},
        {bad_resp, sizeof bad_resp},
        {device_id, sizeof device_id},
        {error_code, sizeof error_code},
        {cert, sizeof cert},
        {ptr_only, sizeof ptr_only},
        {short_ch, sizeof short_ch},
        {long_ch, sizeof long_ch},
        {control, 1},
    };
    for (size_t i = 0; i < sizeof refuse / sizeof refuse[0]; i++) {
        CHECK(HAPPlatformMFiHWAuthWrite(a, refuse[i].b, refuse[i].n) == kHAPError_Unknown);
    }
    CHECK_EQ(fake.writes, w + 5u);
    CHECK_EQ(fake.refused, (unsigned)(sizeof refuse / sizeof refuse[0]));
}

static void test_reads(void) {
    chip_at(HK_MFI_ADDR_A, 0x05);
    HAPPlatformMFiHWAuthRef a = hk_mfi_probe();
    CHECK(a != NULL);
    uint8_t b[HK_MFI_READ_MAX + 1u];
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x31, b, HK_MFI_READ_MAX) == kHAPError_None);
    CHECK(b[0] == 0x31 && b[127] == (uint8_t)(0x31 + 127));
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x31, b, 0) == kHAPError_Unknown);
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x31, b, HK_MFI_READ_MAX + 1u) == kHAPError_Unknown);
    /* While it signs it does not answer; a read waits for it, then gives up. */
    fake.asleep = 20;
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x10, b, 1) == kHAPError_None);
    fake.addr  = 0;
    fake.waits = 0;
    CHECK(HAPPlatformMFiHWAuthRead(a, 0x10, b, 1) == kHAPError_Unknown);
    CHECK_EQ(fake.waits, HK_MFI_RETRY_MS + 1u);
    /* Power is the ADK's bookkeeping only. */
    CHECK(!HAPPlatformMFiHWAuthIsPoweredOn(a));
    CHECK(HAPPlatformMFiHWAuthPowerOn(a) == kHAPError_None && HAPPlatformMFiHWAuthIsPoweredOn(a));
    HAPPlatformMFiHWAuthPowerOff(a);
    CHECK(!HAPPlatformMFiHWAuthIsPoweredOn(a));
}

int main(void) {
    test_probe();
    test_writes();
    test_reads();
    return TEST_REPORT("test_hk_mfi");
}
