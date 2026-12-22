/* Host stand-in for FreeRTOS.h (#90): just what src/radio_internal.h,
 * src/radio_csl.c and src/server_cfg.c need, so that their tests compile
 * them as they are. Not the kernel's API beyond that. */
#ifndef HOST_SHIM_FREERTOS_H
#define HOST_SHIM_FREERTOS_H

#include <stddef.h>
#include <stdint.h>

typedef long          BaseType_t;
typedef uint32_t      TickType_t;
typedef struct shim_task *TaskHandle_t;

void *pvPortMalloc(size_t n);
void  vPortFree(void *p);

#define pdFALSE ((BaseType_t)0)
#define pdTRUE  ((BaseType_t)1)

#endif
