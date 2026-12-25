/* The apps on the config page (bridge_apps.h): the page's own window with its
 * code, the list, and removing one. The page asks between two passes of the
 * stack, which may be in the middle of a message then. So what it asks for
 * counts and shows at once, and the next pass does it before anything else. */
#include "bridge_apps.h"
#include "mt.h"

#include <string.h>

#define WINDOW_S 900u

static enum { NOTHING, WANT_OPEN, WANT_SHUT } want;
static uint8_t removed; /* a bit for each app */
static char    code[MATTER_CODE_MAX];
/* The last one that was removed from each place. While its record cannot be erased
 * it is in the list again, as it would be an app again after a restart. */
static struct {
    uint8_t id;
    char    name[sizeof mt_apps[0].label];
} gone[MT_APPS];
_Static_assert(MT_APPS <= 8u && MT_APPS <= BRIDGE_APPS_MAX, "a bit and a place for each");
_Static_assert(MATTER_CODE_MAX + 2u <= BRIDGE_APP_CODE_MAX, "with its dashes");
_Static_assert(sizeof mt_apps[0].label <= BRIDGE_APP_NAME_MAX, "the whole name");

/* One that is still pairing, or is about to go, is not in the list. */
static bool is_listed(uint8_t app) {
    return mt_apps[app].index != 0u && app != mt_failsafe.app && !mt_app_is_leaving(app)
           && (removed >> app & 1u) == 0u;
}

static uint32_t window_get(char out[BRIDGE_APP_CODE_MAX]) {
    out[0] = '\0';
    if (want == WANT_OPEN) {
        return WINDOW_S;
    }
    uint32_t left = want == WANT_SHUT ? 0u : mt_window_left();
    if (left != 0u && matter_window_is_open()) {
        /* As the apps show it: 1234-567-8901. */
        memcpy(out, code, 4);
        out[4] = '-';
        memcpy(out + 5, code + 4, 3);
        out[8] = '-';
        memcpy(out + 9, code + 7, 5);
    }
    return (left + 999u) / 1000u;
}

/* Not while an app pairs in its time, or one that is there adds something. */
static bool may_open(void) {
    return !mt_failsafe.armed || (mt_window_is_overstayed() && mt_window_may_stop(MT_NO_APP));
}

static enum bridge_rc window_open(void) {
    if (!mt_ready || !may_open()) {
        return BRIDGE_BUSY; /* just started, or an app is pairing */
    }
    unsigned used = 0;
    for (uint8_t i = 0; i < MT_APPS; i++) {
        used += (mt_apps[i].index != 0u && (removed >> i & 1u) == 0u) || mt_keep_is_stuck(i);
    }
    if (used == MT_APPS) {
        return BRIDGE_FULL;
    }
    want = WANT_OPEN;
    return BRIDGE_OK;
}

static void window_close(void) {
    if (want == WANT_OPEN || mt_window_left() != 0u || mt_window_is_overstayed()) {
        want = WANT_SHUT;
    }
}

static bool get(unsigned i, struct bridge_app *out) {
    for (uint8_t app = 0; app < MT_APPS; app++) {
        if (is_listed(app) && i-- == 0u) {
            out->id = mt_apps[app].index;
            memcpy(out->name, mt_apps[app].label, sizeof mt_apps[app].label);
            return true;
        }
        if (mt_keep_is_stuck(app) && gone[app].id != 0u && i-- == 0u) {
            out->id = gone[app].id;
            memcpy(out->name, gone[app].name, sizeof gone[app].name);
            return true;
        }
    }
    return false;
}

static enum bridge_rc remove_app(uint16_t id) {
    for (uint8_t app = 0; app < MT_APPS; app++) {
        if (is_listed(app) && mt_apps[app].index == id) {
            removed |= (uint8_t)(1u << app);
            return BRIDGE_OK;
        }
        if (mt_keep_is_stuck(app) && gone[app].id != 0u && gone[app].id == id) {
            mt_keep_forget(app); /* tried again at once */
            return BRIDGE_OK;
        }
    }
    return BRIDGE_NO_APP;
}

void mt_page_start(void) {
    static const struct bridge_apps us = {
        "Matter", window_get, window_open, window_close, get, remove_app};
    bridge_apps_set(&us);
}

bool mt_page_is_waiting(void) {
    return removed != 0u || want != NOTHING;
}

/* Whoever pairs or connects at this moment has its message dealt with first, as an
 * answer that is half put together has a place taken. That does nothing to the
 * home. */
void mt_page_poll(void) {
    if (mt_rx.exch != NULL && mt_rx.exch == mt_shake.exch) {
        return;
    }
    for (uint8_t app = 0; removed != 0u; app++) {
        if ((removed >> app & 1u) == 0u) {
            continue;
        }
        removed &= (uint8_t)~(1u << app);
        gone[app].id = mt_apps[app].index;
        memcpy(gone[app].name, mt_apps[app].label, sizeof gone[app].name);
        mt_app_remove(app);
        matter_port_log("an app was removed on the config page, apps", matter_apps_count());
    }
    if (want == WANT_SHUT) {
        mt_window_stop(MT_NO_APP);
    } else if (want == WANT_OPEN && may_open()) {
        /* The owner goes before an app that lets another one in. */
        mt_window_stop(MT_NO_APP);
        (void)matter_window_open(mt_now, WINDOW_S, code, NULL);
    }
    want = NOTHING;
}
