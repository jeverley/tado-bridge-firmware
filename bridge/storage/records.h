#ifndef RECORDS_H
#define RECORDS_H

/* The flash's side of a local protocol's records (bridge/include/bridge_records.h). The flash
 * belongs to one task, so the framework's task posts the one job there is and looks again at a
 * later pass, as with the schedules (storage/schedule_store.h). */

#include "bridge_records.h"

/* Also tells Matter's units from another protocol's (storage/flash_wipe.h), so a second protocol
 * with records needs one of its own. */
#define RECORDS_MAGIC   0x31434552u /* "REC1" */
#define RECORDS_VERSION 1u

/* How many there are. Every request is told "not yet" until records_open(). */
unsigned records_boot(bool flash_ok);
void     records_open(void);
bool     records_is_due(void);
/* At a quiet moment. True if it erased a sector. */
bool records_run(void);
/* A reset: every record goes, whatever was asked for, and the bridge restarts next. False if one
 * could not be erased. */
bool records_erase(void);

#endif
