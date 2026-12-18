# Mã điều khiển panel của hãng, giữ nguyên từng byte. Nguồn và giấy phép: xem README.md.
set(E "boards/common/display/epdiy")

idf_component_register(
    SRCS
        "boards/common/bus/i2c/shared_i2c_bus.c"
        "boards/common/io/pca9555/pca9555.c"
        "${E}/panel/board_specific.c"
        "${E}/panel/epd_board.c"
        "${E}/panel/epd_board_common.c"
        "${E}/panel/epd_board_adapter.c"
        "${E}/builtin_waveforms.c"
        "${E}/displays.c"
        "${E}/epdiy.c"
        "${E}/epdiy_riscv_ve_stub.c"
        "${E}/font.c"
        "${E}/highlevel.c"
        "${E}/epd_panel.c"
        "${E}/render.c"
        "${E}/output_common/line_queue.c"
        "${E}/output_common/lut.c"
        "${E}/output_common/render_context.c"
        "${E}/output_common/render_method.c"
        "${E}/output_lcd/lcd_driver.c"
        "${E}/output_lcd/render_lcd.c"
        "${E}/tps65185/tps65185.c"
        "${E}/waveforms/my_waveform.c"
        "${E}/waveforms/my_waveform_trim.c"
        "shim/shim.c"
    INCLUDE_DIRS
        "."
        "shim"
        "boards/metalio-e-ink4-plus"
        "${E}"
        "${E}/output_common"
        "${E}/output_lcd"
        "${E}/panel"
        "${E}/tps65185"
        "${E}/waveforms"
    REQUIRES
        driver esp_driver_gpio esp_driver_i2c esp_driver_rmt esp_adc esp_lcd esp_hw_support esp_mm
        esp_timer esp_rom esp_system freertos log heap hal soc
        esp_hal_lcd esp_hal_i2s esp_hal_dma esp_hal_rmt esp_hal_gpio esp_hal_i2c esp_hal_uart
    LDFRAGMENTS "boards/common/bus/i2c/i2c_critical.lf"
)

# Mã của hãng không sạch cảnh báo với cấu hình mặc định của dự án này.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
# Giữ log khởi tạo và log từng lần vẽ của hãng trong giai đoạn thử phần cứng.
target_compile_definitions(${COMPONENT_LIB} PRIVATE EPD_VERBOSE_LOG=1)
