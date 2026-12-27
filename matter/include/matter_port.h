#ifndef MATTER_PORT_H
#define MATTER_PORT_H

/* What the Matter stack needs from the board that runs it. mbedTLS 3.6 is the
 * other thing it needs. */

#include "matter.h"

/* From MATTER_PORT_MDNS if that is the destination's port or `mdns`, else from
 * MATTER_PORT. A datagram that cannot be sent is lost, as on any network. */
void matter_port_send(const struct matter_addr *to, bool mdns, const void *data, size_t n);

/* Always random, or never returns. */
void matter_port_random(void *out, size_t n);

/* The interface's hardware address, and its IPv6 addresses that are in use:
 * false once there are no more. */
void matter_port_mac(uint8_t mac[6]);
bool matter_port_address(unsigned i, uint8_t ip[16]);

/* matter_group_address() gives others than before. */
void matter_port_groups_changed(void);

/* One line for the log. Never a key, a code or a name of the home. */
void matter_port_log(const char *what, uint32_t value);

/* Why it started, by the numbers of the standard. */
enum matter_boot {
    MATTER_BOOT_UNKNOWN,
    MATTER_BOOT_POWER,
    MATTER_BOOT_BROWNOUT, /* the supply dropped for a moment */
    MATTER_BOOT_WATCHDOG = 4,
    MATTER_BOOT_SOFTWARE = 6,
};
enum matter_boot matter_port_boot(void);

/* What each app leaves, in records that stay over a restart. Writing replaces
 * a record in one go: after a power cut it is the old one or the new one.
 * MATTER_IO_BUSY: not yet, call again with the same arguments. The memory
 * stays as it is until then, and nothing else is asked for in between. Place
 * MATTER_APPS has one record, MATTER_RECORD_APP, which is of no app. */
#define MATTER_APPS 5u
enum matter_io { MATTER_IO_DONE, MATTER_IO_BUSY, MATTER_IO_FAILED };
enum matter_record {
    MATTER_RECORD_APP,   /* who it is and what it may do; without it there is no app */
    MATTER_RECORD_ROOT,  /* the app's root certificate */
    MATTER_RECORD_CREDS, /* the bridge's certificates and key for the app */
    MATTER_RECORDS
};
#define MATTER_RECORD_MAX 1024u
/* *n: in, the room; out, the record's length, 0 if there is none. */
enum matter_io
matter_port_read(unsigned app, enum matter_record what, void *out, size_t max, size_t *n);
/* The parts one after the other; none of them removes the record. */
struct matter_part {
    const void *p;
    size_t      n;
};
/* `n` is at most this. */
#define MATTER_PARTS_MAX 3u
enum matter_io matter_port_write(unsigned                  app,
                                 enum matter_record        what,
                                 const struct matter_part *parts,
                                 unsigned                  n);

#endif
