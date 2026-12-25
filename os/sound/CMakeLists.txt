idf_component_register(SRCS "sound.c" "tones.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES orb_board esp_codec_dev freertos)
