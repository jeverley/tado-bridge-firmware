/* Buffers lent from the FreeRTOS heap. See heap_borrow.h. */
#include "heap_borrow.h"

#include "FreeRTOS.h"
#include "task.h"

void *heap_borrow(size_t n) {
    void *p = NULL;
    /* No other task may allocate between the check and the allocation. */
    vTaskSuspendAll();
    HeapStats_t s;
    vPortGetHeapStats(&s);
    /* A block holds its header and is rounded up to the alignment. */
    size_t block = n + 2u * sizeof(size_t) + portBYTE_ALIGNMENT;
    if (s.xSizeOfLargestFreeBlockInBytes >= block
        && s.xAvailableHeapSpaceInBytes >= block + HEAP_BORROW_KEEP) {
        p = pvPortMalloc(n);
    }
    (void)xTaskResumeAll();
    return p;
}

void heap_give_back(void *p) {
    vPortFree(p);
}
