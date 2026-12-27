#pragma once
#define ESP_ERROR_CHECK(x) ((void)(x))
int esp_task_wdt_add(void *task);
int esp_task_wdt_reset(void);
