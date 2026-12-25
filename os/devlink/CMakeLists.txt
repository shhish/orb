idf_component_register(SRCS "devlink.c"
                       INCLUDE_DIRS "include"
                       REQUIRES gfx
                       PRIV_REQUIRES esp_driver_usb_serial_jtag mbedtls esp_timer heap)
