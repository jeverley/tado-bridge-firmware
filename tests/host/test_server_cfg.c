/* Host tests for src/server/server_cfg.c in a tanoclo image: the server record's
 * block on the heap lives from the boot to server_cfg_ca_done(), and no
 * path keeps it longer. The record itself is tested in test_server_rec.c. */
#include "server/server_cfg.h"

#include "FreeRTOS.h"
#include "log.h"
#include "store.h"
#include "test.h"

#include <stdlib.h>

/* --- Fakes ------------------------------------------------------------------ */
static int blocks; /* on the heap now */
static int loads;
void      *pvPortMalloc(size_t n) {
    blocks++;
    return malloc(n); /* so that a use after vPortFree() fails the test (ASan) */
}
void vPortFree(void *p) {
    blocks -= p != NULL;
    free(p);
}
void log_printf(const char *fmt, ...) {
    (void)fmt;
}
static enum store_srv_result result;
enum store_srv_result        store_srv_load(struct store_srv *out, uint32_t *seq) {
    loads++;
    memset(out, 0, sizeof *out);
    if (result == STORE_SRV_OK) {
        *seq        = 7;
        out->port   = 9443;
        out->ca_len = 200;
        strcpy(out->host, "record.example");
        memset(out->ca, 0x30, out->ca_len);
    }
    return result;
}

/* --- Tests ------------------------------------------------------------------- */
static void test_record(void) {
    const uint8_t *der = NULL;
    size_t         len = 0;
    result             = STORE_SRV_OK;
    server_cfg_boot(true);
    CHECK_EQ(server_cfg_src(), SERVER_CFG_RECORD);
    CHECK_EQ(blocks, 1);
    CHECK(server_cfg_ca_der(&der, &len));
    CHECK_EQ(len, 200);
    CHECK_EQ(der[0], 0x30);
    CHECK_EQ(der[199], 0x30);

    /* Done with it: the block is gone, the host and port stay. */
    server_cfg_ca_done();
    CHECK_EQ(blocks, 0);
    CHECK(strcmp(server_cfg_host(), "record.example") == 0);
    CHECK_EQ(server_cfg_port(), 9443);
    CHECK_EQ(server_cfg_src(), SERVER_CFG_RECORD);

    /* Asked again it is still the record's, and empty: the caller must not
     * take the CA built in for this server. */
    CHECK(server_cfg_ca_der(&der, &len));
    CHECK(der == NULL);
    CHECK_EQ(len, 0);
    server_cfg_ca_done();
    CHECK_EQ(blocks, 0);
}

/* No usable record: nothing stays on the heap after the boot. */
static void test_none(bool flash, enum store_srv_result r, enum server_cfg_src want) {
    const uint8_t *der;
    size_t         len;
    result = r;
    server_cfg_boot(flash);
    CHECK_EQ(server_cfg_src(), want);
    CHECK_EQ(blocks, 0);
    CHECK(!server_cfg_ca_der(&der, &len));
    CHECK(strcmp(server_cfg_host(), "build.example") == 0);
    CHECK_EQ(server_cfg_port(), 8443);
    server_cfg_ca_done(); /* the session calls it either way */
    CHECK_EQ(blocks, 0);
}

int main(void) {
    CHECK_EQ(server_cfg_src(), SERVER_CFG_PENDING);
    test_none(true, STORE_SRV_NONE, SERVER_CFG_BUILD);
    test_none(true, STORE_SRV_BAD, SERVER_CFG_NONE);
    CHECK_EQ(loads, 2);
    test_none(false, STORE_SRV_OK, SERVER_CFG_NONE);
    CHECK_EQ(loads, 2); /* the flash is not touched */
    test_record();
    return TEST_REPORT("test_server_cfg");
}
