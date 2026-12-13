#pragma once
#include <assert.h>
typedef void *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return (void *)1;
}
static inline int xSemaphoreTake(SemaphoreHandle_t mutex, unsigned timeout)
{
    (void)timeout;
    assert(mutex != 0);
    return 1;
}
static inline int xSemaphoreGive(SemaphoreHandle_t mutex)
{
    assert(mutex != 0);
    return 1;
}
