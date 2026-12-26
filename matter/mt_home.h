#ifndef MT_HOME_H
#define MT_HOME_H

/* What mt_home.c, mt_room.c, mt_device.c and mt_water.c share: the parts of the home, by
 * the framework's bridge.h. */

#include "bridge.h"
#include "mt.h"

#define MT_NAME_MAX 32u /* an app's most, without an end */

/* The target of a room's schedule at this time, 0.01 C. */
#define MT_NO_PLAN INT16_MIN
extern int16_t                          mt_plans[MT_ROOMS]; /* as last looked at */
int16_t                                 mt_planned(const struct bridge_zone *z);
static inline const struct bridge_zone *mt_room_at(unsigned spot) {
    return bridge_zone_slot_get(spot - MT_ROOMS_AT);
}
/* A report that waited for the flash asks again whether the spot still has its room. */
bool mt_room_is_there(unsigned spot);

/* mt_week.c: the schedule of a room, or of the hot water, the framework's zone 0. */
#define MT_ATOMIC    0xFEu /* the command that begins and ends the writing of one */
#define MT_SCHEDULES 0x51u /* the attribute that has it */
bool           mt_week_is_there(uint8_t zone);
enum mt_status mt_week(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
enum mt_status mt_week_write(const struct mt_ask *a, const struct mt_reader *v);
enum mt_status mt_week_do(struct mt_command *c, uint8_t command);
void           mt_week_poll(void);
/* mt_water.c: the hot water. A relay has no target, and 55 C is what the config page gives it. */
#define MT_WATER_C100 5500
void mt_water_poll(void);
void mt_water_gone(void);
/* Its mode is that of the schedule, also in a boost that goes back to it. */
bool           mt_water_follows(void);
enum mt_status mt_water_resume(void);
/* The least and the most that it can be set to, 0.01 C. */
void mt_water_limits(int16_t *least, int16_t *most);
/* It has reported its battery, or that it is low. */
bool mt_battery_is_known(const struct bridge_device *d);

extern const struct mt_cluster mt_room[], mt_device[], mt_water[];
extern const uint8_t           mt_room_n, mt_device_n, mt_water_n;

/* The clusters that they have in common, as lines of those tables. */
extern const uint16_t mt_parts_a[4], mt_identify_a[2], mt_humidity_a[3];
extern const uint8_t  mt_identify_c[1];
enum mt_status        mt_identify(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
enum mt_status mt_identify_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v);
enum mt_status mt_identify_do(struct mt_command *c, uint8_t command);
enum mt_status mt_about(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
enum mt_status mt_about_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v);
enum mt_status mt_humidity(const struct mt_ask *a, uint16_t id, int tag, unsigned i);

/* mt_group.c: the groups that a room or the hot water is in. */
extern const uint16_t mt_groups_a[1];
extern const uint8_t  mt_groups_c[6], mt_groups_g[4];
enum mt_status        mt_groups_read(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
enum mt_status        mt_groups_do(struct mt_command *c, uint8_t command);
#define MT_IN_GROUPS \
    {0x0004,         \
     0,              \
     4,              \
     MT_OPERATE,     \
     mt_groups_a,    \
     mt_groups_c,    \
     mt_groups_g,    \
     1,              \
     6,              \
     4,              \
     mt_groups_read, \
     mt_groups_do,   \
     NULL}

#define MT_HOME_FIRST                                                                           \
    MT_ONLY_READ(0x001D, 2, 0, mt_parts_a, mt_descriptor), {                                    \
        0x0003, 0, 4, MT_MANAGE, mt_identify_a, mt_identify_c, NULL, MT_N(mt_identify_a), 1, 0, \
            mt_identify, mt_identify_do, mt_identify_write                                      \
    }
/* Whether it can be reached, and a text that is only this one's. */
#define MT_ABOUT_REST   0x11 | MT_TELLS(MT_C_ABOUT), 0x12
#define MT_ABOUT(a, wr) {0x0039, 0, 4, 0, a, NULL, NULL, MT_N(a), 0, 0, mt_about, NULL, wr}
#define MT_HUMIDITY     MT_ONLY_READ(0x0405, 3, 0, mt_humidity_a, mt_humidity)

#endif
