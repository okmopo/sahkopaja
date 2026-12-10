idf_component_register(
    SRCS "tcst2103.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_timer hal freertos
)