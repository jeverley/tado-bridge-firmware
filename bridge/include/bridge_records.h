#ifndef BRIDGE_RECORDS_H
#define BRIDGE_RECORDS_H

/* Records of a local protocol that stay over a restart, such as the apps it is paired with
 * (docs/local-apps.md, A). Only an image built with BRIDGE_RECORDS=1 has them, and only with no
 * server. Small values go in the key-value store instead (bridge.h).
 *
 * The framework's task only, one request at a time. The first call asks and answers
 * BRIDGE_IO_BUSY; the same call at a later pass gives the answer. The flash's task does the work
 * at its next quiet moment: about 0.1 s, and 2 s more while a device is being reached. A request is
 * always asked again until its answer is there, even if nobody wants it any more: the other task
 * uses the memory that it points at until then.
 *
 * Writing replaces a record in one go: after a power cut it is the old one or the new one. The
 * flash is not encrypted. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef BRIDGE_RECORDS
#define BRIDGE_RECORDS 0
#endif

#define BRIDGE_RECORDS_MAX      16u
#define BRIDGE_RECORD_MAX       1024u
#define BRIDGE_RECORD_PARTS_MAX 3u

enum bridge_io { BRIDGE_IO_DONE, BRIDGE_IO_BUSY, BRIDGE_IO_FAILED };

struct bridge_part {
    const void *p;
    size_t      n;
};

/* *n: the record's length once done, 0 if there is none. One longer than max fails. */
enum bridge_io bridge_record_read(unsigned id, void *out, size_t max, size_t *n);
/* The parts one after the other, 1 to BRIDGE_RECORD_MAX bytes in all. After a failure the old
 * record is still there. */
enum bridge_io bridge_record_write(unsigned id, const struct bridge_part *parts, unsigned count);
/* Nothing of it is left in the flash, nor of the one it replaced. After a failure it may still be
 * there. */
enum bridge_io bridge_record_remove(unsigned id);

#endif
