/* Host tests for src/network.c: the channel. It is the one in the network's
 * record, whatever channel the image gives a new network; without a record, a new
 * network's; and the transmit gate hears of a channel only while there is a
 * network to send for. The flash record itself: test_store.c. */
#include "network.h"

#include "devlist.h"
#include "link.h"
#include "rng.h"
#include "store.h"
#include "txgate.h"
#include "txrules.h"

#include "test.h"

#include <stdarg.h>

/* --- What it stands on ----------------------------------------------------------- */
static struct store_net  flash; /* the newest valid record */
static uint32_t          flash_seq;
static bool              flash_any, counters_fail, commit_fails, have_own;
static struct txgate_net gate; /* what the gate was told last */
static bool              key_set;

void log_printf(const char *fmt, ...) {
    (void)fmt;
}
const uint8_t *link_own(void) {
    static const uint8_t own[8] = {1, 2, 3, 4, 5, 0xC5, 0x1B, 0};
    return have_own ? own : NULL;
}
void link_set_key(uint16_t pan, const uint8_t key[CCM_KEY_LEN], uint32_t first, uint32_t limit) {
    (void)pan;
    (void)key;
    (void)first;
    (void)limit;
    key_set = true;
}
void link_clear_key(void) {
    key_set = false;
}
uint32_t link_counter(void) {
    return 0;
}
void link_set_counter_limit(uint32_t limit) {
    (void)limit;
}
void txrules_set_net(uint8_t channel, uint16_t pan) {
    gate = (struct txgate_net){.pan = pan, .channel = channel};
}
void txrules_no_net(void) {
    txrules_set_net(TXGATE_NO_CHANNEL, MAC_PAN_NONE);
}
bool store_net_load(struct store_net *out, uint32_t *seq) {
    if (flash_seq == 0) {
        return false;
    }
    *out = flash;
    *seq = flash_seq;
    return true;
}
bool store_net_probe(bool *any) {
    *any = flash_any || flash_seq != 0;
    return true;
}
bool store_net_commit(const struct store_net *n, struct store_net *out, uint32_t *seq) {
    if (commit_fails) {
        return false;
    }
    flash = *out = *n;
    *seq         = ++flash_seq;
    return true;
}
bool store_counter_boot(uint32_t floor, uint32_t *first, uint32_t *limit) {
    *first = floor;
    *limit = floor + 1u;
    return !counters_fail;
}
bool store_counter_extend(uint32_t next, uint32_t *limit) {
    (void)next;
    (void)limit;
    return true;
}
bool store_counter_due(uint32_t next, uint32_t limit) {
    (void)next;
    (void)limit;
    return false;
}
bool store_ctr_highest(uint32_t *max, bool *found) {
    *max   = 0;
    *found = false;
    return true;
}
bool store_factory_reset(void) {
    flash_seq = 0;
    flash_any = false;
    return true;
}
int rng_random(void *ctx, unsigned char *out, size_t n) {
    (void)ctx;
    memset(out, 0x5A, n);
    return 0;
}
void devlist_net_id(uint16_t      pan,
                    uint8_t       channel,
                    const uint8_t key[CCM_KEY_LEN],
                    uint8_t       out[STORE_DEVLIST_ID]) {
    (void)pan;
    (void)channel;
    (void)key;
    memset(out, 0, STORE_DEVLIST_ID);
}
enum devlist_bind_rc devlist_bind(const uint8_t net_id[STORE_DEVLIST_ID]) {
    (void)net_id;
    return DEVLIST_BIND_NONE;
}
void devlist_state(struct devlist_state *s) {
    memset(s, 0, sizeof *s);
}
bool devlist_erase(void) {
    return true;
}

/* --- Tests ------------------------------------------------------------------------ */
static void silent(void) {
    CHECK_EQ(gate.channel, TXGATE_NO_CHANNEL);
    CHECK_EQ(gate.pan, MAC_PAN_NONE);
    CHECK(!key_set);
    CHECK(!network_active());
}

int main(void) {
    uint8_t key[CCM_KEY_LEN];
    have_own = true;
    txrules_no_net();

    /* No network: a new one's channel to listen on, and nothing for the gate. */
    network_boot();
    CHECK(network_absent());
    CHECK_EQ(network_channel(), 26);
    silent();

    /* One that cannot be written. */
    commit_fails = true;
    CHECK(!network_create(key));
    silent();
    CHECK(!network_create(key)); /* not a second time in this boot */
    commit_fails = false;

    /* A new network goes on the channel the radio is on already. */
    network_boot();
    CHECK(network_create(key));
    CHECK_EQ(flash.channel, 26);
    CHECK_EQ(gate.channel, 26);
    CHECK_EQ(gate.pan, MAC_PAN_TADO);
    CHECK_EQ(network_channel(), 26);
    CHECK(network_key(key));
    CHECK(!network_create(key)); /* never over one that is there */

    /* The record decides, not the image. */
    for (uint8_t ch = 10; ch <= 27; ch++) {
        txrules_no_net();
        flash.channel = ch;
        flash.pan_id  = 0x4E43u;
        network_boot();
        CHECK(network_active());
        CHECK_EQ(network_channel(), ch);
        CHECK_EQ(gate.channel, ch);
        CHECK_EQ(gate.pan, 0x4E43u);
        CHECK(network_key(key));
    }

    /* A network that cannot run: the radio listens there, and is silent. */
    flash.channel = 16;
    counters_fail = true;
    key_set       = false;
    txrules_no_net();
    network_boot();
    CHECK_EQ(network_channel(), 16);
    silent();
    CHECK(!network_create(key));
    counters_fail = false;

    /* The factory reset takes the channel from the gate at once. The radio stays
     * where it is until the restart. */
    network_boot();
    CHECK_EQ(gate.channel, 16);
    CHECK(network_factory_reset());
    silent();
    CHECK_EQ(network_channel(), 16);
    CHECK(!network_create(key));

    /* A record that cannot be read: no new network over it. */
    flash_any = true;
    network_boot();
    CHECK(!network_absent());
    CHECK(!network_create(key));
    silent();
    return TEST_REPORT("test_network");
}
