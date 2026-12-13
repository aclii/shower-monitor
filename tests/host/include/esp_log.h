#pragma once
#include <stdio.h>
/* Type-check and consume all log arguments without emitting output. */
#define ESP_LOGW(tag, ...)                                                     \
    do {                                                                       \
        (void)(tag);                                                           \
        if (0)                                                                 \
            fprintf(stderr, __VA_ARGS__);                                      \
    } while (0)
#define ESP_LOGI ESP_LOGW
#define ESP_LOGE ESP_LOGW
