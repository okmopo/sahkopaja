idf_component_register(
    SRCS "sk9822.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_spi esp_timer hal heap freertos
)