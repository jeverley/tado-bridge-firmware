/* What is kept by a device's slot when the slot goes to another device: the
 * device list (src/devlist.c), the radio task's link layer and z/extui
 * (src/link.c, src/extui.c) and the net task's neighbours
 * (bridge/core/members.c), all of them real, over test_link.c's radio. */
#define TEST_REAL_DEVLIST 1
#define main              link_main
#include "devlist.h"
#include "store.h"

#include "test_link.c"
#undef main

#include "board_interface.h"
#include "members.h"
#include "store.h"

/* No flash: the list lives in RAM. */
void devlist_port_area(bool on) {
    (void)on;
}
bool store_port_read(uint32_t addr, uint8_t *dst, size_t n) {
    (void)addr, (void)dst, (void)n;
    return false;
}
bool store_port_program(uint32_t addr, const uint8_t *src, size_t n) {
    (void)addr, (void)src, (void)n;
    return false;
}
bool store_port_erase(uint32_t addr) {
    (void)addr;
    return false;
}
/* As src/board/devices.c. */
bool board_device_get(unsigned slot, struct board_device *out) {
    struct devlist_slot s;
    if (!devlist_slot(slot, &s)) {
        return false;
    }
    memcpy(out->iid, s.iid, 8);
    memcpy(out->serial, s.serial, 8);
    out->removed = s.removed;
    out->gen     = s.gen;
    return true;
}

static struct members nbr;
static uint8_t        f[MAC_FRAME_MAX];
static uint32_t       now_ms = 5000;
static uint8_t        seq    = 1;

static void wire_of(unsigned i, uint8_t w[8]) {
    static const uint8_t base[8] = {0, 0x91, 0x92, 0x93, 0x94, 0xC5, 0x1B, 0x00};
    memcpy(w, base, 8);
    w[0] = (uint8_t)i;
}

/* Device i's message for the server, as both tasks take it. */
static void speaks(unsigned i) {
    static const uint8_t up[] = {0x40, 0x02, 0x55, 0x67, 0xB1, 'x'};
    uint8_t              w[8], ip[16], dg[LOWPAN_FRAME_MAX];
    char                 t[EXTUI_TEXT_MAX];
    wire_of(i, w);
    relay_ipv6_from_wire(w, ip);
    size_t dl = lowpan_build_udp_ll(dg, sizeof dg, w, own, 5683, 5683, up, sizeof up);
    seq++;
    size_t n = mac_build_data(&key, f, MAC_FRAME_MAX, false, seq, own, w, seq, dg, dl);
    CHECK_EQ(link_on_frame(f, n, true, now_us, now_ms), LINK_RX_FORWARDED);
    link_uplink_pop();
    (void)members_heard_neighbour(&nbr, ip, now_ms);
    while (link_extui_log(t, sizeof t)) {
    }
}

static int slot_of(unsigned i) {
    uint8_t w[8], ip[16];
    wire_of(i, w);
    relay_ipv6_from_wire(w, ip);
    return devlist_slot_of(ip);
}

static bool is_ours(unsigned i) {
    uint8_t w[8], ip[16];
    wire_of(i, w);
    relay_ipv6_from_wire(w, ip);
    CHECK_EQ(members_has(ip), devlist_has(ip)); /* both tasks agree */
    return devlist_has(ip);
}

static void owner_removes(unsigned i) {
    uint8_t w[8], ip[16];
    wire_of(i, w);
    relay_ipv6_from_wire(w, ip);
    CHECK(devlist_remove(ip + 8));
}

/* Device i joins over the air up to its d/pair: the list takes it then. */
static void joins(unsigned i) {
    static const uint8_t rs[] = {0x7B, 0x3B, 58, 0x02, 133, 0, 0, 0, 0, 0, 0, 0};
    uint8_t              w[8], rnd[PAIR_RAND_LEN];
    wire_of(i, w);
    for (unsigned k = 0; k < sizeof rnd; k++) {
        rnd[k] = (uint8_t)(k * 7u);
    }
    CHECK(link_pair_open(NULL, v_key.p, rnd, now_ms, PAIR_WINDOW_MS));
    run_ms(&now_ms, 3000);
    seq++;
    beacon_to(w, seq, now_ms);
    seq++;
    size_t n = mac_build_broadcast(&pk, f, sizeof f, false, seq, w, seq, rs, sizeof rs);
    CHECK_EQ(link_on_frame(f, n, true, now_us, now_ms), LINK_RX_PAIRING);
    run_ms(&now_ms, PAIR_DPAIR_DELAY_MS + 500);
    CHECK(slot_of(i) >= 0);
    link_pair_close();
}

static bool is_sent(const uint8_t w[8]) {
    static uint8_t c[RELAY_COAP_MAX];
    size_t         cl = 0;
    return coap_sent(0, w, c, &cl);
}

static bool is_neighbour(unsigned slot) {
    uint8_t iid[8];
    return members_neighbour_get(&nbr, slot, iid);
}

int main(void) {
    struct devlist_boot_info info;
    uint8_t                  id[STORE_DEVLIST_ID], w[8];
    ccm_set_key(&key, v_key.p);
    ccm_set_key(&pk, pair_static_key);
    link_init(own);
    devlist_boot(false, now_ms, &info);
    link_set_key(sim_pan, v_key.p, 500, UINT32_MAX);
    devlist_net_id(sim_pan, 16, v_key.p, id);
    (void)devlist_bind(id);
    devlist_publish();
    members_init(&nbr);

    /* An address without tado's prefix, which src/mac.c never gives, is not listed. */
    static const uint8_t other[8] = {1, 2, 3, 4, 5, 6, 7, 0};
    uint8_t              ip[16];
    relay_ipv6_from_wire(other, ip);
    devlist_heard(ip, true);
    CHECK(!devlist_has(ip) && !members_has(ip));

    for (unsigned i = 0; i < 64u; i++) {
        speaks(i);
        CHECK_EQ(slot_of(i), (int)i);
    }
    CHECK_EQ(members_neighbours(&nbr), 64);

    /* The full list takes no other, and nobody is pushed out. */
    speaks(100);
    CHECK(!is_ours(100));
    for (unsigned i = 0; i < 64u; i++) {
        CHECK(is_ours(i));
    }

    /* Slot 0's device is asked and does not answer; it is removed while the
     * request waits, and another takes the slot. */
    uint32_t reads = extui_stats()->reads;
    run_ms(&now_ms, EXTUI_HEARD_DELAY_MS + 200u);
    CHECK_EQ(extui_stats()->reads, reads + 1u);
    owner_removes(0);
    CHECK(is_ours(0)); /* until its slot is another's */
    uint32_t forgot = extui_stats()->forgotten;
    joins(200);
    CHECK_EQ(slot_of(200), 0);
    CHECK(!is_ours(0) && is_ours(200));
    run_ms(&now_ms, 200);
    CHECK_EQ(extui_stats()->forgotten, forgot + 1u);
    CHECK(!is_neighbour(0));
    CHECK(members_expire(&nbr, 3600000u, now_ms));
    CHECK_EQ(members_neighbours(&nbr), 63);

    /* The old one speaks: relayed, but it is nobody's neighbour, is not read,
     * and does not stand in the new one's place. */
    speaks(0);
    CHECK(!is_ours(0) && !is_neighbour(0));
    CHECK_EQ(members_neighbours(&nbr), 63);

    /* The new one is first heard: it is read as any new device is, though the
     * old one was asked before. Everyone else's reads come in between. */
    speaks(200);
    CHECK(is_neighbour(0));
    CHECK_EQ(members_neighbours(&nbr), 64);
    bool to_new = false, to_old = false;
    uint8_t w0[8];
    wire_of(200, w);
    wire_of(0, w0);
    for (unsigned i = 0; i < 600u && !to_new; i++) {
        n_data_log = 0;
        run_ms(&now_ms, 500);
        to_new = is_sent(w);
        to_old |= is_sent(w0);
    }
    CHECK(to_new);
    CHECK(!to_old);

    /* Twice in a row, with nobody heard between: the generation is back at
     * what it was, and still nothing of the first is taken for the third. */
    speaks(5);
    CHECK(is_neighbour(5));
    for (unsigned k = 0; k < 2u; k++) {
        forgot = extui_stats()->forgotten;
        owner_removes(k == 0 ? 5u : 205u);
        joins(k == 0 ? 205u : 206u);
        CHECK_EQ(slot_of(k == 0 ? 205u : 206u), 5);
        (void)members_expire(&nbr, 36000000u, now_ms); /* the net task's pass */
        CHECK(!is_neighbour(5));
        run_ms(&now_ms, 200);
        if (k == 0) {
            CHECK_EQ(extui_stats()->forgotten, forgot + 1u);
        }
        run_ms(&now_ms, 15000);
    }
    CHECK(is_ours(206) && !is_ours(205) && !is_ours(5));
    return TEST_REPORT(TEST_NAME);
}
