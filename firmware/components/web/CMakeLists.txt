idf_component_register(SRCS "web.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_http_server config inputs rfid outputs net
                       EMBED_TXTFILES "index.html")
