#pragma once

#include "esp_err.h"

#define DEVICE_INFO_FIELD_COUNT 13U
#define DEVICE_INFO_LINE_SIZE 64U

typedef struct {
    char lines[DEVICE_INFO_FIELD_COUNT][DEVICE_INFO_LINE_SIZE];
} device_info_snapshot_t;

/** Read and format current device information into caller-owned storage.
 *  Call on the application task after service initialization; blocks on sensor
 *  reads and DNS lookup. Individual failures become unavailable field labels.
 *  Serializes through that task with other users of the audio power rail.
 *  NULL returns ESP_ERR_INVALID_ARG. The snapshot contains values, without
 *  navigation controls or display state.
 */
esp_err_t device_info_read(device_info_snapshot_t *snapshot);
