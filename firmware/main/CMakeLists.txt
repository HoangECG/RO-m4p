idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES vendor_epd esp_driver_gpio esp_driver_ledc esp_driver_uart esp_driver_i2c esp_timer espcoredump nvs_flash
)
