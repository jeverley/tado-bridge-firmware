/* Host stand-in for task.h, for heap_4.c (shim_heap/FreeRTOS.h). */
#ifndef HOST_SHIM_HEAP_TASK_H
#define HOST_SHIM_HEAP_TASK_H

#include "FreeRTOS.h"

void       vTaskSuspendAll(void);
BaseType_t xTaskResumeAll(void);
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL()  ((void)0)

#endif
