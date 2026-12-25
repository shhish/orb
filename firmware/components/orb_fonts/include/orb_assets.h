#pragma once

#include "esp_err.h"
#include "esp_partition.h"
#include "orb_assets_format.h"

/* Uses the running signed app's SBv2 key (or eFuse trust if enabled). Never burns fuses.
 * image_size=0 discovers the bounded size from the signed header. A successful
 * install transaction may seed the next boot's pack/app/key verification stamp. */
esp_err_t orb_assets_verify_partition(const esp_partition_t *partition, size_t image_size,
                                      orb_assets_info_t *info);

/* Boot reuses a matching verification stamp; changed identity or read/decode
 * faults require full verification. Secure boot with unencrypted flash always
 * verifies the body. Invalid assets use built-in rescue fonts. */
esp_err_t orb_assets_init(void);
uint32_t orb_assets_version(void); /* 0 when unavailable or during an update */

/* Serialize font reads against a single-slot erase/write. Loaded PSRAM fonts remain
 * valid; new loads use the rescue face until the next boot verifies new contents.
 * Every successful begin must be paired with end, including failed downloads. */
esp_err_t orb_assets_begin_update(void);
void orb_assets_end_update(void);

/* Font port only: serialized, signature-checked payload copy. */
bool orb_assets_read_payload(uint32_t offset, void *dst, size_t size);
/* Revoke persistent trust after a flash read, decode checksum or malformed
 * record failure. No whole-pack crypto runs on the draw/read failure path. */
void orb_assets_read_failed(void);

/* Boot-only signed sound-section copy, charged to the resident Sound owner.
 * A PSRAM copy remains valid across a single-slot OTA assets update. */
esp_err_t orb_assets_copy_sounds(void **data, size_t *size);
/* Matching release for failed palette validation; no flash or NVS access. */
void orb_assets_free_sounds(void *data);
