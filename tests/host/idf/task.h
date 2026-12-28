#pragma once
#include "FreeRTOS.h"
void       vTaskDelay(TickType_t ticks);
BaseType_t xTaskCreatePinnedToCore(void (*f)(void *), const char *name, uint32_t stack, void *arg, unsigned priority,
                                   void *handle, int core);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
#define pdMS_TO_TICKS(ms) (ms)
