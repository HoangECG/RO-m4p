# Firmware RO-m4p

Firmware cho Metalio E-Ink 4 Plus (ESP32-S31). Kế hoạch và các mốc: [../docs/PLAN.md](../docs/PLAN.md).

Hiện tại là **M2 đang làm, trên nền bản thử M1**: máy mở sách EPUB và TXT trong `/books` trên thẻ nhớ (phần chữ với đậm / nghiêng / tiêu đề; có Thư viện chọn sách và Mục lục chương; chưa có ảnh), và vẫn giữ các hình thử panel, phép đo waveform, log toạ độ chạm của M1. Phím khi đọc: Vol+ hoặc phím viền PREV = trang trước, Vol− hoặc NEXT = trang sau; chạm 1/3 trái / phải màn hình cũng lật trang, chạm 1/3 giữa mở Mục lục; phím viền HOME về Thư viện. Trong Thư viện và Mục lục: Vol / PREV / NEXT đổi trang danh sách, chạm một dòng để mở, HOME quay lại sách. Nút AI bấm ngắn bật/tắt đèn; giữ nút AI đổi số trang giữa hai lần làm sạch màn hình (Tắt / 1 / 5 / 10 / 15 / 20 / 30 / 40, lưu lại sau khi tắt máy); giữ POWER 3 giây tắt máy; giữ Vol+ và Vol− 3 giây gây treo có chủ đích để thử core dump. Thẻ không có sách thì máy mở văn bản mẫu nhúng sẵn. Qua cổng log (`tools/serial_cmd.py`): `b` đo waveform, `g` thử lưu ảnh, `+` / `-` hình thử, `n` / `p` lật trang, `h` HOME, `m` chạm giữa, `0`–`9` chạm dòng của danh sách, `=N.` tới trang N của cuốn đang đọc. Từ bản có menu: chạm giữa trang mở Menu (Mục lục, Thư viện, Cài đặt, Làm sạch màn hình, Đèn); Thư viện có nút Cài đặt ở góc trên phải; trong Cài đặt chạm nửa phải của dòng để tăng, nửa trái để giảm, HOME để xong; vuốt trái / lên = trang sau, vuốt phải / xuống = trang trước. Lệnh thử thêm qua cổng log: `S` mở Cài đặt. Từ bản có màn hình chính: HOME khi đọc về màn hình chính (5 cuốn đọc gần đây, 4 nút Thư viện / Quản lý file / Chuyển file / Cài đặt), HOME lần nữa về trang sách; nút Cài đặt của Thư viện đã bỏ; trong Cài đặt chạm một dòng để gạt bật-tắt hoặc mở pop-up chọn. Lệnh thử: chữ số = chạm mục thứ mấy của màn hình đang hiện (màn hình chính: 0 cuốn lớn, 1-4 cuốn nhỏ, 5-8 bốn nút). Chuyển file (nút thứ ba): dòng thứ ba "Kết nối USB" biến thẻ nhớ thành ổ đĩa trên máy tính (bấm Eject trên máy tính hoặc HOME trên máy để thoát; trong lúc đó cổng USB không còn là cổng nạp/log); hoặc chọn "Vào mạng Wi-Fi" hoặc "Tạo điểm phát Wi-Fi" (mạng mở `RO-m4p`), rồi mở địa chỉ hiện trên màn hình (hoặc `http://ro-m4p.local/`, hoặc quét QR) bằng trình duyệt để tải file lên, tải về, tạo thư mục, đổi tên, chuyển, xoá; HOME để dừng, Wi-Fi tắt theo. Lệnh thử trong các màn này: chữ số = dòng thứ mấy, `h` = HOME; ở bàn phím gõ thẳng ký tự, Enter = OK, ESC = huỷ. Cài đặt chia nhóm (Hệ thống / Đọc sách / Hiển thị / Màn hình ngủ); ảnh màn hình ngủ đặt trong thư mục `waiting_screen` của thẻ, phông chữ giao diện đặt trong `fonts`. Phím nguồn: bấm để ngủ, bấm lần nữa để thức. Lệnh thử `z` = ngủ, `z` lần nữa = thức.

Các mục "M0" bên dưới mô tả bản chẩn đoán trước đó (commit `47f8b9c`), giữ lại để tham khảo cách sao lưu, ghi máy và xem log.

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

## Trên Windows

Đã chạy trọn M0 theo cách này ngày 2026-12-18.

```powershell
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
cd firmware
idf.py --preview set-target esp32s31   # một lần trên mỗi bản clone
idf.py build
```

- Cổng là `COMx` (xem Device Manager → Ports), thay cho `/dev/cu.usbmodemXXXX`.
- `read-flash` của esptool bị đứt cổng giữa chừng trên Windows. Dùng `python tools/backup_flash.py COM3 out.bin` (đọc từng khúc 128 KB có kiểm MD5); đọc hai lần và so SHA-256.
- Bắt log: `python tools/capture_log.py COM3 <số giây> out.txt` (thêm `reset` ở cuối để khởi động lại máy trước khi bắt).
- Các script trong `tools/` cần `pip install esptool`.
- Bản sao lưu firmware gốc: `backup/metalio-backup-16MB.bin`, mã băm ở file `.sha256` bên cạnh.
- Ghi thì chạy bình thường với lệnh esptool mà `idf.py build` in ra (có `--no-stub`).
- Từ khi có hai ngăn firmware (cập nhật từ thẻ nhớ), lệnh ghi phải có cả `0xc10000 build/ota_data_initial.bin`; chỉ ghi app vào 0x10000 thì máy có thể vẫn chạy bản đã cập nhật từ thẻ ở ngăn thứ hai.
- Cập nhật không cần máy tính: chép `build/ro_m4p.bin` vào thư mục gốc của thẻ nhớ với tên `firmware.bin`, rồi vào Cài đặt › Hệ thống › Cập nhật firmware từ thẻ nhớ.
- Reset qua USB sau khi ghi đưa máy vào thẳng firmware mới, không cần tắt/bật tay.
- Máy chỉ gửi log khi chương trình đọc cổng bật DTR.

## Bật và tắt máy khi chạy M0

M0 không vẽ lên màn hình và đèn mặc định tắt, nên máy bật lên trông như vẫn tắt. Bật máy: bấm POWER khoảng 1 giây rồi nhả, sau đó bấm nút AI để thấy đèn. Giữ POWER 3 giây tắt được máy kể cả khi đang cắm USB.

## M0 đạt khi

- Log có dòng `IO expander: ok`.
- Log có dòng `I2C scan: 6 of 6 expected devices found`.
- Log có dòng `battery: ... mV, ... mA, ... %` với số hợp lý, lặp lại mỗi 5 giây.
- Bấm nút AI: đèn nền bật/tắt, log có `key AI`.
- Bấm Vol+ / Vol−: đèn sáng hơn / tối hơn khi đang bật, log có `key Vol+` / `key Vol-`.
- Giữ POWER 3 giây: máy tắt (khi đang cắm USB máy có thể không tắt, log sẽ ghi `still powered`).

Gửi lại toàn bộ log từ lúc bật máy, kể cả khi mọi thứ đều đạt.
