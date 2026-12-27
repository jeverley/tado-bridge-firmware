/* Host stand-in for FreeRTOS.h: what the kernel's heap_4.c and
 * src/heap_borrow.c need, with the sizes of src/FreeRTOSConfig.h. */
#ifndef HOST_SHIM_HEAP_FREERTOS_H
#define HOST_SHIM_HEAP_FREERTOS_H

#include <stddef.h>
#include <stdint.h>

typedef long     BaseType_t;
typedef uint32_t TickType_t;

typedef struct xHeapStats {
    size_t xAvailableHeapSpaceInBytes;
    size_t xSizeOfLargestFreeBlockInBytes;
    size_t xSizeOfSmallestFreeBlockInBytes;
    size_t xNumberOfFreeBlocks;
    size_t xMinimumEverFreeBytesRemaining;
    size_t xNumberOfSuccessfulAllocations;
    size_t xNumberOfSuccessfulFrees;
} HeapStats_t;

void  *pvPortMalloc(size_t n);
void  *pvPortCalloc(size_t num, size_t size);
void   vPortFree(void *p);
void   vPortGetHeapStats(HeapStats_t *stats);
size_t xPortGetFreeHeapSize(void);

#define configSUPPORT_DYNAMIC_ALLOCATION  1
#define configTOTAL_HEAP_SIZE             ((size_t)(32 * 1024))
#define configAPPLICATION_ALLOCATED_HEAP  0
#define configUSE_MALLOC_FAILED_HOOK      1
#define configHEAP_CLEAR_MEMORY_ON_FREE   0
#define configENABLE_HEAP_PROTECTOR       0
#define configASSERT(x)                   \
    do {                                  \
        if (!(x)) {                       \
            __builtin_trap();             \
        }                                 \
    } while (0)

void vApplicationMallocFailedHook(void);

#define PRIVILEGED_FUNCTION
#define PRIVILEGED_DATA
#define portPOINTER_SIZE_TYPE   uintptr_t
#define portBYTE_ALIGNMENT      8
#define portBYTE_ALIGNMENT_MASK 0x0007
#define portMAX_DELAY           ((TickType_t)0xffffffffUL)
#define mtCOVERAGE_TEST_MARKER()
#define traceMALLOC(p, n)
#define traceFREE(p, n)
#define pdFALSE ((BaseType_t)0)
#define pdTRUE  ((BaseType_t)1)

#endif
