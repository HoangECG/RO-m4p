# Firmware RO-m4p

Firmware cho Metalio E-Ink 4 Plus (ESP32-S31). Kế hoạch và các mốc: [../docs/PLAN.md](../docs/PLAN.md).

Hiện tại là **M0: bản chẩn đoán phần cứng**. Nó chỉ kiểm tra bus I2C, phím, pin và đèn nền; không vẽ gì lên màn hình e-ink, nên màn hình sẽ giữ nguyên hình cũ.

Ghi bản này sẽ **thay thế firmware đang có trên máy**. Sách trên thẻ nhớ không bị đụng tới.

## Chuẩn bị (mỗi cửa sổ terminal một lần)

```sh
export PATH=/opt/homebrew/opt/python@3.12/libexec/bin:$PATH
. ~/esp/esp-idf-v6.1/export.sh
cd firmware
```

Cắm máy vào Mac bằng cáp USB-C có dữ liệu, bật máy, rồi tìm tên cổng:

```sh
ls /dev/cu.usbmodem*
```

Nếu không thấy cổng nào: tắt máy, giữ nút AI rồi bấm POWER để vào chế độ nạp.

## 1. Sao lưu flash gốc (một lần, trước lần ghi đầu tiên)

```sh
python -m esptool --chip esp32s31 -p /dev/cu.usbmodemXXXX read-flash 0 0x1000000 ~/metalio-backup-16MB.bin
```

File phải đúng 16.777.216 byte. Giữ file này; đó là cách quay về firmware cũ:

```sh
python -m esptool --chip esp32s31 -p /dev/cu.usbmodemXXXX write-flash 0 ~/metalio-backup-16MB.bin
```

## 2. Build và ghi

```sh
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash
```

Sau khi ghi xong, **tắt rồi bật máy bằng tay**. Máy thường nằm lại ở chế độ nạp sau khi flash và trông như chết cho tới khi được bật lại.

## 3. Xem log

```sh
idf.py -p /dev/cu.usbmodemXXXX monitor
```

Thoát bằng `Ctrl+]`.

## M0 đạt khi

- Log có dòng `IO expander: ok`.
- Log có dòng `I2C scan: 6 of 6 expected devices found`.
- Log có dòng `battery: ... mV, ... mA, ... %` với số hợp lý, lặp lại mỗi 5 giây.
- Bấm nút AI: đèn nền bật/tắt, log có `key AI`.
- Bấm Vol+ / Vol−: đèn sáng hơn / tối hơn khi đang bật, log có `key Vol+` / `key Vol-`.
- Giữ POWER 3 giây: máy tắt (khi đang cắm USB máy có thể không tắt, log sẽ ghi `still powered`).

Gửi lại toàn bộ log từ lúc bật máy, kể cả khi mọi thứ đều đạt.
