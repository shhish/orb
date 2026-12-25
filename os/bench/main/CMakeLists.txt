idf_component_register(SRCS "main.c" "../../demo/scenes.c"
                       INCLUDE_DIRS "." "../../demo"
                       REQUIRES gfx devlink present orb_board esp_lcd_touch esp_timer esp_driver_gpio)
