#pragma once
#include <stddef.h>
#include <stdint.h>
typedef unsigned nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
#define ESP_ERR_NVS_NOT_FOUND ESP_ERR_NOT_FOUND
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *dst, size_t *bytes);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *src, size_t bytes);
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key);
esp_err_t nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);
