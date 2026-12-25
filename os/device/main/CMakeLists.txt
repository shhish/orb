idf_component_register(SRCS "main.c" "../../shell/shell.c" "../../shell/ring.c"
                       INCLUDE_DIRS "../../shell"
                       REQUIRES gfx present devlink net link sound games ota power nvs_flash orb_board esp_lcd_touch esp_timer esp_app_format)
