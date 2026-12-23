/* The framework's storage (bridge/include/board_interface.h): the partition
 * "bridge", the record's units first and then the schedules'. */
#include "board_interface.h"

#include "esp_log.h"
#include "esp_partition.h"

#define UNITS (BOARD_RECORD_UNITS + BOARD_SCHEDULES_UNITS)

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

static unsigned units(enum board_area a) {
    return a == BOARD_AREA_RECORD ? BOARD_RECORD_UNITS : BOARD_SCHEDULES_UNITS;
}

static bool inside(enum board_area a, uint32_t off, size_t n) {
    const uint32_t size = units(a) * BOARD_FLASH_UNIT;
    return partition() != NULL && off <= size && n <= size - off;
}

static uint32_t at(enum board_area a, uint32_t off) {
    return (a == BOARD_AREA_RECORD ? 0u : BOARD_RECORD_UNITS * BOARD_FLASH_UNIT) + off;
}

/* ESP-IDF's driver takes care of this for each call. */
void board_flash_open(enum board_area a) {
    (void)a;
}
void board_flash_close(enum board_area a) {
    (void)a;
}

bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    return inside(a, off, n) && esp_partition_read(partition(), at(a, off), dst, n) == ESP_OK;
}

bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    return inside(a, off, n) && n <= BOARD_FLASH_XFER
           && esp_partition_write(partition(), at(a, off), src, n) == ESP_OK;
}

bool board_flash_erase(enum board_area a, unsigned unit) {
    return unit < units(a) && partition() != NULL
           && esp_partition_erase_range(
                  partition(), at(a, unit * BOARD_FLASH_UNIT), BOARD_FLASH_UNIT)
                  == ESP_OK;
}
