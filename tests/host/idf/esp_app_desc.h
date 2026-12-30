#pragma once
#include <stdint.h>
#define ESP_APP_DESC_MAGIC_WORD 0xABCD5432u
typedef struct {
    uint32_t magic_word;
    uint8_t  rest[252];
} esp_app_desc_t;
