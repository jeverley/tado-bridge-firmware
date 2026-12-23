#ifndef IMAGE_REPORT_H
#define IMAGE_REPORT_H

#include "fwupd.h"

#include <stdint.h>

struct bridge_images; /* bridge/include/bridge_manage.h */
/* The fw/state fields from the update task's status (src/fwupd.h), the
 * build id (BRIDGE_BUILD_LEN characters) and the reset code
 * (watchdog_stock_reset_code()). Our status bits [I]:
 *   running (0x003b): image and active always; confirmed unless it is the
 *     candidate under test (boot state TESTING; no boot state, or any other,
 *     counts as confirmed): 14 confirmed, 6 under test.
 *   a slot (0x0036, 0x003c): 0 without a valid header; else image, plus
 *     confirmed if its image is the running one and that is confirmed, or
 *     the boot state's previous image (it ran, not under test, when it was
 *     saved), or its candidate in state CONFIRMED; plus pending if it is the
 *     candidate of boot state PENDING (installed at the next boot). Never
 *     active: a slot holds a copy, the image runs from internal flash (stock
 *     reported 10 for both its slots, one of them its running image's
 *     source, capture A [V]). */
void image_report_from(struct bridge_images    *f,
                       const struct fwupd_info *in,
                       const char              *build,
                       uint8_t                  reset);

#endif
