#pragma once

#include "freertos/FreeRTOS.h"

#define pdMS_TO_TICKS(ms) (ms)
void vTaskDelay(unsigned ticks);
TickType_t xTaskGetTickCount(void);
