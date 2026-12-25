idf_component_register(SRCS "link.c"
                       INCLUDE_DIRS "include" "../shell"
                       REQUIRES esp_common
                       PRIV_REQUIRES net devlink mbedtls esp_rom esp_netif esp_wifi nvs_flash esp_timer esp_pm esp_app_format heap log freertos app_update ota)
