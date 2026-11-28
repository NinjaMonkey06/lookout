idf_component_register(SRCS "outputs.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_ledc config)
