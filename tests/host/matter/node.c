#include "node.h"
#include "bridge_apps.h"
#include "home.h"

#include "matter_lwip.h"
#include "matter_port.h"

#include "lwip/etharp.h"
#include "lwip/ethip6.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"

#include <string.h>

static uint32_t     node_now;
static uint64_t     random_state;
static struct netif eth;
static bool         more, looked;
char                node_code[BRIDGE_APP_CODE_MAX];

/* 0: whoever uses this has the config page itself. */
#ifndef OWNER_ADDS
#define OWNER_ADDS 1
#endif

/* --- What lwIP and mbedTLS ask for -------------------------------------------- */
u32_t sys_now(void) {
    return node_now;
}

/* The time server of the lease, for which the test has no use. */
void dhcp_set_ntp_servers(u8_t n, const ip4_addr_t *servers);
void dhcp_set_ntp_servers(u8_t n, const ip4_addr_t *servers) {
    (void)n;
    (void)servers;
}

/* splitmix64: the same everywhere, and good for nothing but a test. */
void matter_port_random(void *out, size_t n) {
    uint8_t *p = out;
    for (size_t i = 0; i < n; i++) {
        uint64_t z = random_state += 0x9E3779B97F4A7C15u;
        z          = (z ^ z >> 30) * 0xBF58476D1CE4E5B9u;
        z          = (z ^ z >> 27) * 0x94D049BB133111EBu;
        p[i]       = (uint8_t)(z >> 32);
    }
}

uint32_t rng_u32(void) {
    uint32_t v;
    matter_port_random(&v, sizeof v);
    return v;
}

/* A heap of its own, which counts as heap_4.c does: 8 bytes for each block and
 * rounded up to 8. */
static size_t heap_now, heap_peak;
void         *node_malloc(size_t n);
void          node_free(void *p);

void *tls_calloc(size_t n, size_t size) {
    size_t *p = node_malloc(n * size + 8u);
    if (p == NULL) {
        return NULL;
    }
    memset(p, 0, n * size + 8u);
    *p = (n * size + 8u + 7u) & ~(size_t)7u;
    heap_now += *p;
    heap_peak = heap_now > heap_peak ? heap_now : heap_peak;
    return (uint8_t *)p + 8;
}

void tls_free(void *p) {
    if (p != NULL) {
        size_t *q = (size_t *)(void *)((uint8_t *)p - 8);
        heap_now -= *q;
        node_free(q);
    }
}

size_t node_heap_peak(void) {
    size_t n  = heap_peak;
    heap_peak = heap_now;
    return n;
}

/* --- Storage, slow as flash is: done at the third call -------------------------- */
static struct {
    uint32_t n;
    uint8_t  p[MATTER_RECORD_MAX];
} records[MATTER_APPS + 1u][MATTER_RECORDS];
static unsigned calls;
unsigned        node_writes;

void *node_storage(size_t *n) {
    *n = sizeof records;
    return records;
}

enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n) {
    if (++calls < 3u) {
        return MATTER_IO_BUSY;
    }
    calls = 0;
    if (app > MATTER_APPS || records[app][what].n > max) {
        return MATTER_IO_FAILED;
    }
    *n = records[app][what].n;
    memcpy(out, records[app][what].p, *n);
    return MATTER_IO_DONE;
}

enum matter_io matter_port_write(unsigned                  app,
                                 enum matter_record        what,
                                 const struct matter_part *parts,
                                 unsigned                  n) {
    if (++calls < 3u) {
        return MATTER_IO_BUSY;
    }
    calls    = 0;
    size_t k = 0;
    if (app > MATTER_APPS) {
        return MATTER_IO_FAILED;
    }
    for (unsigned i = 0; i < n; i++) {
        if (k + parts[i].n > MATTER_RECORD_MAX) {
            return MATTER_IO_FAILED;
        }
        memcpy(records[app][what].p + k, parts[i].p, parts[i].n);
        k += parts[i].n;
    }
    records[app][what].n = (uint32_t)k;
    node_writes++;
    return MATTER_IO_DONE;
}

void matter_port_log(const char *what, uint32_t value) {
    node_log(what, value);
}

enum matter_boot matter_port_boot(void) {
    return MATTER_BOOT_POWER;
}

/* --- Ethernet --------------------------------------------------------------------- */
static err_t out(struct netif *nif, struct pbuf *p) {
    (void)nif;
    static uint8_t frame[1600];
    u16_t          n = pbuf_copy_partial(p, frame, sizeof frame, ETH_PAD_SIZE);
    node_out(frame, n);
    return ERR_OK;
}

/* As eth_netif_init() of src/net.c. */
static err_t up(struct netif *nif) {
    static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    nif->name[0]                = 'e';
    nif->name[1]                = 'n';
    nif->hwaddr_len             = 6;
    memcpy(nif->hwaddr, mac, 6);
    nif->mtu    = 1500;
    nif->flags  = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_MLD6;
    nif->output = etharp_output;
    nif->output_ip6 = ethip6_output;
    nif->linkoutput = out;
    return ERR_OK;
}

void node_init(uint32_t now, uint64_t seed) {
    node_now     = now;
    random_state = seed;
    lwip_init();
    netif_add(&eth, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL, up, netif_input);
    netif_set_default(&eth);
    netif_set_up(&eth);
    netif_create_ip6_linklocal_address(&eth, 1);
    netif_set_ip6_autoconfig_enabled(&eth, 1);
    netif_set_link_up(&eth);
    home_reset();
    matter_init(now);
    if (!matter_lwip_init(&eth)) {
        node_log("no room for the ports", 0);
    }
}

void node_step(uint32_t now, const uint8_t *frame, size_t n) {
    node_now = now;
    if (n != 0u) {
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)(n + ETH_PAD_SIZE), PBUF_POOL);
        if (p != NULL) {
            (void)pbuf_take_at(p, frame, (u16_t)n, ETH_PAD_SIZE);
            if (eth.input(p, &eth) != ERR_OK) {
                pbuf_free(p);
            }
        }
    }
    sys_check_timeouts();
    matter_lwip_poll();
    home_run(now);
    more = matter_poll(now);
    /* The owner presses "Add an app" once, if there is none. */
    if (OWNER_ADDS && !looked && matter_is_ready()) {
        looked = matter_apps_count() != 0u || bridge_apps_get()->window_open() == BRIDGE_OK;
    }
    if (OWNER_ADDS && node_code[0] == '\0') {
        (void)bridge_apps_get()->window_get(node_code);
    }
}

uint32_t node_next(uint32_t now) {
    uint32_t a = sys_timeouts_sleeptime(), b = matter_next_ms(now);
    return more ? 0u : a < b ? a : b;
}
