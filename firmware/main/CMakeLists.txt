idf_component_register(
    SRCS "main.c" "sdcard.c" "font.c" "gfx.c" "reader.c" "zip.c" "epub.c" "image.c" "transfer.c" "usbdrive.c" "lang.c" "dict.c" "update.c"
    EMBED_FILES "web/index.html""fonts/Roboto-Regular.ttf" "fonts/Roboto-Bold.ttf" "fonts/Roboto-Italic.ttf" "fonts/Roboto-BoldItalic.ttf" "sample_vi.txt"
    INCLUDE_DIRS "."
    PRIV_REQUIRES vendor_epd esp_driver_gpio esp_driver_ledc esp_driver_uart esp_driver_i2c esp_timer espcoredump nvs_flash fatfs sdmmc esp_driver_sdmmc esp_mm esp_wifi esp_netif esp_event esp_http_server lwip app_update
)
