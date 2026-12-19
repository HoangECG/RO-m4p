# vendor_epd

Mã điều khiển panel e-ink của hãng, chép nguyên từng byte. Không sửa file nào trong `boards/` và `infra/`; mọi điều chỉnh nằm ở `shim/` và `CMakeLists.txt`.

## Nguồn

- Repo: https://github.com/CloudZao/Metalio-E-INK4-Plus
- Commit: `6ef40d7` (v2.0.90), lấy ngày 2026-12-18
- Đường dẫn giữ đúng như trong thư mục `main/` của hãng, vì các file `#include` nhau theo đường dẫn đó.

| Thư mục ở đây | Nội dung |
|---|---|
| `boards/common/display/epdiy/` | EPDiy bản hãng chỉnh cho ESP32-S31, TPS65185, bảng waveform, lớp ghép với bo mạch |
| `boards/common/bus/i2c/shared_i2c_bus.*`, `i2c_critical.lf` | Bus I2C dùng chung có khoá |
| `boards/common/bus/flash_access_priv.h` | Header mà `shared_i2c_bus.c` cần |
| `boards/common/io/pca9555/` | Bộ mở rộng IO |
| `boards/metalio-e-ink4-plus/config.h` | Chân và hằng số của bo mạch |
| `infra/tasks/task_create.h` | Khai báo hàm tạo task mà `render.c` gọi |

Không chép `epd_img1.h` (ảnh thử 7,7 MB, không file nào dùng).

## Phần viết thêm

- `shim/shim.c`, `shim/boards/common/storage/sdmmc/sdmmc_storage.h`: thay cho hai module của hãng mà dự án không mang theo (`SdmmcStorage_ReleaseHold`, `FirmwareCreateTask`).
- `CMakeLists.txt`: bật `EPD_VERBOSE_LOG=1` để giữ log của hãng trong giai đoạn thử phần cứng.

## Điều kiện để mã này chạy đúng

Lấy theo `sdkconfig` của hãng, đặt trong `firmware/sdkconfig.defaults`: tick 10 ms (`CONFIG_FREERTOS_HZ=100`, mã hãng có `vTaskDelay` tính bằng tick), tối ưu `-Os`, CPU 320 MHz, PSRAM octal 200 MHz.

Lớp ghép `epd_board_adapter.c` sở hữu bus I2C và bộ mở rộng IO. Mã khác muốn đọc phím, bật rung, reset cảm ứng hay tắt nguồn phải gọi qua `epd_board_adapter_*` và `shared_i2c_bus_*`, không tự mở bus.

## Giấy phép

- Mã của hãng: MIT, xem `LICENSE.vendor`.
- EPDiy gốc (https://github.com/vroland/epdiy): LGPL-3.0, xem `LICENSE.epdiy`.
- `waveforms/my_gray8_*.h`: Apache-2.0, xem `waveforms/LICENSE.gray8`.

Phát hành bản build cho người khác phải kèm các thông báo giấy phép này.
