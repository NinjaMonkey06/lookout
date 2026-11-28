idf_component_register(SRCS "rfid.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_spi config)
