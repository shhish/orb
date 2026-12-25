idf_component_register(SRCS "ota.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES app_update bootloader_support esp_app_format esp_http_client
                                     esp_hw_support esp_partition esp_system esp_timer freertos
                                     heap log lwip mbedtls nvs_flash)
