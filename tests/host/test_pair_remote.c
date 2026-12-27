/* Host tests for src/pair_remote.c: a request for the pairing window (#40),
 * from the net task to the radio task: its hand-over, the window's length and
 * the texts of the outcomes. */
#include "pair_remote.h"

#include "pair.h"

#include "test.h"

#include <stdint.h>

static void test_window(void) {
    CHECK_EQ(pair_remote_window_ms(1), 1000);
    CHECK_EQ(pair_remote_window_ms(119), 119000);
    CHECK_EQ(pair_remote_window_ms(120), PAIR_WINDOW_MS);
    CHECK_EQ(pair_remote_window_ms(121), PAIR_WINDOW_MS);
    CHECK_EQ(pair_remote_window_ms(300), PAIR_WINDOW_MS); /* tanoclo's duration */
    CHECK_EQ(pair_remote_window_ms(600), PAIR_WINDOW_MS);
    CHECK_EQ(pair_remote_window_ms(UINT32_MAX), PAIR_WINDOW_MS);
}

static void test_texts(void) {
    for (unsigned rc = 0; rc < BRIDGE_PAIRING_RESULT_COUNT; rc++) {
        const char *t = pair_remote_text((enum bridge_pairing_result)rc);
        CHECK(t && *t && strlen(t) <= 80);
    }
    CHECK(strcmp(pair_remote_text(BRIDGE_PAIRING_RESULT_COUNT), "?") == 0);
}

static void test_handover(void) {
    bool                open;
    uint32_t            wms, secs;
    enum bridge_pairing_result rc;

    /* Empty: nothing to claim, withdraw or collect. */
    CHECK(!pair_remote_pending());
    CHECK(!pair_remote_claim(&open, &wms));
    CHECK(!pair_remote_withdraw());
    CHECK(!pair_remote_result(&rc, &secs));
    pair_remote_finish(BRIDGE_PAIRING_OPENED, 1); /* not claimed: no effect */
    CHECK(!pair_remote_result(&rc, &secs));

    /* Posted, claimed, done, collected. */
    CHECK(pair_remote_post(true, 300000u));
    CHECK(pair_remote_pending());
    CHECK(!pair_remote_post(false, 0)); /* one at a time */
    CHECK(!pair_remote_result(&rc, &secs));
    CHECK(pair_remote_claim(&open, &wms));
    CHECK(open);
    CHECK_EQ(wms, 300000);
    CHECK(!pair_remote_pending());
    CHECK(!pair_remote_claim(&open, &wms)); /* once */
    CHECK(!pair_remote_withdraw());         /* claimed: it runs to its end */
    CHECK(!pair_remote_post(false, 0));
    CHECK(!pair_remote_result(&rc, &secs));
    pair_remote_finish(BRIDGE_PAIRING_OPENED, 300);
    CHECK(!pair_remote_post(false, 0)); /* the outcome is not collected yet */
    CHECK(!pair_remote_claim(&open, &wms));
    CHECK(pair_remote_result(&rc, &secs));
    CHECK_EQ(rc, BRIDGE_PAIRING_OPENED);
    CHECK_EQ(secs, 300);
    CHECK(!pair_remote_result(&rc, &secs)); /* once */

    /* Withdrawn before it was claimed: never runs. */
    CHECK(pair_remote_post(false, 0));
    CHECK(pair_remote_withdraw());
    CHECK(!pair_remote_pending());
    CHECK(!pair_remote_claim(&open, &wms));
    CHECK(!pair_remote_withdraw());
    pair_remote_finish(BRIDGE_PAIRING_CLOSED, 0);
    CHECK(!pair_remote_result(&rc, &secs));

    /* The slot is free again. */
    CHECK(pair_remote_post(false, 0));
    CHECK(pair_remote_claim(&open, &wms));
    CHECK(!open);
    pair_remote_finish(BRIDGE_PAIRING_WAS_CLOSED, 0);
    CHECK(pair_remote_result(&rc, &secs));
    CHECK_EQ(rc, BRIDGE_PAIRING_WAS_CLOSED);
}

int main(void) {
    test_window();
    test_texts();
    test_handover();
    return TEST_REPORT("test_pair_remote");
}
