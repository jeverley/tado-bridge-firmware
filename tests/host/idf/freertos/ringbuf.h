#pragma once
#include "freertos/FreeRTOS.h"
#include <stddef.h>
typedef void *RingbufHandle_t;
#define RINGBUF_TYPE_NOSPLIT 0
RingbufHandle_t xRingbufferCreate(size_t n, int type);
BaseType_t      xRingbufferSend(RingbufHandle_t h, const void *p, size_t n, TickType_t wait);
void           *xRingbufferReceive(RingbufHandle_t h, size_t *n, TickType_t wait);
void            vRingbufferReturnItem(RingbufHandle_t h, void *p);
