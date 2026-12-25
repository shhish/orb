idf_component_register(SRCS "orb_watchdog.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES esp_system esp_timer freertos soc log)
# IDF has no public panic callback. Interpose its architecture-to-common panic
# boundary, before reset clears the cache error registers. Never replace IDF.
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
