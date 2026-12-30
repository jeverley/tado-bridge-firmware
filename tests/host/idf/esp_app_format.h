#pragma once
#include <stdint.h>
#define ESP_IMAGE_HEADER_MAGIC 0xE9
typedef struct {
    uint8_t b[24];
} esp_image_header_t;
typedef struct {
    uint8_t b[8];
} esp_image_segment_header_t;
