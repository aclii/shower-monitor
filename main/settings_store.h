#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nvs.h"

/** Compact settings schema. Bump the namespace when changing bit layouts. */
#define SETTINGS_STORE_NAMESPACE "settings_v1"

/** Read a scalar setting. Missing keys return ESP_ERR_NVS_NOT_FOUND.
 *  Initialize NVS first. Output is unspecified on failure.
 */
esp_err_t settings_store_read_u64(const char *key, uint64_t *value);
/** Commit one scalar setting. Identical values do not cause a flash write.
 *  Callers must serialize updates to the same key.
 */
esp_err_t settings_store_write_u64(const char *key, uint64_t value);
/** Read a fixed-size record, rejecting short or oversized payloads.
 *  Initialize NVS first. Output is unspecified on failure.
 */
esp_err_t settings_store_read_blob(const char *namespace_name, const char *key,
                                   void *record, size_t size);
/** Commit one complete record. The caller owns encoding and validation.
 *  Callers must serialize updates to the same key; NVS errors propagate.
 */
esp_err_t settings_store_write_blob(const char *namespace_name, const char *key,
                                    const void *record, size_t size);
