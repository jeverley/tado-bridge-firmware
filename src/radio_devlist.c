/* Radio task, the device list record (#61, src/devlist.h). Part of the radio
 * task (src/radio.c); the state it shares, src/radio_internal.h. */
#include "radio_internal.h"

#include "devlist.h"
#include "link.h"
#include "log.h"

#include <stdbool.h>
#include <stdint.h>

/* The device list record (#61): loaded at boot, bound to the network by
 * network_boot() (src/network.c logs which), written at a quiet moment
 * when a device is listed that the flash does not hold yet
 * (src/devlist.h). A write is one sector erase and one record program, as
 * a network record's (#22: the receiver is served throughout, the
 * coordinator held). Only counts are logged: the addresses are in every
 * frame on the air, and the server knows them, but a count is enough to
 * follow the record. */
void devlist_flash_boot(bool flash_ok, uint32_t now_ms) {
    struct devlist_boot_info i;
    devlist_boot(flash_ok, now_ms, &i);
    if (!i.flash) {
        LOG("devlist: flash not ready: no device list; devices become ours by their uplinks");
    } else if (i.found) {
        LOG("devlist: record seq %lu: %u devices", (unsigned long)i.seq, i.n);
    } else {
        LOG("devlist: no device list record at 0x10A000/0x10B000: devices become ours by their "
            "uplinks until it is written");
    }
}

void devlist_flash_publish(uint32_t now_ms) {
    devlist_publish();
    /* This task is the list's only writer: every read succeeds here. */
    unsigned n = devlist_count();
    for (unsigned k = 0; k < n; k++) {
        uint8_t iid[8];
        if (devlist_entry(k, iid)) {
            link_member_add(iid, now_ms);
        }
    }
    struct devlist_state s;
    devlist_state(&s);
    LOG("devlist: %u devices of our network at boot (max %u)%s",
        s.n,
        STORE_DEVLIST_MAX,
        s.bound ? "" : "; no network active: nothing is added");
}

void devlist_flash_run(uint32_t now_ms, bool pairing) {
    unsigned            n   = 0;
    uint32_t            seq = 0;
    enum devlist_run_rc rc  = devlist_run(now_ms, pairing, &n, &seq);
    if (rc == DEVLIST_RUN_WRITTEN) {
        LOG("devlist: record seq %lu written: %u devices", (unsigned long)seq, n);
    } else if (rc == DEVLIST_RUN_FAILED) {
        LOG("devlist: record write FAILED (%u devices); retry in %u s", n, DEVLIST_GAP_MS / 1000u);
    }
}

void devlist_flash_minute(void) {
    static uint32_t      told;
    struct devlist_state s;
    devlist_state(&s);
    if (s.refused != told) {
        LOG("devlist: FULL (%u devices): %lu uplinks or pairings since the boot from devices not "
            "listed",
            s.n,
            (unsigned long)s.refused);
        told = s.refused;
    }
}
