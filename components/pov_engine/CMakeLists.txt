idf_component_register(
    SRCS "pov_engine.cpp"
    INCLUDE_DIRS "."
    REQUIRES sk9822 tcst2103 esp_timer freertos
)
