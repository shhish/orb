/* Private boot/install stamp policy, included after bounded partition hashing. */
/* The body is omitted from a stamp hit. With secure boot but unencrypted
 * flash, physical writes could replace font parser input without changing its
 * header/signature identity, so every boot must authenticate the whole body.
 * Encrypted flash permits caching; without secure boot an attacker could also
 * replace the app. Check actual runtime eFuse state, not build configuration. */
static bool stamps_allowed(void)
{
    return !esp_secure_boot_enabled() || esp_flash_encryption_enabled();
}

/* Version the verification policy as well as the data. Firmware identity
 * changes re-run the running-app/eFuse trust check, including key rotation.
 * NVS is initialized before assets; LittleFS is mounted only afterwards. */
typedef struct {
    uint32_t policy, address, size;
    uint8_t header[ORB_ASSETS_HEADER_SIZE];
    uint8_t signature[32];
    uint8_t app[32];
    esp_image_sig_public_key_digests_t app_keys;
    uint32_t fused_mask;
    uint8_t fused_keys[3][32];
} verification_stamp_t;

static esp_err_t forget_stamp(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("orb_assets", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_erase_key(handle, "verified");
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static bool stamp_matches(const verification_stamp_t *identity)
{
    if (!stamps_allowed()) return false;
    nvs_handle_t handle;
    if (nvs_open("orb_assets", NVS_READONLY, &handle) != ESP_OK) return false;
    verification_stamp_t saved;
    size_t bytes = sizeof(saved);
    esp_err_t err = nvs_get_blob(handle, "verified", &saved, &bytes);
    nvs_close(handle);
    return err == ESP_OK && bytes == sizeof(saved) && !memcmp(&saved, identity, bytes);
}

static void save_stamp(const verification_stamp_t *identity)
{
    if (!stamps_allowed()) return;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("orb_assets", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, "verified", identity, sizeof(*identity));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    /* Storage failure costs another verification next boot, never trust. */
    if (err != ESP_OK) ESP_LOGW(TAG, "verification stamp not saved: %s", esp_err_to_name(err));
}

static bool pack_identity(const esp_partition_t *part, verification_stamp_t *stamp,
                          orb_assets_info_t *info)
{
    if (!part || !stamps_allowed()) return false;
    *stamp = (verification_stamp_t){.policy = 1, .address = part->address, .size = part->size};
    if (esp_partition_read(part, 0, stamp->header, sizeof(stamp->header)) != ESP_OK ||
        !orb_assets_parse_header(stamp->header, sizeof(stamp->header), part->size, 0, info) ||
        hash_partition(part, info->signed_size, ORB_ASSETS_SECTOR_SIZE, stamp->signature) != ESP_OK) return false;
    memcpy(stamp->app, esp_app_get_description()->app_elf_sha256, sizeof(stamp->app));
    /* The same ELF can be signed again with another key. Bind that trust
     * identity too; this reads app metadata/signature blocks, not its body. */
    if (esp_secure_boot_get_signature_blocks_for_running_app(true, &stamp->app_keys) != ESP_OK ||
        !stamp->app_keys.num_digests) return false;
#if CONFIG_SECURE_BOOT_V2_ENABLED
    /* A revoked eFuse slot must invalidate trust even if app/pack bytes did
     * not change. Persist values and slot presence, never ROM pointers. */
    esp_secure_boot_key_digests_t fused = {0};
    if (esp_secure_boot_read_key_digests(&fused) != ESP_OK) return false;
    for (unsigned i = 0; i < 3; i++) {
        if (!fused.key_digests[i]) continue;
        stamp->fused_mask |= 1u << i;
        memcpy(stamp->fused_keys[i], fused.key_digests[i], sizeof(stamp->fused_keys[i]));
    }
#endif
    return true;
}

