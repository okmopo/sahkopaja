idf_component_register(
    SRCS "web.cpp"
    INCLUDE_DIRS "."
    REQUIRES pov_engine esp_http_server esp_wifi esp_netif esp_event
)