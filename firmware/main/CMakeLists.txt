idf_component_register(
    SRCS "main.c" "sdcard.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES vendor_epd esp_driver_gpio esp_driver_ledc esp_driver_uart esp_driver_i2c esp_timer espcoredump nvs_flash fatfs sdmmc esp_driver_sdmmc esp_mm
)
