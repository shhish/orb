idf_component_register(SRCS "orb_touch_cst9217.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common esp_lcd_touch esp_driver_i2c
                       PRIV_REQUIRES esp_timer esp_driver_gpio freertos heap)
