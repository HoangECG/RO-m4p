# Firmware RO-m4p

Firmware cho Metalio E-Ink 4 Plus (ESP32-S31).

Hướng dẫn đầy đủ (cài môi trường, build, nạp, xem log, quay về firmware gốc, bản đồ mã nguồn, cách dùng) nằm ở [../README.md](../README.md). Kế hoạch và nhật ký từng mốc: [../docs/PLAN.md](../docs/PLAN.md).

Tóm tắt nhanh, chạy trong thư mục này sau khi đã kích hoạt ESP-IDF 6.1:

```powershell
idf.py --preview set-target esp32s31   # một lần trên mỗi bản clone
idf.py build
python ..\tools\esptool-win.py --chip esp32s31 -p COM3 --before default-reset --after hard-reset --no-stub write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0xc10000 build\ota_data_initial.bin 0x10000 build\ro_m4p.bin
```

Luôn ghi kèm `ota_data_initial.bin` vào `0xc10000`; thiếu nó máy có thể vẫn khởi động bản cũ ở ngăn firmware thứ hai.

## Bản chẩn đoán M0 (commit `47f8b9c`)

Giữ lại để tham khảo khi cần kiểm tra phần cứng của một máy khác. Bản này không vẽ lên màn hình và đèn mặc định tắt, nên máy bật lên trông như vẫn tắt: bấm POWER khoảng 1 giây rồi nhả, sau đó bấm nút AI để thấy đèn. Giữ POWER 3 giây tắt được máy kể cả khi đang cắm USB.

M0 đạt khi log có:

- `IO expander: ok`
- `I2C scan: 6 of 6 expected devices found`
- `battery: ... mV, ... mA, ... %` với số hợp lý, lặp lại mỗi 5 giây
- `key AI` khi bấm nút AI (đèn bật / tắt), `key Vol+` / `key Vol-` khi bấm Vol (đèn sáng hơn / tối hơn)
