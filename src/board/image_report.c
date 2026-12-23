/* The images on the bridge, for whoever asks (image_report.h). */
#include "image_report.h"

#include "bridge_manage.h"

#include <string.h>

_Static_assert(BRIDGE_IMAGE_ID_LEN == FWIMG_ID_LEN, "the image's id");
_Static_assert(FWUPD_SLOT_CAND == 0u && FWUPD_SLOT_PREV == 1u, "the slots' order");

static bool same_id(const uint8_t a[FWIMG_ID_LEN], const uint8_t b[FWIMG_ID_LEN]) {
    return memcmp(a, b, FWIMG_ID_LEN) == 0;
}

void image_report_from(struct bridge_info      *f,
                       const struct fwupd_info *in,
                       const char              *build,
                       uint8_t                  reset) {
    memset(f, 0, sizeof *f);
    f->known          = in->boot_read && in->slots_read;
    bool run_ok       = !in->testing;
    f->run_ver        = in->run_fw;
    f->run_st         = (uint8_t)(BRIDGE_IMAGE_PRESENT | BRIDGE_IMAGE_ACTIVE
                                  | (run_ok ? BRIDGE_IMAGE_CONFIRMED : 0u));
    uint8_t  st[2]    = {0, 0};
    uint32_t ver[2]   = {0, 0};
    bool     has_boot = in->boot.state != FWIMG_BOOT_NONE; /* else no ids */
    for (unsigned i = 0; i < 2u; i++) {
        const struct fwupd_slot *sl = &in->slot[i];
        if (!sl->valid) {
            continue;
        }
        ver[i] = sl->fw_version;
        st[i]  = BRIDGE_IMAGE_PRESENT;
        bool confirmed =
            (run_ok && same_id(sl->id, in->run_id))
            || (has_boot && same_id(sl->id, in->boot.prev_id))
            || (in->boot.state == FWIMG_BOOT_CONFIRMED && same_id(sl->id, in->boot.cand_id));
        if (confirmed) {
            st[i] |= BRIDGE_IMAGE_CONFIRMED;
        }
        if (in->boot.state == FWIMG_BOOT_PENDING && same_id(sl->id, in->boot.cand_id)) {
            st[i] |= BRIDGE_IMAGE_PENDING;
        }
    }
    f->cand_ver = ver[FWUPD_SLOT_CAND];
    f->cand_st  = st[FWUPD_SLOT_CAND];
    f->prev_ver = ver[FWUPD_SLOT_PREV];
    f->prev_st  = st[FWUPD_SLOT_PREV];
    memcpy(f->run_id, in->run_id, sizeof f->run_id);
    memcpy(f->build, build, BRIDGE_BUILD_LEN);
    f->reset = reset;
}
