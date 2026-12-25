/* App-only OTA: the link owns install policy and wire reports; this component
 * owns the flash transaction and the outcome waiting for an accepted hello. */
#include "ota.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_ota_ops.h"
#include "esp_secure_boot.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE || !CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT || \
    !CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME || !CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT
#error "ota requires app rollback and RSA signed-on-update without Secure Boot"
#endif

static const char *TAG = "ota";

#define CHUNK 4096
/* TLS and the RSA verification paths retain the old component's stack budgets.
 * These are temporary dynamic tasks: IDF's pvPortMalloc uses INTERNAL|8BIT,
 * independent of the generic malloc/PSRAM policy. Idle reclaims them on delete. */
#define DOWNLOAD_STACK 8192
#define ROLLBACK_STACK 6144
#define PROBATION_US (60 * 1000000LL)
#define STALL_US (30 * 1000000LL)
#define PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

enum { RESULT_NONE, RESULT_PENDING, RESULT_OK, RESULT_ROLLED_BACK, RESULT_FAILED };

/* A single blob atomically ties an attempt to its target slot. PENDING is saved
 * before boot selection, so power loss or a watchdog during probation leaves a
 * record the previous image can resolve without the new image writing again. */
typedef struct {
    uint32_t target;
    uint8_t result;
    char version[33];
} outcome_t;

typedef struct {
    ota_offer_t offer;
    char url[200];
    char authorization[264];
    char common_name[254];
    char pem[];
} download_t;

static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static ota_state_t s_state;
static int s_percent;
static atomic_bool s_ready;
static bool s_busy, s_probation;     /* s_lock, after boot_check initializes */
static int64_t s_expires;
static outcome_t s_outcome;
static esp_timer_handle_t s_deadline;

static void state(ota_state_t next, int percent)
{
    portENTER_CRITICAL(&s_state_lock);
    s_state = next;
    s_percent = percent;
    portEXIT_CRITICAL(&s_state_lock);
}

ota_state_t ota_state(int *percent)
{
    portENTER_CRITICAL(&s_state_lock);
    ota_state_t current = s_state;
    if (percent) {
        *percent = s_percent;
    }
    portEXIT_CRITICAL(&s_state_lock);
    return current;
}

static bool internal_stack(void)
{
    volatile uint8_t marker;
    return esp_ptr_internal((const void *)&marker);
}

/* Caller holds s_lock; cache changes only after a durable commit. */
static esp_err_t store(const outcome_t *outcome)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open("orb2_ota", NVS_READWRITE, &h), TAG, "outcome NVS");
    esp_err_t err = nvs_set_blob(h, "outcome", outcome, sizeof(*outcome));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        s_outcome = *outcome;
    }
    return err;
}

static const char *result_name(uint8_t result)
{
    switch (result) {
    case RESULT_PENDING:             /* the hello that confirms probation */
    case RESULT_OK: return "ok";
    case RESULT_ROLLED_BACK: return "rolled_back";
    case RESULT_FAILED: return "failed";
    default: return "";
    }
}

static void rollback_task(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_probation) {
        /* PENDING is already durable. Recovery must not depend on another NVS
         * write succeeding while the image is unhealthy or the heap exhausted. */
        ESP_LOGE(TAG, "hello not confirmed within 60 s; rolling back");
        esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP_LOGE(TAG, "rollback returned %s; restarting", esp_err_to_name(err));
        /* If rollback verification failed, the still-pending image is rejected
         * by the bootloader on reset, which also recovers the previous image. */
        esp_restart();
    }
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

static void deadline(void *arg)
{
    (void)arg;
    /* Signature checks exceed the timer task's stack. Allocate only at expiry;
     * normal IDF dynamic tasks always have internal stacks. */
    if (xTaskCreate(rollback_task, "ota_rollback", ROLLBACK_STACK, NULL, 5, NULL) != pdPASS) {
        esp_restart();
    }
}

esp_err_t ota_boot_check(void)
{
    ESP_RETURN_ON_FALSE(internal_stack(), ESP_ERR_INVALID_STATE, TAG, "PSRAM stack");
    ESP_RETURN_ON_FALSE(!s_lock, ESP_ERR_INVALID_STATE, TAG, "boot_check called twice");
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
    const esp_partition_t *running = esp_ota_get_running_partition();
    ESP_RETURN_ON_FALSE(running, ESP_ERR_NOT_FOUND, TAG, "running slot");
    esp_ota_img_states_t image_state;
    s_probation = esp_ota_get_state_partition(running, &image_state) == ESP_OK &&
                  image_state == ESP_OTA_IMG_PENDING_VERIFY;
    if (s_probation) {
        s_expires = esp_timer_get_time() + PROBATION_US;
        const esp_timer_create_args_t args = { .callback = deadline, .name = "ota_probation" };
        esp_err_t err = esp_timer_create(&args, &s_deadline);
        if (err == ESP_OK) {
            err = esp_timer_start_once(s_deadline, PROBATION_US);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "cannot arm rollback: %s", esp_err_to_name(err));
            esp_restart();
        }
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open("orb2_ota", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        size_t size = sizeof(s_outcome);
        err = nvs_get_blob(h, "outcome", &s_outcome, &size);
        nvs_close(h);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        } else if (err == ESP_OK && (size != sizeof(s_outcome) ||
                   s_outcome.result > RESULT_FAILED ||
                   !memchr(s_outcome.version, 0, sizeof(s_outcome.version)))) {
            err = ESP_ERR_INVALID_SIZE;
        }
    }
    ESP_RETURN_ON_ERROR(err, TAG, "load outcome");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_probation || s_outcome.result == RESULT_PENDING) {
        outcome_t outcome = s_outcome;
        if (s_probation) {
            outcome.target = running->address;
            snprintf(outcome.version, sizeof(outcome.version), "%s", esp_app_get_description()->version);
            outcome.result = RESULT_PENDING;
        } else {
            outcome.result = outcome.target == running->address ? RESULT_OK : RESULT_ROLLED_BACK;
        }
        err = store(&outcome);
    }
    atomic_store(&s_ready, err == ESP_OK);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t ota_confirm(void)
{
    ESP_RETURN_ON_FALSE(internal_stack() && atomic_load(&s_ready), ESP_ERR_INVALID_STATE, TAG, "confirm context");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (s_probation) {
        /* A delayed timer callback must not let a late hello bypass probation. */
        err = esp_timer_get_time() < s_expires ? esp_ota_mark_app_valid_cancel_rollback() : ESP_ERR_TIMEOUT;
        if (err == ESP_OK) {
            s_probation = false;
            esp_timer_stop(s_deadline);
            esp_timer_delete(s_deadline);
            s_deadline = NULL;
            outcome_t outcome = s_outcome;
            outcome.result = RESULT_OK;
            err = store(&outcome);
            /* On NVS failure, durable PENDING resolves to ok on next boot
             * because flash already marks the running slot valid. */
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

bool ota_last_outcome(char *version, size_t version_size, char *result, size_t result_size)
{
    if (!atomic_load(&s_ready) || !version || !result || version_size < 33 || result_size < 12) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* The provisional failed record is for crash recovery, not a report about
     * a transfer which is still running. Publish it only when the attempt ends. */
    if (s_busy) {
        version[0] = 0;
        result[0] = 0;
        xSemaphoreGive(s_lock);
        return false;
    }
    snprintf(version, version_size, "%s", s_outcome.version);
    snprintf(result, result_size, "%s", result_name(s_outcome.result));
    bool found = s_outcome.result != RESULT_NONE;
    xSemaphoreGive(s_lock);
    return found;
}

esp_err_t ota_ack_outcome(const char *version, const char *result)
{
    ESP_RETURN_ON_FALSE(internal_stack() && atomic_load(&s_ready) && version && result,
                        ESP_ERR_INVALID_STATE, TAG, "ack context");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (s_probation || s_busy) {
        err = ESP_ERR_INVALID_STATE;
    } else if (s_outcome.result != RESULT_NONE) {
        if (strcmp(version, s_outcome.version) || strcmp(result, result_name(s_outcome.result))) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            const outcome_t empty = { 0 };
            err = store(&empty);
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Hash what landed in the slot, including signature bytes. */
static esp_err_t check_image(const esp_partition_t *slot, const ota_offer_t *offer, uint8_t *buffer)
{
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    ESP_RETURN_ON_FALSE(psa_hash_setup(&hash, PSA_ALG_SHA_256) == PSA_SUCCESS, ESP_FAIL, TAG, "SHA-256 setup");
    esp_err_t err = ESP_OK;
    for (uint32_t off = 0; err == ESP_OK && off < offer->size;) {
        size_t count = offer->size - off;
        if (count > CHUNK) count = CHUNK;
        err = esp_partition_read(slot, off, buffer, count);
        if (err == ESP_OK && psa_hash_update(&hash, buffer, count) != PSA_SUCCESS) {
            err = ESP_FAIL;
        }
        off += count;
    }
    uint8_t digest[32];
    size_t digest_size = 0;
    if (err == ESP_OK && psa_hash_finish(&hash, digest, sizeof(digest), &digest_size) != PSA_SUCCESS) {
        err = ESP_FAIL;
    }
    psa_hash_abort(&hash);
    if (err == ESP_OK && digest_size != sizeof(digest)) err = ESP_FAIL;
    for (size_t i = 0; err == ESP_OK && i < sizeof(digest); i++) {
        if (digest[i] != (hex_digit(offer->sha256[2 * i]) << 4 | hex_digit(offer->sha256[2 * i + 1]))) {
            err = ESP_ERR_INVALID_CRC;
        }
    }
    esp_app_desc_t desc;
    if (err == ESP_OK) err = esp_ota_get_partition_description(slot, &desc);
    if (err == ESP_OK && (!memchr(desc.version, 0, sizeof(desc.version)) ||
                         strcmp(desc.version, offer->version))) {
        err = ESP_ERR_INVALID_VERSION;
    }
    return err;
}

static esp_err_t download(download_t *job)
{
    const ota_offer_t *offer = &job->offer;
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    ESP_RETURN_ON_FALSE(slot && offer->size <= slot->size, ESP_ERR_INVALID_SIZE, TAG, "update slot");
    /* An unsigned USB image has no trusted key: refuse before fetching. */
    esp_image_sig_public_key_digests_t keys = { 0 };
    ESP_RETURN_ON_ERROR(esp_secure_boot_get_signature_blocks_for_running_app(false, &keys), TAG, "running signature");
    ESP_RETURN_ON_FALSE(psa_crypto_init() == PSA_SUCCESS, ESP_FAIL, TAG, "PSA init");
    uint8_t *buffer = heap_caps_malloc(CHUNK, PSRAM);
    ESP_RETURN_ON_FALSE(buffer, ESP_ERR_NO_MEM, TAG, "download buffer");
    const esp_http_client_config_t config = {
        .url = job->url,
        .method = HTTP_METHOD_GET,
        .cert_pem = job->pem,
        .common_name = job->common_name,
        .skip_cert_common_name_check = false,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
        .timeout_ms = 15000,
        /* With MALLOC_ALWAYSINTERNAL=1024, library buffers prefer PSRAM too. */
        .buffer_size = CHUNK,
        .buffer_size_tx = 2048,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_err_t err = client ? ESP_OK : ESP_ERR_NO_MEM;
    esp_ota_handle_t handle = 0;
    bool begun = false;
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Authorization", job->authorization);
    if (err == ESP_OK) err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        int64_t length = esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) != 200 || length != offer->size ||
            esp_http_client_is_chunked_response(client)) {
            err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    if (err == ESP_OK) {
        /* Incremental erase avoids blocking the device for a whole slot erase. */
        err = esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle);
        begun = err == ESP_OK;
    }
    uint32_t received = 0;
    int64_t last_byte = esp_timer_get_time();
    while (err == ESP_OK && received < offer->size) {
        size_t count = offer->size - received;
        if (count > CHUNK) count = CHUNK;
        int n = esp_http_client_read(client, (char *)buffer, (int)count);
        if (n == -ESP_ERR_HTTP_EAGAIN || n == 0) {
            if (esp_http_client_is_complete_data_received(client)) {
                err = ESP_ERR_INVALID_SIZE;
            } else if (esp_timer_get_time() - last_byte >= STALL_US) {
                err = ESP_ERR_TIMEOUT;
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            continue;
        }
        if (n < 0) {
            err = ESP_FAIL;
            break;
        }
        err = esp_ota_write(handle, buffer, n);
        received += n;
        last_byte = esp_timer_get_time();
        state(OTA_DOWNLOADING, (int)((uint64_t)received * 100 / offer->size));
    }
    if (err == ESP_OK && (received != offer->size || !esp_http_client_is_complete_data_received(client))) {
        err = ESP_ERR_INVALID_SIZE;
    }
    /* Release TLS's heap before signature verification and NVS commits. */
    if (client) esp_http_client_cleanup(client);
    if (err == ESP_OK) {
        state(OTA_VERIFYING, 100);
        err = check_image(slot, offer, buffer);
    }
    free(buffer);
    if (err == ESP_OK) {
        err = esp_ota_end(handle);   /* signature checked against running image's key */
        begun = false;              /* end frees the handle even on error */
    }
    if (begun) esp_ota_abort(handle);
    if (err == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        outcome_t outcome = s_outcome;
        outcome.target = slot->address;
        outcome.result = RESULT_PENDING;
        err = store(&outcome);
        xSemaphoreGive(s_lock);
        if (err == ESP_OK) err = esp_ota_set_boot_partition(slot);
    }
    return err;
}

static void download_task(void *arg)
{
    download_t *job = arg;
    outcome_t outcome = { .result = RESULT_FAILED };
    snprintf(outcome.version, sizeof(outcome.version), "%s", job->offer.version);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* Preserve failure even if a reset interrupts the transfer. */
    esp_err_t err = store(&outcome);
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) err = download(job);
    free(job);
    if (err == ESP_OK) {
        state(OTA_RESTARTING, 100);
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    ESP_LOGE(TAG, "update failed: %s", esp_err_to_name(err));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t saved = store(&outcome);
    if (saved != ESP_OK) ESP_LOGE(TAG, "save failure: %s", esp_err_to_name(saved));
    int percent;
    ota_state(&percent);
    state(OTA_FAILED, percent);
    s_busy = false;
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

esp_err_t ota_start(const ota_offer_t *offer, const ota_hub_t *hub, int battery_pct, bool charging)
{
    ESP_RETURN_ON_FALSE(atomic_load(&s_ready), ESP_ERR_INVALID_STATE, TAG, "call boot_check first");
    ESP_RETURN_ON_FALSE(offer && hub && hub->ip && hub->token && hub->cert_pem && hub->common_name,
                        ESP_ERR_INVALID_ARG, TAG, "offer or pairing missing");
    ESP_RETURN_ON_FALSE(memchr(offer->version, 0, sizeof(offer->version)) && offer->version[0] &&
                        memchr(offer->build, 0, sizeof(offer->build)) &&
                        offer->sha256[64] == 0 && memchr(offer->path, 0, sizeof(offer->path)) &&
                        offer->size && hub->port, ESP_ERR_INVALID_ARG, TAG, "invalid offer");
    for (int i = 0; i < 64; i++) {
        ESP_RETURN_ON_FALSE(hex_digit(offer->sha256[i]) >= 0, ESP_ERR_INVALID_ARG, TAG, "invalid SHA-256");
    }
    /* The hub's complete firmware route: reject queries, absolute URLs,
     * userinfo and path tricks rather than handing them to the HTTP parser. */
    char path[96];
    snprintf(path, sizeof(path), "/v1/firmware/%s.bin", offer->sha256);
    ESP_RETURN_ON_FALSE(!strcmp(path, offer->path), ESP_ERR_INVALID_ARG, TAG, "invalid firmware path");
    struct in_addr address;
    ESP_RETURN_ON_FALSE(inet_pton(AF_INET, hub->ip, &address) == 1, ESP_ERR_INVALID_ARG, TAG, "paired IPv4 required");
    size_t token_size = strnlen(hub->token, 257);
    size_t pem_size = strnlen(hub->cert_pem, 8193);
    size_t name_size = strnlen(hub->common_name, 254);
    ESP_RETURN_ON_FALSE(token_size && token_size <= 256 && pem_size && pem_size <= 8192 &&
                        name_size && name_size < 254, ESP_ERR_INVALID_ARG, TAG, "pairing size");
    for (size_t i = 0; i < token_size; i++) {
        ESP_RETURN_ON_FALSE((unsigned char)hub->token[i] > 32 && (unsigned char)hub->token[i] < 127,
                            ESP_ERR_INVALID_ARG, TAG, "invalid token");
    }
    ESP_RETURN_ON_FALSE(battery_pct >= -1 && battery_pct <= 100, ESP_ERR_INVALID_ARG, TAG, "battery range");
    ESP_RETURN_ON_FALSE(charging || battery_pct >= 30, ESP_ERR_INVALID_STATE, TAG, "battery below 30%% or unknown");
    ESP_RETURN_ON_FALSE(xSemaphoreTake(s_lock, 0) == pdTRUE, ESP_ERR_INVALID_STATE, TAG, "busy");
    if (s_busy || s_probation) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    download_t *job = heap_caps_calloc(1, sizeof(*job) + pem_size + 1, PSRAM);
    esp_err_t err = job ? ESP_OK : ESP_ERR_NO_MEM;
    if (job) {
        job->offer = *offer;
        memcpy(job->pem, hub->cert_pem, pem_size + 1);
        memcpy(job->common_name, hub->common_name, name_size + 1);
        snprintf(job->url, sizeof(job->url), "https://%s:%u%s", hub->ip, (unsigned)hub->port, offer->path);
        snprintf(job->authorization, sizeof(job->authorization), "Bearer %s", hub->token);
        s_busy = true;
        state(OTA_DOWNLOADING, 0);
        if (xTaskCreate(download_task, "ota", DOWNLOAD_STACK, job, 4, NULL) != pdPASS) {
            s_busy = false;
            state(OTA_FAILED, 0);
            free(job);
            err = ESP_ERR_NO_MEM;
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}
