/* The server the session connects to (#93). See server_cfg.h. */
#include "server_cfg.h"

#include "log.h"
#include "server_mode.h"
#include "store.h"

#include "FreeRTOS.h"
#include "lwip/opt.h"

#include <string.h>

#ifndef NET_SERVER_HOST
#error "NET_SERVER_HOST not defined (cmake/CMakeLists.txt)"
#endif
#ifndef NET_SERVER_PORT
#error "NET_SERVER_PORT not defined (cmake/CMakeLists.txt)"
#endif

/* lwIP refuses to look up a name of DNS_MAX_NAME_LENGTH characters or more
 * (vendor/lwip/src/core/dns.c dns_gethostbyname_addrtype()), so a record's
 * host must stay below it; a build value is checked by its own lookup. */
_Static_assert(STORE_SRV_HOST_MAX < DNS_MAX_NAME_LENGTH, "a record's host can be looked up");
_Static_assert(NET_SERVER_PORT > 0 && NET_SERVER_PORT <= 65535, "build port");

#if !SERVER_MODE_TADO && !SERVER_MODE_NONE
/* What the record says and is kept: the host and port, used at every lookup
 * and connection. The whole record is in a block of the heap from
 * server_cfg_boot() to server_cfg_ca_done(), as its CA (up to 1.5 KB) is
 * needed once. Not in a tado image or one with no server, which never read
 * the record. */
static char              rec_host[STORE_SRV_HOST_FIELD];
static uint16_t          rec_port;
static struct store_srv *rec;
#endif
/* Written by the radio task after the record (release), read by any task
 * (acquire), so a reader that sees SERVER_CFG_RECORD sees all of it. */
static enum server_cfg_src src = SERVER_CFG_PENDING;

void server_cfg_boot(bool flash_ok) {
    enum server_cfg_src s = SERVER_CFG_NONE;
#if SERVER_MODE_TADO
    (void)flash_ok;
    s = SERVER_CFG_BUILD;
    LOG("server: tado mode: %s:%u and tado's root CA fixed by the build; server record not read",
        NET_SERVER_HOST,
        (unsigned)NET_SERVER_PORT);
#elif SERVER_MODE_NONE
    (void)flash_ok;
#else
    uint32_t seq = 0;
    if (!flash_ok) {
        LOG("server: flash not usable: server record not read: no server session");
    } else {
        rec = pvPortMalloc(sizeof *rec); /* never NULL: a shortage panics (src/hooks.c) */
        switch (store_srv_load(rec, &seq)) {
            case STORE_SRV_OK:
                s = SERVER_CFG_RECORD;
                memcpy(rec_host, rec->host, sizeof rec_host);
                rec_port = rec->port;
                LOG("server: record seq %lu: %s:%u, CA %u bytes (DER)",
                    (unsigned long)seq,
                    rec_host,
                    (unsigned)rec_port,
                    (unsigned)rec->ca_len);
                break;
            case STORE_SRV_NONE:
                s = SERVER_CFG_BUILD;
                LOG("server: no server record at 0x10C000/0x10D000 (provision it with "
                    "tools/server/provision.sh): build values %s:%u, CA from the build if any",
                    NET_SERVER_HOST,
                    (unsigned)NET_SERVER_PORT);
                break;
            case STORE_SRV_BAD:
            default:
                LOG("server: server record at 0x10C000/0x10D000 damaged, of an unknown version or "
                    "refused: no server session (provision it again with "
                    "tools/server/provision.sh, or erase it to use the build values)");
                break;
        }
        if (s != SERVER_CFG_RECORD) {
            server_cfg_ca_done(); /* nothing to use in it */
        }
    }
#endif
    __atomic_store_n(&src, s, __ATOMIC_RELEASE);
}

enum server_cfg_src server_cfg_src(void) {
    return __atomic_load_n(&src, __ATOMIC_ACQUIRE);
}

#if SERVER_MODE_TADO || SERVER_MODE_NONE
const char *server_cfg_host(void) {
    return NET_SERVER_HOST;
}

uint16_t server_cfg_port(void) {
    return (uint16_t)NET_SERVER_PORT;
}

bool server_cfg_ca_der(const uint8_t **der, size_t *len) {
    (void)der;
    (void)len;
    return false;
}

void server_cfg_ca_done(void) {}
#else
const char *server_cfg_host(void) {
    return server_cfg_src() == SERVER_CFG_RECORD ? rec_host : NET_SERVER_HOST;
}

uint16_t server_cfg_port(void) {
    return server_cfg_src() == SERVER_CFG_RECORD ? rec_port : (uint16_t)NET_SERVER_PORT;
}

bool server_cfg_ca_der(const uint8_t **der, size_t *len) {
    if (server_cfg_src() != SERVER_CFG_RECORD) {
        return false;
    }
    /* After server_cfg_ca_done() nothing, which does not parse: never the CA
     * built in for the record's server. */
    *der = rec ? rec->ca : NULL;
    *len = rec ? rec->ca_len : 0u;
    return true;
}

void server_cfg_ca_done(void) {
    vPortFree(rec); /* NULL: nothing to do */
    rec = NULL;
}
#endif
