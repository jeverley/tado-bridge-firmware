/* Host tests for the accessory setup information in src/homekit/hk_pal.c:
 * the salt and verifier are kept in the store alone, and what the ADK is
 * given always goes with the setup code. Over the real store
 * (bridge/storage/kvs.c) and the real SRP. */
#include "FreeRTOS.h"
#include <stdlib.h>
TickType_t xTaskGetTickCount(void); /* not in the shim */
#include "homekit/hk_pal.c"

#include "board_interface.h"
#include "storage/kvs.h"

#include "test.h"

/* The board's pause before a long step (src/homekit/hap_crypto_port.h). */
void hap_crypto_port_pause(void) {}
void hap_crypto_port_breathe(void) {}

/* --- Fakes ------------------------------------------------------------------ */
static uint8_t seed;
void           rng_bytes(void *out, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ((uint8_t *)out)[i] = (uint8_t)(seed = (uint8_t)(seed * 5u + 77u));
    }
}
TickType_t xTaskGetTickCount(void) {
    return 1000u;
}
void log_printf(const char *fmt, ...) {
    (void)fmt;
}
void fw_panic(const char *what, const char *file, int line) {
    printf("panic: %s at %s:%d\n", what, file, line);
    exit(1);
}
/* mbedTLS allocates through these (src/tado_mbedtls_config.h). */
void *tls_calloc(size_t n, size_t size) {
    return calloc(n, size);
}
void tls_free(void *p) {
    free(p);
}
/* No flash: the store lives in RAM. */
void board_flash_open(enum board_area a) {
    (void)a;
}
void board_flash_close(enum board_area a) {
    (void)a;
}
bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    (void)a, (void)off, (void)dst, (void)n;
    return false;
}
bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    (void)a, (void)off, (void)src, (void)n;
    return false;
}
bool board_flash_erase(enum board_area a, unsigned unit) {
    (void)a, (void)unit;
    return false;
}
void board_lock(void) {}
void board_unlock(void) {}

/* --- Tests ------------------------------------------------------------------- */
/* The verifier is the one of this code with this salt. */
static bool fits_code(const HAPSetupInfo *info) {
    static const uint8_t user[] = "Pair-Setup";
    uint8_t              v[SRP_VERIFIER_BYTES];
    HAP_srp_verifier(v,
                     info->salt,
                     user,
                     sizeof user - 1u,
                     (const uint8_t *)hk_pal_setup_code()->stringValue,
                     sizeof hk_pal_setup_code()->stringValue - 1u);
    return memcmp(v, info->verifier, sizeof v) == 0;
}

/* All that HomeKit keeps at once, each with its header of 4: 16 pairings, the setup information, the
 * hash of what it shows and the accessory's configuration. */
_Static_assert(16u * (70u + 4u) + (sizeof(HAPSetupInfo) + 4u) + (sizeof(HAPSetupCode) + 4u)
                       + (sizeof(HAPSetupID) + 4u) + 8u + 75u
                   <= KVS_PROTOCOL_ARENA,
               "it fits (bridge/storage/kvs.h)");

int main(void) {
    struct kvs_boot_info bi[KVS_STORES];
    kvs_boot(false, bi);

    /* The first start makes a code; what the ADK gets fits it, each time. */
    HAPPlatformAccessorySetupRef s    = hk_pal_setup_boot();
    HAPSetupCode                 code = *hk_pal_setup_code();
    HAPSetupInfo                 a, b;
    HAPPlatformAccessorySetupLoadSetupInfo(s, &a);
    HAPPlatformAccessorySetupLoadSetupInfo(s, &b);
    CHECK(fits_code(&a));
    CHECK(memcmp(&a, &b, sizeof a) == 0);

    /* A restart keeps the code, its salt and its verifier. */
    memset(&setup, 0, sizeof setup);
    s = hk_pal_setup_boot();
    CHECK(memcmp(hk_pal_setup_code(), &code, sizeof code) == 0);
    HAPPlatformAccessorySetupLoadSetupInfo(s, &b);
    CHECK(memcmp(&a, &b, sizeof a) == 0);

    /* Gone from the store, or never stored: a new pair for the same code. */
    CHECK(bridge_kvs_remove(DOMAIN_SETUP, KEY_INFO, 1000u));
    HAPPlatformAccessorySetupLoadSetupInfo(s, &b);
    CHECK(memcmp(&a, &b, sizeof a) != 0);
    CHECK(fits_code(&b));

    /* A start without it makes a new code, as before. */
    s = hk_pal_setup_boot();
    CHECK(memcmp(hk_pal_setup_code(), &code, sizeof code) != 0);
    HAPPlatformAccessorySetupLoadSetupInfo(s, &b);
    CHECK(fits_code(&b));
    return TEST_REPORT("test_hk_setup");
}
