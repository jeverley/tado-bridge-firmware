#pragma once
#include <stdio.h>
#define ESP_LOGI(tag, ...) (void)snprintf(NULL, 0, __VA_ARGS__)
#define ESP_LOGE(tag, ...) (void)snprintf(NULL, 0, __VA_ARGS__)
