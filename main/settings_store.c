#include "settings_store.h"

#include "nvs.h"

esp_err_t settings_store_read_u64(const char *key, uint64_t *value)
{
    if (key == NULL || value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t storage;
    esp_err_t err = nvs_open(SETTINGS_STORE_NAMESPACE, NVS_READONLY, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_u64(storage, key, value);
    nvs_close(storage);
    return err;
}

esp_err_t settings_store_write_u64(const char *key, uint64_t value)
{
    if (key == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t storage;
    esp_err_t err = nvs_open(SETTINGS_STORE_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    uint64_t previous;
    const esp_err_t read_err = nvs_get_u64(storage, key, &previous);
    if (read_err == ESP_OK && previous == value) {
        err = nvs_commit(storage);
        nvs_close(storage);
        return err;
    }
    if (read_err != ESP_OK && read_err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(storage);
        return read_err;
    }
    err = nvs_set_u64(storage, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

esp_err_t settings_store_read_blob(const char *namespace_name, const char *key,
                                   void *record, size_t size)
{
    if (namespace_name == NULL || key == NULL || record == NULL || size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t storage;
    esp_err_t err = nvs_open(namespace_name, NVS_READONLY, &storage);
    if (err != ESP_OK) {
        return err;
    }
    size_t actual_size = 0;
    err = nvs_get_blob(storage, key, NULL, &actual_size);
    if (err == ESP_OK && actual_size != size) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK) {
        err = nvs_get_blob(storage, key, record, &actual_size);
        if (err == ESP_OK && actual_size != size) {
            err = ESP_ERR_INVALID_SIZE;
        }
    }
    nvs_close(storage);
    return err;
}

esp_err_t settings_store_write_blob(const char *namespace_name, const char *key,
                                    const void *record, size_t size)
{
    if (namespace_name == NULL || key == NULL || record == NULL || size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t storage;
    esp_err_t err = nvs_open(namespace_name, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(storage, key, record, size);
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}
