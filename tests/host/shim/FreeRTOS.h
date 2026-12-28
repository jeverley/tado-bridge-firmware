/* Host stand-in for FreeRTOS.h (#90): just what src/radio_internal.h,
 * src/radio_csl.c, src/radio_rx.c, src/server/server_cfg.c and src/server/tls.c need, so that their tests
 * compile them as they are. Not the kernel's API beyond that. */
#ifndef HOST_SHIM_FREERTOS_H
#define HOST_SHIM_FREERTOS_H

#include <stddef.h>
#include <stdint.h>

typedef long          BaseType_t;
typedef uint32_t      TickType_t;
typedef struct shim_task *TaskHandle_t;

void *pvPortMalloc(size_t n);
void  vPortFree(void *p);
size_t xPortGetFreeHeapSize(void);
size_t xPortGetMinimumEverFreeHeapSize(void);

#define configTICK_RATE_HZ ((TickType_t)1000)
#define portTICK_PERIOD_MS ((TickType_t)1)
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms)) /* 1 ms a tick, as src/FreeRTOSConfig.h */

typedef struct {
    BaseType_t xOverflowCount;
    TickType_t xTimeOnEntering;
} TimeOut_t;

typedef struct {
    int unused;
} StaticTask_t;
typedef uint32_t StackType_t;
#define configASSERT(x) ((void)(x))
#define tskIDLE_PRIORITY 0

#define pdFALSE ((BaseType_t)0)
#define pdTRUE  ((BaseType_t)1)
#define portYIELD_FROM_ISR(woken) ((void)(woken))

#endif
