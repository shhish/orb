#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char version[33];
    char build[16];
    char sha256[65];
    uint32_t size;                  /* entire signed .bin, including signature */
    char path[128];                 /* /v1/firmware/<sha256>.bin, not a URL */
} ota_offer_t;

typedef struct {
    const char *ip;                 /* paired IPv4 literal, never offer.url's host */
    uint16_t port;
    const char *token;              /* raw token, without "Bearer " */
    const char *cert_pem;           /* paired PEM: the only TLS trust anchor */
    const char *common_name;        /* required expected certificate name */
} ota_hub_t;

typedef enum {
    OTA_IDLE,
    OTA_DOWNLOADING,
    OTA_VERIFYING,
    OTA_RESTARTING,                 /* wire ota.report state: "ready" */
    OTA_FAILED,
} ota_state_t;

/* Once after NVS init, before starting the link. Arms a 60 s probation deadline
 * for PENDING_VERIFY; failure to arm it reboots immediately to force rollback.
 *
 * boot_check, confirm and ack_outcome require an INTERNAL-RAM task stack because
 * they write flash. PSRAM stacks return ESP_ERR_INVALID_STATE. All APIs are
 * task-context only. No link/UI callbacks run inside this component. */
esp_err_t ota_boot_check(void);

/* Non-blocking: copies offer/pairing into PSRAM and starts a temporary task with
 * an INTERNAL-RAM stack. Borrowed strings may be released as soon as it returns.
 * Requires boot_check success. Rejects overlap, probation, and battery <30%
 * without charging. -1 means unknown/no battery and also requires charging.
 * Power/busy/probation returns INVALID_STATE; allocation failure returns NO_MEM.
 * Caller handles install policy (now/idle/ask) and consent before calling.
 * Success reboots; failure leaves OTA_FAILED and permits another start. */
esp_err_t ota_start(const ota_offer_t *offer, const ota_hub_t *hub,
                    int battery_pct, bool charging);

/* Thread-safe snapshot, percent 0..100. Link polls for ota.report; map restarting
 * to "ready". A 1 s pause in restarting allows a final report before reboot.
 * A very fast download may cross intermediate states between polls. */
ota_state_t ota_state(int *percent);

/* Only after display startup AND an accepted hello. Idempotent once confirmed.
 * Does not consume last_ota. A failed flash confirmation leaves the deadline
 * armed; a subsequent NVS failure can return an error after flash confirmation. */
esp_err_t ota_confirm(void);

/* Peek, do not consume, for hello.last_ota. Buffers need >=33 and >=12 bytes.
 * result: "ok", "rolled_back", "failed". Probation reports "ok" in the hello
 * whose acceptance confirms it. Persisted in NVS namespace orb2_ota.
 * False also means uninitialized, an active transfer, no outcome, or too-small buffers. */
bool ota_last_outcome(char *version, size_t version_size, char *result, size_t result_size);

/* After a hello carrying these exact strings is accepted AND confirm succeeds.
 * Matching the sent outcome avoids clearing a different/newer result.
 * INVALID_STATE during probation/download or for a mismatch; no outcome is OK. */
esp_err_t ota_ack_outcome(const char *version, const char *result);

#ifdef __cplusplus
}
#endif
