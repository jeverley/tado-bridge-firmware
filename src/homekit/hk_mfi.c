/* The MFi coprocessor (src/homekit/hk_mfi.h). Hardware independent: the
 * bus is a port. Host test tests/host/test_hk_mfi.c. */
#include "hk_mfi.h"

#include "log.h"

#include <string.h>

/* Registers (HomeKitADK/HAP/HAPMFiHWAuth+Types.h:38-290). */
#define REG_DEVICE_VERSION     0x00u
#define REG_AUTH_CONTROL       0x10u
#define REG_RESPONSE_LENGTH    0x11u
#define REG_CHALLENGE_LENGTH   0x20u
#define REG_CHALLENGE_DATA     0x21u
#define REG_SELF_TEST          0x40u
#define VERSION_2_0C           0x05u
#define VERSION_3_0            0x07u
#define PROC_CONTROL_SIGNATURE 0x01u
#define SHA1_LEN               20u
#define SHA256_LEN             32u
#define RESPONSE_LEN_2_0C      0x80u

/* Whether the self-test command may be written (register 0x40, value 1,
 * "run X.509 certificate and private key tests"). The ADK writes it before
 * it uses a 2.0C chip and does without the chip if the write fails
 * (HAPMFiHWAuth.c:282-301). It starts a check and stores nothing, but the
 * read-and-sign rule (CLAUDE.md) does not list it, so it stays refused
 * until the fork owner decides (docs/homekit.md "MFi coprocessor"). A 3.0
 * chip is not sent it. */
#ifndef HK_MFI_SELF_TEST
#define HK_MFI_SELF_TEST 0
#endif

struct HAPPlatformMFiHWAuth {
    bool    on;
    uint8_t addr;
};
static HAPPlatformMFiHWAuth chip;

/* The only writes the ADK makes to have a signature made
 * (HAPMFiHWAuth.c:455-512), each by its register, length and value. */
static bool write_allowed(const uint8_t *b, size_t n) {
    if (n == 0) {
        return false;
    }
    switch (b[0]) {
        case REG_CHALLENGE_LENGTH: /* 2.0C: the challenge is a SHA-1 */
            return n == 3u && b[1] == 0u && b[2] == SHA1_LEN;
        case REG_CHALLENGE_DATA:
            return n == 1u + SHA1_LEN || n == 1u + SHA256_LEN;
        case REG_RESPONSE_LENGTH: /* 2.0C: 0x80 before a signature is made */
            return n == 3u && b[1] == 0u && b[2] == RESPONSE_LEN_2_0C;
        case REG_AUTH_CONTROL: /* start making the signature */
            return n == 2u && b[1] == PROC_CONTROL_SIGNATURE;
        case REG_SELF_TEST:
            return HK_MFI_SELF_TEST && n == 2u && b[1] == 0x01u;
        default:
            return false;
    }
}

static enum hk_mfi_bus with_retry_write(uint8_t addr, const uint8_t *b, size_t n) {
    enum hk_mfi_bus r = HK_MFI_BUS_NACK;
    for (unsigned t = 0; t <= HK_MFI_RETRY_MS; t++) {
        r = hk_mfi_bus_write(addr, b, n);
        if (r != HK_MFI_BUS_NACK) {
            break;
        }
        hk_mfi_port_wait_ms(1);
    }
    return r;
}

/* The register pointer, then the bytes: two transfers, each tried again
 * while the chip does not answer. */
static enum hk_mfi_bus read_reg(uint8_t addr, uint8_t reg, uint8_t *b, size_t n) {
    enum hk_mfi_bus r = with_retry_write(addr, &reg, 1);
    if (r != HK_MFI_BUS_OK) {
        return r;
    }
    for (unsigned t = 0; t <= HK_MFI_RETRY_MS; t++) {
        r = hk_mfi_bus_read(addr, b, n);
        if (r != HK_MFI_BUS_NACK) {
            break;
        }
        hk_mfi_port_wait_ms(1);
    }
    return r;
}

HAPPlatformMFiHWAuthRef hk_mfi_probe(void) {
    static const uint8_t addrs[2] = {HK_MFI_ADDR_A, HK_MFI_ADDR_B};
    memset(&chip, 0, sizeof chip);
    hk_mfi_bus_init();
    for (unsigned i = 0; i < sizeof addrs; i++) {
        uint8_t         v = 0;
        enum hk_mfi_bus r = read_reg(addrs[i], REG_DEVICE_VERSION, &v, 1);
        if (r == HK_MFI_BUS_FAIL) {
            LOG("homekit: MFi coprocessor: the I2C bus hung at 0x%02x: pairing without it "
                "(Apple Home will call the bridge uncertified)",
                (unsigned)addrs[i]);
            return NULL;
        }
        if (r != HK_MFI_BUS_OK) {
            continue;
        }
        if (v != VERSION_2_0C && v != VERSION_3_0) {
            LOG("homekit: MFi coprocessor: 0x%02x answered with an unknown version: pairing "
                "without it (Apple Home will call the bridge uncertified)",
                (unsigned)addrs[i]);
            return NULL;
        }
        chip.addr = addrs[i];
        LOG("homekit: MFi coprocessor: a %s at 0x%02x on PB6/PB7; pairing uses it",
            v == VERSION_2_0C ? "2.0C" : "3.0",
            (unsigned)chip.addr);
        return &chip;
    }
    LOG("homekit: MFi coprocessor: no answer at 0x%02x or 0x%02x: pairing without it (Apple "
        "Home will call the bridge uncertified)",
        (unsigned)HK_MFI_ADDR_A,
        (unsigned)HK_MFI_ADDR_B);
    return NULL;
}

/* --- HAPPlatformMFiHWAuth (HomeKitADK/PAL/HAPPlatformMFiHWAuth.h) --------------------
 * The chip powers itself down between uses; on and off are the ADK's own
 * bookkeeping, as in its reference driver. */
bool HAPPlatformMFiHWAuthIsPoweredOn(HAPPlatformMFiHWAuthRef a) {
    return a->on;
}

HAPError HAPPlatformMFiHWAuthPowerOn(HAPPlatformMFiHWAuthRef a) {
    a->on = true;
    return kHAPError_None;
}

void HAPPlatformMFiHWAuthPowerOff(HAPPlatformMFiHWAuthRef a) {
    a->on = false;
}

HAPError HAPPlatformMFiHWAuthWrite(HAPPlatformMFiHWAuthRef a, const void *bytes, size_t numBytes) {
    const uint8_t *b = bytes;
    if (numBytes > HK_MFI_WRITE_MAX || !write_allowed(b, numBytes)) {
        LOG("homekit: MFi coprocessor: a write to register 0x%02x (%u bytes) refused: read and "
            "sign only",
            numBytes ? (unsigned)b[0] : 0u,
            (unsigned)numBytes);
        return kHAPError_Unknown;
    }
    return with_retry_write(a->addr, b, numBytes) == HK_MFI_BUS_OK ? kHAPError_None
                                                                   : kHAPError_Unknown;
}

HAPError
HAPPlatformMFiHWAuthRead(HAPPlatformMFiHWAuthRef a, uint8_t reg, void *bytes, size_t numBytes) {
    if (numBytes == 0 || numBytes > HK_MFI_READ_MAX) {
        return kHAPError_Unknown;
    }
    return read_reg(a->addr, reg, bytes, numBytes) == HK_MFI_BUS_OK ? kHAPError_None
                                                                    : kHAPError_Unknown;
}
