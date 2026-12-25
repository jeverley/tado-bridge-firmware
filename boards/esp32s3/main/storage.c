/* The framework's storage (bridge/include/board_interface.h): the partition
 * "bridge", the record's units first, then the schedules' and a local
 * protocol's. */
#include "board_interface.h"

#include "esp_log.h"
#include "esp_partition.h"

#define UNITS (BOARD_RECORD_UNITS + BOARD_SCHEDULES_UNITS + BOARD_PROTOCOL_UNITS)

static const struct {
    uint32_t begin, units;
} areas[] = {
    [BOARD_AREA_RECORD]    = {0, BOARD_RECORD_UNITS},
    [BOARD_AREA_SCHEDULES] = {BOARD_RECORD_UNITS, BOARD_SCHEDULES_UNITS},
    [BOARD_AREA_PROTOCOL]  = {BOARD_RECORD_UNITS + BOARD_SCHEDULES_UNITS, BOARD_PROTOCOL_UNITS},
};

static const esp_partition_t *partition(void) {
    static const esp_partition_t *p;
    if (p == NULL) {
        p = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "bridge");
        if (p == NULL || p->size != UNITS * BOARD_FLASH_UNIT || p->erase_size != BOARD_FLASH_UNIT
            || p->encrypted) {
            ESP_LOGE("bridge", "no usable partition \"bridge\": nothing is kept (partitions.csv)");
            p = NULL;
        }
    }
    return p;
}

static bool inside(enum board_area a, uint32_t off, size_t n) {
    const uint32_t size = areas[a].units * BOARD_FLASH_UNIT;
    return partition() != NULL && off <= size && n <= size - off;
}

static uint32_t at(enum board_area a, uint32_t off) {
    return areas[a].begin * BOARD_FLASH_UNIT + off;
}

/* ESP-IDF's driver takes care of this for each call. */
void board_flash_open(enum board_area a) {
    (void)a;
}
void board_flash_close(enum board_area a) {
    (void)a;
}

/* No updates on this board yet, so no image is on trial. */
bool board_image_is_confirmed(void) {
    return true;
}

bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    return inside(a, off, n) && esp_partition_read(partition(), at(a, off), dst, n) == ESP_OK;
}

bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    return inside(a, off, n) && n <= BOARD_FLASH_XFER
           && esp_partition_write(partition(), at(a, off), src, n) == ESP_OK;
}

bool board_flash_erase(enum board_area a, unsigned unit) {
    return unit < areas[a].units && partition() != NULL
           && esp_partition_erase_range(
                  partition(), at(a, unit * BOARD_FLASH_UNIT), BOARD_FLASH_UNIT)
                  == ESP_OK;
}
