/* Host stand-in for task.h (#90): the calls src/radio_csl.c, src/radio_rx.c and
 * src/server/tls.c make. The test program defines those it uses (its virtual clock). */
#ifndef HOST_SHIM_TASK_H
#define HOST_SHIM_TASK_H

#include "FreeRTOS.h"

BaseType_t xTaskNotifyWait(uint32_t clear_on_entry,
                           uint32_t clear_on_exit,
                           uint32_t *bits,
                           TickType_t ticks);
TickType_t xTaskGetTickCount(void);
void vTaskSetTimeOutState(TimeOut_t *t);

typedef enum { eNoAction, eSetBits } eNotifyAction;
TaskHandle_t xTaskCreateStatic(void (*fn)(void *), const char *name, uint32_t words, void *arg,
                               unsigned prio, StackType_t *stack, StaticTask_t *tcb);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
BaseType_t xTaskNotifyGive(TaskHandle_t t);
BaseType_t xTaskNotify(TaskHandle_t t, uint32_t bits, eNotifyAction how);
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t bits, eNotifyAction how, BaseType_t *woken);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
void vTaskDelay(TickType_t ticks);
unsigned long uxTaskGetStackHighWaterMark(TaskHandle_t t);

#define taskENTER_CRITICAL() ((void)0) /* one thread in the tests */
#define taskEXIT_CRITICAL()  ((void)0)

#endif
