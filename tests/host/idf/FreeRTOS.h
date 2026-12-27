#pragma once
#include <assert.h>
#include <stdint.h>
typedef int      BaseType_t;
typedef uint32_t TickType_t;
#define configMAX_PRIORITIES 25
#define configASSERT         assert
#define pdPASS               1
#define pdTRUE               1
typedef void *TaskHandle_t;
