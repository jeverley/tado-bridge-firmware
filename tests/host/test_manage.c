/* Host test for bridge/core/manage.c: two callers at once, for the pairing
 * window and for an update. Each gets its own outcome and nobody else's,
 * whoever asks, leaves or falls silent. The board is a model with room for one
 * request and one block, as src/pair_remote.c and src/fwupd_task.c have. */
#include "board_interface.h"
#include "bridge_manage.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

/* --- The board ------------------------------------------------------------------------ */
static struct {
    enum { EMPTY, POSTED, CLAIMED, DONE } state;
    bool     open;
    uint32_t secs, asked;
} radio;
bool board_pairing_request(bool open, uint32_t secs) {
    if (radio.state != EMPTY) {
        return false;
    }
    radio.state = POSTED;
    radio.open  = open;
    radio.secs  = secs;
    radio.asked++;
    return true;
}
bool board_pairing_withdraw(void) {
    if (radio.state != POSTED) {
        return false;
    }
    radio.state = EMPTY;
    return true;
}
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    if (radio.state != DONE) {
        return false;
    }
    radio.state = EMPTY;
    *rc         = radio.open ? BRIDGE_PAIRING_OPENED : BRIDGE_PAIRING_CLOSED;
    *secs       = radio.secs;
    return true;
}
bool board_pairing_is_open(void) {
    return false;
}

static struct {
    bool                      busy, done;
    unsigned                  blocks, cancels;
    uint32_t                  num;
    enum bridge_update_result rc;
} flash;
bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    (void)more;
    (void)data;
    (void)signed_in;
    if (flash.busy || len > BRIDGE_UPDATE_BLOCK) {
        return false;
    }
    flash.busy = true;
    flash.num  = num;
    flash.blocks++;
    return true;
}
bool board_update_is_busy(void) {
    return flash.busy;
}
bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    if (!flash.done) {
        return false;
    }
    flash.busy = flash.done = false;
    *rc                     = flash.rc;
    if (cap) {
        snprintf(why, cap, "block %u", (unsigned)flash.num);
    }
    return true;
}
void board_update_cancel(void) {
    flash.cancels++;
}
size_t board_update_status_get(char *out, size_t cap) {
    return (size_t)snprintf(out, cap, "idle");
}
void board_info_get(struct bridge_info *out) {
    memset(out, 0, sizeof *out);
}
void board_restart(void) {}

static void fresh(void) {
    /* What a caller of the case before left behind. */
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    radio.state = EMPTY;
    uint32_t t  = bridge_pairing_request(true, 1);
    if (!t) {
        radio.state = DONE;
        t           = bridge_pairing_request(true, 1);
    }
    CHECK(t && bridge_pairing_withdraw(t) && !bridge_pairing_result_take(t, &rc, &secs));
    memset(&radio, 0, sizeof radio);
    memset(&flash, 0, sizeof flash);
}

/* --- Pairing window --------------------------------------------------------------------- */
static void test_pairing_two(void) {
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    fresh();
    const uint32_t a = bridge_pairing_request(true, 60);
    CHECK(a != 0);
    CHECK_EQ(bridge_pairing_request(false, 0), 0); /* the first to ask is served */
    CHECK_EQ(radio.asked, 1);
    CHECK(!bridge_pairing_withdraw(a + 1u) && !bridge_pairing_withdraw(0));
    CHECK_EQ(radio.state, POSTED);
    radio.state = CLAIMED;
    CHECK(!bridge_pairing_withdraw(a));
    CHECK_EQ(bridge_pairing_request(false, 0), 0);
    radio.state = DONE;
    /* The second asks before the first has collected: both are served. */
    const uint32_t b = bridge_pairing_request(false, 0);
    CHECK(b != 0 && b != a);
    CHECK(!bridge_pairing_withdraw(a)); /* not b's */
    CHECK(!bridge_pairing_result_take(b, &rc, &secs));
    CHECK(!bridge_pairing_result_take(0, &rc, &secs));
    radio.state = DONE;
    CHECK(bridge_pairing_result_take(a, &rc, &secs));
    CHECK(rc == BRIDGE_PAIRING_OPENED && secs == 60);
    CHECK(!bridge_pairing_result_take(a, &rc, &secs)); /* once */
    CHECK(bridge_pairing_result_take(b, &rc, &secs));
    CHECK(rc == BRIDGE_PAIRING_CLOSED && secs == 0);
    CHECK(!bridge_pairing_result_take(b, &rc, &secs));
}

/* One that never comes back for its outcome holds nobody up. */
static void test_pairing_left(void) {
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    fresh();
    for (unsigned i = 0; i < 5u; i++) {
        CHECK(bridge_pairing_request(true, 1u + i) != 0);
        radio.state = DONE;
    }
    const uint32_t t = bridge_pairing_request(true, 9);
    CHECK(bridge_pairing_withdraw(t));
    CHECK(!bridge_pairing_withdraw(t));
    CHECK(!bridge_pairing_result_take(t, &rc, &secs));
    CHECK_EQ(radio.state, EMPTY);
}

/* --- Updates ------------------------------------------------------------------------------- */
static bool block(uint32_t t, uint32_t now, uint32_t num) {
    static const uint8_t data[BRIDGE_UPDATE_BLOCK];
    return bridge_update_block(t, now, num, true, data, sizeof data, true);
}
static void stored(enum bridge_update_result rc) {
    CHECK(flash.busy);
    flash.rc   = rc;
    flash.done = true;
}

static void test_update_two(void) {
    enum bridge_update_result rc;
    char                      why[16];
    fresh();
    uint32_t       now = 0u - 5000u; /* the clock starts again on the way */
    const uint32_t a   = bridge_update_begin(now);
    CHECK(a && bridge_update_is_held(a) && !bridge_update_is_held(0));
    CHECK_EQ(bridge_update_begin(now), 0);
    CHECK(!block(a + 1u, now, 0) && !block(0, now, 0));
    CHECK(block(a, now, 0));
    CHECK(!block(a, now, 1)); /* one at a time */
    CHECK(!bridge_update_result_take(a, &rc, why, sizeof why));
    stored(BRIDGE_UPDATE_CONTINUE);
    CHECK(!bridge_update_result_take(a + 1u, &rc, why, sizeof why));
    bridge_update_cancel(a + 1u); /* not its turn */
    CHECK_EQ(flash.cancels, 0);
    CHECK(bridge_update_is_busy()); /* asking does not lose a's outcome */
    CHECK_EQ(bridge_update_begin(now), 0);
    CHECK(bridge_update_result_take(a, &rc, why, sizeof why));
    CHECK(rc == BRIDGE_UPDATE_CONTINUE && strcmp(why, "block 0") == 0);
    CHECK(!bridge_update_result_take(a, &rc, why, sizeof why));
    /* Each block keeps the turn, silence loses it, but only to another. */
    now += BRIDGE_UPDATE_SILENT_MS - 1u;
    CHECK_EQ(bridge_update_begin(now), 0);
    CHECK(block(a, now, 1));
    stored(BRIDGE_UPDATE_CONTINUE);
    CHECK(bridge_update_result_take(a, &rc, why, sizeof why));
    now += BRIDGE_UPDATE_SILENT_MS - 1u;
    CHECK_EQ(bridge_update_begin(now), 0);
    now++;
    CHECK(bridge_update_is_held(a));
    const uint32_t b = bridge_update_begin(now);
    CHECK(b && b != a && !bridge_update_is_held(a));
    CHECK_EQ(flash.cancels, 1); /* what a had sent is dropped */
    CHECK(!block(a, now, 2));
    bridge_update_cancel(a);
    CHECK_EQ(flash.cancels, 1);
    CHECK(block(b, now, 0));
    /* The turn ends with the image. */
    stored(BRIDGE_UPDATE_DONE);
    CHECK(bridge_update_result_take(b, &rc, why, sizeof why) && rc == BRIDGE_UPDATE_DONE);
    CHECK(!bridge_update_is_held(b));
    const uint32_t c = bridge_update_begin(now);
    CHECK(c != 0);
    bridge_update_cancel(c);
    CHECK_EQ(flash.cancels, 2);
    /* Nobody's turn: no ticket is nobody's ticket. */
    CHECK(!bridge_update_is_held(0) && !block(0, now, 0));
    bridge_update_cancel(0);
    CHECK_EQ(flash.cancels, 2);
}

/* A sender leaves while its block is in work: the next one has to wait for
 * the flash, and never sees that block's outcome. */
static void test_update_left(void) {
    enum bridge_update_result rc;
    char                      why[16];
    fresh();
    const uint32_t a = bridge_update_begin(0);
    CHECK(block(a, 0, 7));
    /* However long the flash takes, it is not the sender's silence. */
    CHECK_EQ(bridge_update_begin(10u * BRIDGE_UPDATE_SILENT_MS), 0);
    bridge_update_cancel(a);
    const uint32_t b = bridge_update_begin(1);
    CHECK(b != 0);
    CHECK(bridge_update_is_busy() && !block(b, 1, 0));
    stored(BRIDGE_UPDATE_FAILED);
    CHECK(!bridge_update_result_take(a, &rc, why, sizeof why));
    CHECK(!bridge_update_result_take(b, &rc, why, sizeof why));
    CHECK(block(b, 2, 0));
    CHECK(!bridge_update_result_take(b, &rc, why, sizeof why));
    stored(BRIDGE_UPDATE_CONTINUE);
    CHECK(bridge_update_result_take(b, &rc, why, sizeof why));
    CHECK(rc == BRIDGE_UPDATE_CONTINUE && strcmp(why, "block 0") == 0);
    bridge_update_cancel(b);
}

/* A sender that leaves without a word, its last outcome not collected. */
static void test_update_silent(void) {
    enum bridge_update_result rc;
    char                      why[16];
    fresh();
    const uint32_t a = bridge_update_begin(0);
    CHECK(block(a, 0, 3));
    stored(BRIDGE_UPDATE_CONTINUE);
    CHECK_EQ(bridge_update_begin(BRIDGE_UPDATE_SILENT_MS - 1u), 0);
    CHECK(flash.done); /* still a's to collect */
    const uint32_t b = bridge_update_begin(BRIDGE_UPDATE_SILENT_MS);
    CHECK(b != 0 && !bridge_update_is_held(a));
    CHECK_EQ(flash.cancels, 1);
    CHECK(!bridge_update_result_take(a, &rc, why, sizeof why));
    CHECK(!bridge_update_result_take(b, &rc, why, sizeof why));
    CHECK(block(b, BRIDGE_UPDATE_SILENT_MS, 0));
    bridge_update_cancel(b);
}

/* A caller can tell an outcome that is lost from one still to come. */
static void test_pairing_known(void) {
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    fresh();
    CHECK_EQ(bridge_pairing_request(true, 0), 0); /* open for no time */
    CHECK_EQ(radio.asked, 0);
    const uint32_t a = bridge_pairing_request(true, 60);
    CHECK(bridge_pairing_is_known(a) && !bridge_pairing_is_known(0));
    radio.state = DONE;
    const uint32_t b = bridge_pairing_request(true, 30);
    CHECK(bridge_pairing_is_known(a) && bridge_pairing_is_known(b));
    radio.state = DONE;
    const uint32_t c = bridge_pairing_request(false, 0);
    CHECK(c && !bridge_pairing_is_known(a) && bridge_pairing_is_known(b));
    CHECK(!bridge_pairing_result_take(a, &rc, &secs) && !bridge_pairing_withdraw(a));
    CHECK(bridge_pairing_result_take(b, &rc, &secs) && secs == 30);
    CHECK(!bridge_pairing_is_known(b));
    CHECK(bridge_pairing_withdraw(c) && !bridge_pairing_is_known(c));
}

/* Two callers at random against a record of what each is owed. */
static void test_random(void) {
    fresh();
    uint32_t want[2] = {0}, tick[2] = {0}, served = 0;
    srand(4);
    for (unsigned n = 0; n < 200000u; n++) {
        const unsigned             i = (unsigned)rand() % 2u;
        enum bridge_pairing_result rc;
        uint32_t                   secs = 0;
        if (rand() % 3 == 0 && radio.state == POSTED) {
            radio.state = CLAIMED;
        } else if (rand() % 3 == 0 && radio.state == CLAIMED) {
            radio.state = DONE;
        }
        if (!tick[i]) {
            want[i] = 1u + (uint32_t)rand() % 1000000u;
            tick[i] = bridge_pairing_request(true, want[i]);
            CHECK(!tick[i] || tick[i] != tick[!i]);
        } else if (rand() % 8 == 0 && bridge_pairing_withdraw(tick[i])) {
            tick[i] = 0;
        } else if (bridge_pairing_result_take(tick[i], &rc, &secs)) {
            CHECK(rc == BRIDGE_PAIRING_OPENED && secs == want[i]);
            tick[i] = 0;
            served++;
        }
    }
    CHECK(served > 10000u);
}

int main(void) {
    test_pairing_two();
    test_pairing_left();
    test_update_two();
    test_update_left();
    test_update_silent();
    test_pairing_known();
    test_random();
    return TEST_REPORT("test_manage");
}
