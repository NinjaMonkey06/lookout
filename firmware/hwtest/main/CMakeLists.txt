idf_component_register(SRCS "hwtest.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_driver_ledc esp_driver_spi esp_adc)
