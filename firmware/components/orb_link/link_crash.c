#include "link_crash.h"
#include "link_crash_elf.h"
#include <string.h>

#include "esp_app_desc.h"
#include "esp_core_dump.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "nvs.h"
#include "orb_watchdog.h"
#include "freertos/FreeRTOS.h"
#include "xtensa_context.h"

static bool s_report_sent, s_identity_checked, s_stale, s_have_digest;
static uint8_t s_digest[32];

/* IDF's validated ELF image ends with its SHA-256 checksum. Keep the receipt
 * identity outside the dump so developer retrieval never destroys evidence. */
static void remember_digest(void)
{
    if (!s_have_digest) return;
    nvs_handle_t h;
    esp_err_t err = nvs_open("orb_crash", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, "reported", s_digest, sizeof(s_digest));
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGW("crash", "receipt identity not saved: %s", esp_err_to_name(err));
}

static void check_identity(void)
{
    if (s_identity_checked) return;
    if (esp_core_dump_image_check() != ESP_OK) return;
    size_t address, size;
    if (esp_core_dump_image_get(&address, &size) != ESP_OK || size < sizeof(s_digest)) return;
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                         ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (!part || part->address != address || size > part->size ||
        esp_partition_read(part, size - sizeof(s_digest), s_digest, sizeof(s_digest)) != ESP_OK) return;
    s_have_digest = true;
    s_identity_checked = true;
    nvs_handle_t h;
    if (nvs_open("orb_crash", NVS_READONLY, &h) == ESP_OK) {
        uint8_t previous[32];
        size_t len = sizeof(previous);
        s_stale = nvs_get_blob(h, "reported", previous, &len) == ESP_OK &&
                  len == sizeof(previous) && !memcmp(previous, s_digest, sizeof(previous));
        nvs_close(h);
    }
}

static bool breadcrumb(cJSON *crash)
{
    orb_watchdog_breadcrumb_t b;
    if (!orb_watchdog_breadcrumb(&b)) return true;
    cJSON *object = cJSON_AddObjectToObject(crash, "breadcrumb");
    if (!object || !cJSON_AddStringToObject(object, "lock_owner", b.lock_owner)) return false;
#define ADD_FIELD(field) if (!cJSON_AddNumberToObject(object, #field, b.field)) return false
    ADD_FIELD(fault);
    ADD_FIELD(progress);
    ADD_FIELD(progress_age_ms);
    ADD_FIELD(lock_hold_ms);
    ADD_FIELD(display_age_ms);
    ADD_FIELD(uptime_ms);
    ADD_FIELD(cache_illegal);
    ADD_FIELD(cache_access0);
    ADD_FIELD(cache_access1);
#undef ADD_FIELD
    return true;
}

static esp_err_t read_partition(void *ctx, uint32_t offset, void *out, size_t size)
{
    return esp_partition_read(ctx, offset, out, size);
}

static bool executable(uint32_t pc)
{
    return esp_ptr_executable((const void *)(uintptr_t)pc);
}

esp_err_t orb_link_crash_read(orb_link_crash_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = (orb_link_crash_t){0};
    esp_err_t err = esp_core_dump_image_check();
    if (err != ESP_OK) return err;
    size_t address, size;
    err = esp_core_dump_image_get(&address, &size);
    if (err != ESP_OK) return err;
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                         ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (!part || part->address != address || size > part->size) return ESP_ERR_INVALID_SIZE;
    const link_crash_layout_t layout = {
        .task_name = offsetof(StaticTask_t, ucDummy7),
        .pc = offsetof(XtExcFrame, pc),
        .a0 = offsetof(XtExcFrame, a0),
        .a1 = offsetof(XtExcFrame, a1),
    };
    /* IDF get_summary mmaps the image. Our coredump is at 31 MiB, beyond
     * this board's 24-bit cache mapping. Partition reads work above 16 MiB. */
    return link_crash_elf_read(read_partition, (void *)part, size, &layout, executable, out);
}

bool link_crash_report(cJSON *report)
{
    if (s_report_sent) return true;
    check_identity();
    esp_reset_reason_t reason = esp_reset_reason();
    if (reason != ESP_RST_PANIC && reason != ESP_RST_TASK_WDT &&
        reason != ESP_RST_INT_WDT && reason != ESP_RST_WDT) {
        remember_digest();
        s_report_sent = true;
        return true;
    }
    orb_link_crash_t summary;
    esp_err_t err = s_stale ? ESP_ERR_INVALID_STATE : orb_link_crash_read(&summary);
    cJSON *crash = cJSON_AddObjectToObject(report, "crash");
    if (!crash) return false;
    const esp_app_desc_t *app = esp_app_get_description();
    char sha[65];
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; i++) {
        sha[i * 2] = hex[app->app_elf_sha256[i] >> 4];
        sha[i * 2 + 1] = hex[app->app_elf_sha256[i] & 15];
    }
    sha[64] = 0;
    if (!cJSON_AddNumberToObject(crash, "reset_reason", reason) ||
        !cJSON_AddStringToObject(crash, "firmware", app->version) ||
        !cJSON_AddStringToObject(crash, "elf_sha256", sha) || !breadcrumb(crash)) return false;
    if (err != ESP_OK) return cJSON_AddStringToObject(crash, "error",
                                  s_stale ? "STALE_COREDUMP" : esp_err_to_name(err)) != NULL;
    if (!cJSON_AddStringToObject(crash, "task", summary.task) ||
        !cJSON_AddNumberToObject(crash, "pc", summary.pc) ||
        !cJSON_AddNumberToObject(crash, "cause", summary.cause) ||
        !cJSON_AddNumberToObject(crash, "vaddr", summary.vaddr) ||
        !cJSON_AddBoolToObject(crash, "corrupted", summary.corrupted)) return false;
    cJSON *bt = cJSON_AddArrayToObject(crash, "backtrace");
    if (!bt) return false;
    for (unsigned i = 0; i < summary.depth; i++) {
        cJSON *pc = cJSON_CreateNumber(summary.backtrace[i]);
        if (!pc) return false;
        if (!cJSON_AddItemToArray(bt, pc)) { cJSON_Delete(pc); return false; }
    }
    return true;
}

void link_crash_report_sent(void)
{
    if (!s_report_sent) remember_digest();
    s_report_sent = true;
}
