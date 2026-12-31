/* The bridge's network (#37). See network.h, docs/boards/ib01/design.md "Persistent
 * storage (#27)". */
#include "network.h"

#include "devlist.h"
#include "link.h"
#include "log.h"
#include "mac.h"
#include "rng.h"
#include "store.h"
#include "txgate.h"
#include "txrules.h"

#include "mbedtls/platform_util.h"

#include <string.h>

#define RETRY_MS 10000u /* after a failed counter-log write */

static bool     active, failing;
static uint32_t limit, retry_ms;
static uint32_t active_seq; /* seq of the record whose key is set */
static uint8_t  net_channel = TXGATE_NEW_CHANNEL;

/* What the boot found (#19): network_create() runs only on NET_NONE. */
static enum { NET_UNKNOWN, NET_NONE, NET_RECORD } found = NET_UNKNOWN;

bool network_active(void) {
    return active;
}

bool network_absent(void) {
    return found == NET_NONE && !active;
}

uint8_t network_channel(void) {
    return net_channel;
}

/* Reserve counters and set the key of a network read back from flash. */
static bool activate(const struct store_net *n, uint32_t seq) {
    uint32_t first, lim;
    net_channel = n->channel; /* also when the network cannot run: the radio listens there */
    if (!store_counter_boot(n->counter_floor, &first, &lim)) {
        LOG("network: counter reservation not written: no key, nothing sent");
        return false;
    }
    link_set_key(n->pan_id, n->key, first, lim);
    txrules_set_net(n->channel, n->pan_id); /* the transmit gate's (src/txgate.h) */
    limit      = lim;
    active     = true;
    active_seq = seq;
    failing    = false;
    LOG("network: record seq %lu, channel %u, PAN %04x: key set, frame counter %lu, reserved "
        "below %lu",
        (unsigned long)seq,
        n->channel,
        (unsigned)n->pan_id,
        (unsigned long)first,
        (unsigned long)lim);
    /* The device list is this network's from now on (#61, src/devlist.h):
     * the one loaded at boot if it was written for this key, else empty. */
    uint8_t              id[STORE_DEVLIST_ID];
    struct devlist_state st;
    devlist_net_id(n->pan_id, n->channel, n->key, id);
    enum devlist_bind_rc rc = devlist_bind(id);
    devlist_state(&st);
    if (rc == DEVLIST_BIND_LOADED) {
        LOG("devlist: %u devices of this network from the record", st.n);
    } else if (rc == DEVLIST_BIND_OTHER) {
        LOG("devlist: the record is another network's (another key): not used, no devices "
            "listed; the first write replaces it");
    } else if (rc == DEVLIST_BIND_NONE) {
        LOG("devlist: no devices listed for this network yet");
    }
    return true;
}

void network_boot(void) {
    active = false;
    found  = NET_UNKNOWN;
    if (!link_own()) {
        LOG("network: no identity: network record not read");
        return;
    }
    struct store_net n;
    uint32_t         seq = 0;
    bool             any = true;
    if (store_net_load(&n, &seq)) {
        found = NET_RECORD;
        (void)activate(&n, seq);
    } else if (store_net_probe(&any) && !any) {
        found = NET_NONE;
        LOG("network: no network record: no key, nothing sent; a new network would be on channel "
            "%u",
            net_channel);
    } else {
        found = NET_RECORD;
        LOG("network: a network record that is damaged, unreadable or not one the bridge may "
            "run: no key, nothing sent, and no new network over it");
    }
    mbedtls_platform_zeroize(&n, sizeof n);
}

bool network_key(uint8_t key_out[CCM_KEY_LEN]) {
    struct store_net n;
    uint32_t         seq = 0;
    bool ok = active && store_net_load(&n, &seq) && seq == active_seq && n.channel == net_channel;
    if (ok) {
        memcpy(key_out, n.key, CCM_KEY_LEN);
    }
    mbedtls_platform_zeroize(&n, sizeof n);
    return ok;
}

bool network_create(uint8_t key_out[CCM_KEY_LEN]) {
    uint8_t channel = net_channel; /* the one the radio is on */
    if (!link_own()) {
        LOG("network: create refused: no identity");
        return false;
    }
    if (!network_absent()) {
        LOG("network: create refused: a network record exists, or the flash was not read at "
            "boot");
        return false;
    }
    /* From here on, whatever happens, no second create in this boot. */
    found = NET_RECORD;
    /* Counters of an earlier network stay used: start above them. */
    uint32_t max     = 0;
    bool     any_ctr = false; /* unused: max stays 0 on an empty log */
    if (!store_ctr_highest(&max, &any_ctr)) {
        LOG("network: create failed: counter log unreadable");
        return false;
    }
    struct store_net n = {.pan_id = MAC_PAN_TADO, .channel = channel, .counter_floor = max};
    struct store_net got;
    uint32_t         seq = 0;
    if (rng_random(NULL, n.key, sizeof n.key) != 0) {
        mbedtls_platform_zeroize(&n, sizeof n);
        LOG("network: create failed: no random numbers");
        return false;
    }
    /* From here the flash may hold the new record or the old one: run
     * neither until it is read back as a boot would read it. */
    link_clear_key();
    txrules_no_net();
    active  = false;
    bool ok = store_net_commit(&n, &got, &seq);
    mbedtls_platform_zeroize(&n, sizeof n);
    if (!ok) {
        LOG("network: create failed: record not written or not read back: no key until the next "
            "boot");
    } else if ((ok = activate(&got, seq))) {
        if (key_out) {
            memcpy(key_out, got.key, CCM_KEY_LEN); /* the key now in use, as read back */
        }
        LOG("network: created on channel %u", channel);
    }
    mbedtls_platform_zeroize(&got, sizeof got);
    return ok;
}

bool network_service_due(uint32_t now_ms) {
    return active && !(failing && (int32_t)(now_ms - retry_ms) < 0)
           && store_counter_due(link_counter(), limit);
}

void network_service(uint32_t now_ms) {
    if (!network_service_due(now_ms)) {
        return;
    }
    uint32_t lim = limit;
    if (store_counter_extend(link_counter(), &lim)) {
        if (lim != limit) {
            limit = lim;
            link_set_counter_limit(lim);
        }
        failing = false;
        return;
    }
    /* The coordinator stops at the old limit until a write succeeds. */
    failing  = true;
    retry_ms = now_ms + RETRY_MS;
    LOG("network: counter reservation write failed (counter %lu, limit %lu); retry in %u s",
        (unsigned long)link_counter(),
        (unsigned long)limit,
        RETRY_MS / 1000u);
}

bool network_factory_reset(void) {
    link_clear_key(); /* also closes a pairing window */
    txrules_no_net();
    active  = false;
    failing = false;
    found   = NET_RECORD; /* no network_create() until the next boot */
    bool ok = store_factory_reset();
    /* The device list belongs to the network (#61): erased after it. A
     * list that survives a cut here is bound to the old key and never
     * used with a new network (src/devlist.h); it runs even if the
     * network's erase failed, which leaves the list to be learned again. */
    bool dl = devlist_erase();
    return ok && dl;
}
