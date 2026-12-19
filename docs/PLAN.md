# Plan triển khai: ROM đọc sách mới cho Metalio E-Ink 4 Plus

Cập nhật: 2026-12-19.

File này là bản tổng hợp đầy đủ để bắt đầu viết ROM. Thông số phần cứng chi tiết nằm ở [metalio-4plus.yaml](metalio-4plus.yaml); cách cài môi trường, build và ghi máy nằm ở [../README.md](../README.md).

## 0. Trạng thái hiện tại

| Hạng mục | Trạng thái |
|---|---|
| Hướng đi | Đã chốt với chủ máy: dự án mới, dựa trên tài liệu thiết kế của hãng |
| Môi trường build | Đã cài: ESP-IDF 6.1 tại `~/esp/esp-idf-v6.1`, công cụ tại `~/.espressif` (khoảng 4,3 GB) |
| M0 (bản chẩn đoán) | **Đạt trên máy thật ngày 2026-12-18** (build và ghi từ Windows, cổng COM3) |
| Sao lưu flash gốc | Xong ngày 2026-12-18: 16.777.216 byte, SHA-256 `33F7F982B8A6B5BC1D3EC616F5E8993BFC3C60B564252CD6D6E55F3E1A21B2B4`, lưu ở `backup/metalio-backup-16MB.bin` trong thư mục dự án (log M0 ở `backup/logs/`) |
| Lưu ảnh (bóng chữ) | Chủ máy báo màn hình còn lưu ảnh chữ. Đã làm theo CrossPoint (mục 7.4): sóng lật trang 36 pha, cứ N trang một lần GC16 đầy đủ 48 pha trên mọi điểm ảnh, VCOM mức trung bình 1600 mV. Đã chạy trên máy (lật trang 489 ms, làm sạch 640 ms, không lỗi; N lưu qua lần khởi động lại); chủ máy đã thử trên máy ngày 2026-12-18 và báo hoàn tất |
| M2 | Đang làm, thẳng trên máy thật. Xong: gắn thẻ nhớ, vẽ chữ tiếng Việt (FreeType + Roboto), đọc TXT và EPUB (phần chữ) có lưu vị trí theo từng cuốn; cả 58 cuốn EPUB của chủ máy mở được. Có Thư viện để chọn sách, Mục lục chương, chữ đậm/nghiêng/tiêu đề/căn giữa theo thẻ và theo CSS của sách. Có ảnh trong sách (JPEG baseline, PNG), tên sách và tác giả ở Thư viện, menu khi đọc, màn Cài đặt (cỡ chữ, giãn dòng, lề, căn đều, làm sạch, đèn), vuốt để chuyển trang, dàn trang dần ở nền. Kế tiếp: bảng nhanh và các mục Cài đặt còn lại, ảnh loại chưa đọc được |
| M1 (panel và cảm ứng) | **Đạt ngày 2026-12-18**: hình thử đúng, cảm ứng và phím viền đúng toạ độ, có số đo waveform, core dump chạy |
| Việc kế tiếp cần máy | M2: thẻ nhớ (5.9); M3: lật trang nhanh |

## 1. Mục tiêu

Một firmware viết mới, chỉ để đọc sách:

- Hiệu năng đọc là ưu tiên số một: lật trang nhanh, cảm ứng không trễ, không khựng khi làm mới màn hình.
- Cài đặt thật ít nhưng đủ dùng; không có tính năng trang trí.
- Nút AI bật/tắt đèn nền; có profile đèn.
- Chuyển sách qua USB và Wi-Fi (tự phát hoặc vào mạng có sẵn, có QR).
- Cài được từ bất kỳ firmware nào đang có trên máy.

## 2. Quyết định đã chốt với chủ máy

| Việc | Quyết định |
|---|---|
| Cách làm | Dự án mới. Không dựa trên CrossPoint, Kaft hay Meta Page |
| "Mới hoàn toàn" | Toàn bộ ứng dụng viết mới. Riêng phần phát waveform cho panel và phần sửa lỗi ngủ của chip lấy nguyên mã của hãng (MIT). Chủ máy đã đồng ý ngày 2026-12-17 |
| Thử ROM khác | Chủ máy không cài thử ROM nào khác |
| Nút AI | Là nút BOOT vật lý (GPIO61) |
| Định dạng sách | EPUB, TXT, XTC |
| Ngôn ngữ | Mặc định tiếng Anh, đổi được sang tiếng Việt |
| Font | Roboto mặc định cho giao diện và đọc sách; nạp được font khác từ thẻ |
| Cách cài | Bộ đầy đủ ghi qua USB, không phụ thuộc firmware đang cài |
| Giả lập | **Đổi ngày 2026-12-18:** bỏ trình giả lập, viết và thử thẳng trên máy thật. Các việc ghi [SIM] ở mục 8 nay làm trên máy; không có bước so ảnh trang tự động |

## 3. Phạm vi

### 3.1 Có trong bản 1.0

- Đọc EPUB, TXT, XTC; nhớ vị trí; mục lục; đánh dấu trang; nhảy tới phần trăm.
- Thư viện dạng danh sách, có thư mục, xếp theo mới đọc hoặc theo tên.
- Chỉnh chữ: font, cỡ, giãn dòng, lề, căn đều.
- Hai chế độ lật trang: Nhanh (đen/trắng) và Nét (16 mức xám); làm sạch màn hình định kỳ và bằng tay.
- Đèn nền: bật/tắt bằng nút AI, 3 profile độ sáng + độ ấm.
- Chuyển file: USB hiện thành ổ đĩa; Wi-Fi tự phát hoặc vào mạng, có QR, trang web tải sách lên.
- Ngủ, thức, tắt máy, tự ngủ, tự tắt; mở máy vào thẳng trang đang đọc.
- Hiển thị pin, trạng thái sạc, đồng hồ.
- Giao diện Anh / Việt.

### 3.2 Không làm

AI và giọng nói, loa, micro, đọc to; Bluetooth (điều khiển lật trang, âm thanh); camera; 4G; cảm biến nghiêng (tự xoay, lắc để lật trang); xoay ngang màn hình; chế độ tối; lưới ảnh bìa; từ điển; thống kê đọc; đồng bộ đám mây, OPDS, KOReader; PDF, MOBI, AZW; cập nhật firmware qua mạng; hình nền; ứng dụng và trò chơi; ngôn ngữ ngoài Anh và Việt.

Phần cứng không dùng được giữ ở trạng thái tắt hoặc nghỉ (mục 5.13).

## 4. Kiến trúc

### 4.1 Ba lớp

```
app/     Màn hình và điều khiển: Thư viện, Đọc, Bảng nhanh, Cài đặt, Chuyển file
core/    Bộ đọc: EPUB / TXT / XTC -> dàn trang -> ảnh trang
board/   Phần cứng: panel, phím, cảm ứng, đèn, pin, thẻ nhớ, USB, Wi-Fi, nguồn
```

`core/` và `app/` không gọi trực tiếp ESP-IDF. Chúng chỉ nói chuyện với phần cứng qua một giao diện duy nhất (`platform.h`): vẽ một vùng với một chế độ làm mới, nhận sự kiện phím/chạm, đặt đèn, đọc pin và giờ, đọc/ghi file, ngủ/tắt, bật/tắt mạng. Giao diện này có hai bản cài đặt: `board/` cho máy thật và `sim/` cho Mac.

### 4.2 Cấu trúc thư mục

```
firmware/
  main/                 app_main, nối các lớp
  components/
    board/              phần cứng viết mới (C)
    vendor_epd/         mã hãng giữ nguyên: EPDiy cho S31, TPS65185, waveform, s31_sleep (kèm giấy phép)
    core/               bộ đọc (C++17)
    app/                màn hình và bộ vẽ giao diện (C++17)
    third_party/        thư viện bên ngoài (mục 4.5)
  assets/               Roboto, chuỗi Anh/Việt, biểu tượng
sim/                    bản chạy trên Mac: xuất PNG và cửa sổ
tests/                  test trên máy tính, sách mẫu sinh bằng script
docs/                   plan, dữ liệu phần cứng
```

### 4.3 Luồng việc

| Luồng | Việc | Ghi chú |
|---|---|---|
| Nhập | Đọc phím và cảm ứng mỗi 10 ms, đưa sự kiện vào hàng đợi | Ưu tiên cao nhất; không bao giờ chờ màn hình |
| Giao diện | Xử lý sự kiện, quyết định vẽ gì | |
| Dựng trang | Dàn trang và vẽ sẵn các trang trước/sau vào bộ đệm | Chạy nền, huỷ được |
| Panel | Nhận khung hình, chọn waveform, bật/tắt nguồn panel | Một luồng duy nhất được chạm vào panel |
| Lưu trữ | Ghi vị trí đọc, chỉ mục, cài đặt | Ghi an toàn: file tạm rồi đổi tên |
| Mạng | Wi-Fi và máy chủ web | Chỉ tồn tại khi mở màn Chuyển file |

### 4.4 Thiết kế cho tốc độ

- **Ảnh trang dựng sẵn trong PSRAM.** Một trang đen/trắng 684×1216 khoảng 104 KB. Giữ sẵn trang hiện tại, vài trang sau và vài trang trước. Lật trang chỉ còn chép bộ đệm rồi phát waveform.
- **Chạm được xếp hàng** khi màn hình đang vẽ; nhiều lần chạm liên tiếp gộp lại, không mất và không dồn ứ.
- **Chỉ mục dàn trang lưu trên thẻ**, khoá theo (sách, font, cỡ, giãn dòng, lề, căn đều). Mở lại sách và nhảy trang không phải dàn lại.
- **Mở máy vào thẳng trang đang đọc:** khi tắt lưu ảnh trang cuối; khi bật vẽ lại ngay rồi mới nạp sách ở nền.
- **Nguồn panel giữ vài giây** sau mỗi khung hình để lần lật kế tiếp không phải bật lại.
- **CPU 320 MHz khi vẽ, 53 MHz khi rỗi** (theo hãng).
- **Không dùng LVGL.** Giao diện vẽ thẳng vào bộ đệm, chỉ làm mới vùng thay đổi.
- **Wi-Fi tắt hẳn** trừ khi mở màn Chuyển file.

### 4.5 Thư viện bên ngoài

| Việc | Thư viện | Giấy phép |
|---|---|---|
| Điều khiển panel | EPDiy bản hãng đã chỉnh cho S31 | LGPL-3.0 (gốc), phần của hãng MIT |
| Giải nén ZIP | miniz | MIT |
| Đọc XML/XHTML | expat | MIT |
| Dựng chữ TTF/OTF | FreeType (cần hinting cho chữ đen/trắng) | FTL |
| Giải mã JPEG/PNG | stb_image | Public domain / MIT |
| Mã QR | qrcodegen | MIT |
| USB ổ đĩa | esp_tinyusb | Apache-2.0 / MIT |
| Font | Roboto | Giấy phép mở; ghi rõ bản và giấy phép khi nhúng |

## 5. Hạng mục phần cứng (`board/`)

Nguồn chuẩn cho mọi con số: `config.h` và tài liệu nguồn của hãng, đã chép vào mục `vendor_design` của file dữ liệu.

| # | Hạng mục | Việc phải làm | Mốc |
|---|---|---|---|
| 5.1 | Khởi động và nguồn | Bus I2C (SDA0/SCL1, 100 kHz như hãng, có khoá); bộ mở rộng IO: ghi mức ra trước, đổi hướng sau; bật nguồn màn hình (P0.5) và nguồn chung (P1.4); chờ 80 ms; USB về chế độ nạp/log | M0 |
| 5.2 | Phím | BOOT (GPIO61), Vol+, Vol−, POWER qua bộ mở rộng IO, có ngắt GPIO2; chống dội 30 ms; phân biệt bấm ngắn / giữ (BOOT 500 ms, POWER 3 s) | M0, M1 |
| 5.3 | Cảm ứng | FT6336U: reset qua P1.2 (thấp 10 ms, chờ 300 ms); đọc 2 điểm; đổi toạ độ sang màn hình dọc; chạm, vuốt, giữ; 3 phím viền HOME/PREV/NEXT (y ≈ 1600, x = 100/200/300, sai số 30). Chỉ đọc và ghi log phiên bản firmware cảm ứng, không tự nâng cấp | M1 |
| 5.4 | Panel | Đưa mã hãng vào: EPDiy, TPS65185, waveform. Bốn kiểu làm mới: nhanh (DU), nét (GL16 rút gọn), sạch (GC16 toàn màn hình), theo vùng cho giao diện. Ghi thời gian chép / bật nguồn / vẽ của mỗi khung hình | M1 |
| 5.5 | VCOM | Đọc hiệu chỉnh của tấm panel từ chip Bluetooth audio (UART1 TX39/RX38, 115200, `AT+RDATA=470`, bản ghi `V1\|-mV\|panel`); hợp lệ trong 1000–3000 mV; không đọc được thì dùng 1600 mV, mức "trung bình" trong ba mức 1200 / 1600 / 2000 của hãng (chủ máy chọn; CrossPoint dùng 1200) | M1 |
| 5.6 | Đèn nền | PWM 20 kHz 10-bit trên GPIO6 (lạnh) và GPIO7 (ấm); trần 10% duty mỗi kênh; đường cong độ sáng theo cảm nhận; trộn lạnh/ấm; tắt trước khi cắt nguồn, bật lại sau khi khung hình vẽ xong | M0, M4 |
| 5.7 | Pin và sạc | BQ27220: điện áp, dòng; phần trăm tính theo đường cong xả của hãng; CX25601N: trạng thái sạc, có cắm USB hay không, dòng sạc 1000 mA như hãng; tự tắt khi pin cạn | M0, M6 |
| 5.8 | Đồng hồ | PCF8563: đọc/ghi giờ. Đặt giờ tự động từ trình duyệt khi tải sách lên, không cần máy chủ giờ | M5 |
| 5.9 | Thẻ nhớ | SDMMC 4-bit, 20 MHz như hãng (nhận thẻ ở 400 kHz, không được thì 100 kHz), FAT32, tên file dài UTF-8; unmount và kéo chân về 0 trước khi ngủ; không hỗ trợ rút nóng | M2 |
| 5.10 | USB | Mặc định là cổng nạp/log. Chế độ ổ đĩa: GPIO36 xuống thấp, TinyUSB tốc độ cao, ứng dụng nhả thẻ trong lúc máy tính dùng | M5 |
| 5.11 | Wi-Fi | Tự phát (AP) và vào mạng (STA); công suất phát tối đa 12 dBm; tắt hẳn khi rời màn Chuyển file | M5 |
| 5.12 | Nguồn và ngủ | CPU 320/53 MHz, giữ mức cao 1,5 s sau thao tác cuối; ngủ light sleep theo lát ≤ 60 s bằng trình tự của hãng (chuyển clock PSRAM, kéo bus panel và thẻ về 0 rồi giữ, cắt P0.5, giữ P1.4); thức bằng POWER hoặc BOOT; tắt nguồn bằng 15 xung trên P1.3 | M6 |
| 5.13 | Phần không dùng | Loa (P0.4) luôn tắt; cảm biến nghiêng đưa về nghỉ và nhả đường ngắt chung; modem 4G, camera, I2S không khởi tạo; chip Bluetooth audio chỉ dùng để đọc VCOM lúc khởi động | M1, M6 |
| 5.14 | Rung | Mô-tơ P0.3, xung 35/50/70 ms; mặc định tắt | M4 |
| 5.15 | Chẩn đoán | Phân vùng core dump; lưu lý do treo ra thẻ; log hiệu năng bật/tắt được khi build | M1, M7 |

## 6. Hạng mục bộ đọc (`core/`)

| # | Hạng mục | Việc phải làm |
|---|---|---|
| 6.1 | ZIP | Đọc mục lục file, giải nén theo dòng, không nạp cả file vào RAM |
| 6.2 | EPUB: cấu trúc | `container.xml` → OPF (tên sách, tác giả, bìa, thứ tự chương) → mục lục (EPUB 3 nav, dự phòng NCX của EPUB 2) |
| 6.3 | EPUB: nội dung | XHTML → đoạn, tiêu đề, đậm, nghiêng, danh sách, trích dẫn, xuống dòng, ký tự thực thể; bảng hiển thị thành các dòng chữ |
| 6.4 | EPUB: kiểu dáng | Tập con CSS: đậm/nghiêng, căn lề, thụt đầu dòng, ngắt trang. Bỏ qua phần còn lại |
| 6.5 | Ảnh | JPEG/PNG trong sách và ảnh bìa; thu nhỏ vừa trang; chuyển sang 16 mức xám hoặc đen/trắng có dither; giới hạn kích thước để không hết bộ nhớ |
| 6.6 | TXT | UTF-8 (có hoặc không BOM), UTF-16; đọc theo dòng, không nạp cả file; nhận biết dòng tiêu đề chương đơn giản |
| 6.7 | XTC | Đọc phần đầu và bảng trang; hiện trang ảnh 1-bit và 2-bit; canh giữa hoặc co giãn khi khác cỡ màn hình. Đặc tả lấy từ `lib/Xtc` của CrossPoint (MIT) |
| 6.8 | Font | FreeType; Roboto 4 kiểu (thường, đậm, nghiêng, đậm nghiêng) nhúng sẵn; font TTF/OTF trong `/fonts` trên thẻ; bộ đệm nét chữ trong PSRAM; ô vuông cho ký tự thiếu |
| 6.9 | Chữ tiếng Việt | Chuẩn hoá Unicode về dạng dựng sẵn (NFC) để dấu không lệch; kiểm đủ mọi chữ có dấu |
| 6.10 | Ngắt dòng | Theo khoảng trắng và dấu câu; căn đều hai bên; thụt đầu dòng; khoảng cách đoạn; không để dòng lẻ đầu/cuối trang khi tránh được |
| 6.11 | Dàn trang | Theo từng chương; đếm tổng số trang ở nền; lưu chỉ mục lên thẻ |
| 6.12 | Vẽ trang | Ra ảnh 1-bit (Nhanh) hoặc 4-bit khử răng cưa (Nét); dòng trạng thái: chương hoặc tiến độ, pin, giờ |
| 6.13 | Vị trí đọc | Mốc = (chương, vị trí ký tự), không phụ thuộc cỡ chữ; lưu sau mỗi lần lật trang, ghi an toàn |
| 6.14 | Điều hướng | Mục lục, đánh dấu trang (thêm, xoá, danh sách), nhảy tới phần trăm, trang trước/sau qua ranh giới chương |
| 6.15 | Thư viện | Quét thẻ (đệ quy, bỏ thư mục ẩn); đọc tên sách/tác giả khi cần; lưu chỉ mục; mã sách = băm của đường dẫn và kích thước |

## 7. Hạng mục ứng dụng (`app/`)

### 7.1 Màn hình

| Màn hình | Nội dung |
|---|---|
| Khởi động | Vẽ ảnh trang cuối đã lưu rồi mở lại sách; chưa có sách thì vào Thư viện |
| Thư viện | Danh sách: tên sách, tác giả, phần trăm đã đọc; thư mục; xếp theo mới đọc / tên; giữ một mục để xem thông tin hoặc xoá |
| Đọc | Trang sách và dòng trạng thái |
| Bảng nhanh | Mở khi chạm giữa trang: cỡ chữ −/+, độ sáng, độ ấm, mục lục, đánh dấu, nhảy tới %, làm sạch màn hình, về Thư viện, vào Cài đặt |
| Cài đặt | Một trang, 5 nhóm (mục 7.3) |
| Chuyển file | Chọn: tự phát Wi-Fi / vào mạng có sẵn / USB; hiện QR và địa chỉ; trạng thái file đang nhận |
| Bàn phím | Chỉ để nhập mật khẩu Wi-Fi: chữ, số, ký hiệu |
| Ngủ | Giữ nguyên trang đang đọc, thêm biểu tượng ngủ ở góc (không nháy cả màn hình) |
| Tắt máy | Ảnh bìa sách đang đọc hoặc dòng chữ "Powered off" |
| Thông báo | Pin yếu, thẻ lỗi, file hỏng, không vào được mạng |

Trang web chuyển file (chạy trên điện thoại/máy tính): chọn nhiều file để tải lên, xem danh sách, xoá, tạo thư mục; tự gửi giờ hiện tại cho máy.

### 7.2 Phím và chạm

| Điều khiển | Khi đọc | Trong danh sách / menu | Khi ngủ |
|---|---|---|---|
| Nút AI, bấm ngắn | Mở / đóng menu | Lùi một cấp | Thức (nếu chọn "Phím bất kỳ") |
| Nút AI, giữ 0,5 s | Bật/tắt đèn | Bật/tắt đèn | — |
| Vol+ | Trang trước | Lên | — |
| Vol− | Trang sau | Xuống | — |
| POWER, bấm ngắn | Ngủ | Ngủ | Thức |
| POWER, giữ 3 s | Tắt máy | Tắt máy | Tắt máy |
| PREV / NEXT (viền) | Trang trước / sau | Trang danh sách trước / sau | — |
| HOME (viền), chạm | Về Thư viện | Quay lại | — |
| HOME (viền), giữ | Làm sạch màn hình | Làm sạch màn hình | — |
| Vuốt trái / phải | Trang sau / trước | Trang danh sách sau / trước | — |

Vùng chạm khi đọc, chọn trong Nâng cao:

- **Kiểu A (mặc định):** 1/3 trái = trang trước, 1/3 giữa = bảng nhanh, 1/3 phải = trang sau.
- **Kiểu B (một tay):** cả màn hình = trang sau; dải hẹp bên trái = trang trước; dải trên cùng = bảng nhanh.

### 7.3 Cài đặt

Lưu trong flash của máy (NVS), không mất khi đổi thẻ.

| Nhóm | Mục | Lựa chọn | Mặc định |
|---|---|---|---|
| Đọc | Font | Roboto, font trên thẻ | Roboto |
| | Cỡ chữ | 24–64 px, bước 2 | 36 px |
| | Giãn dòng | 1,0–2,0, bước 0,1 | 1,3 |
| | Lề | Hẹp / Vừa / Rộng (16 / 32 / 48 px) | Vừa |
| | Căn đều | Bật / Tắt | Bật |
| Màn hình | Lật trang | Nhanh / Nét | Nhanh |
| | Làm sạch sau | Tắt / 1 / 5 / 10 / 15 / 20 / 30 / 40 trang | 15 (như CrossPoint) |
| | Dòng trạng thái | Bật / Tắt | Bật |
| Đèn | Profile Ngày | Sáng 0–100, ấm 0–100 | 60 / 20 |
| | Profile Tối | như trên | 40 / 60 |
| | Profile Đêm | như trên | 15 / 90 |
| Máy | Ngôn ngữ | English / Tiếng Việt | English |
| | Tự ngủ | 5 / 10 / 30 phút / Không | 5 phút |
| | Tự tắt sau khi ngủ | 30 phút / 1 giờ / 3 giờ / 24 giờ | 30 phút |
| | Chuyển file | (mở màn Chuyển file) | |
| | Thông tin máy | Phiên bản, dung lượng thẻ, pin (mV), VCOM đang dùng | |
| Nâng cao | Đảo Vol+ / Vol− | Bật / Tắt | Tắt |
| | Nút AI | Đèn / Làm sạch màn hình / Không dùng | Đèn |
| | Vùng chạm | Kiểu A / Kiểu B | A |
| | Rung | Tắt / Bật | Tắt |
| | Đặt lại cài đặt | | |

Các con số mặc định ở trên là điểm khởi đầu, sẽ chỉnh lại sau khi nhìn trên máy thật.

### 7.4 Cách làm mới màn hình

| Tình huống | Kiểu làm mới |
|---|---|
| Lật trang, chế độ Nhanh | DU đen/trắng, chỉ điểm ảnh thay đổi |
| Lật trang, chế độ Nét | GL16 rút gọn, chữ khử răng cưa |
| Lật trang, kiểu CrossPoint (đang dùng trong bản thử, đã chạy trên máy) | GC16 rút gọn 36 pha của hãng, sửa như CrossPoint: điểm ảnh đổi màu đi theo bảng, điểm ảnh giữ nguyên không chớp, trắng và đen giữ nguyên được ấn thêm hai pha cùng màu. 489 ms |
| Sau N trang; khung đầu tiên sau khi bật máy; sau một lần vẽ lỗi; khi vào hoặc ra khỏi sách; khi làm sạch bằng tay | GC16 đầy đủ 48 pha trên mọi điểm ảnh, kể cả điểm ảnh không đổi (640 ms). Bảng này đưa điểm ảnh giữ nguyên qua màu đối diện rồi về lại, nên không chạy pha xoá đen/trắng riêng |
| Menu, bảng nhanh, bàn phím | DU theo vùng thay đổi |
| Ảnh và bìa sách | GC16 |

Hai dòng CrossPoint lấy từ `EpdiyDriver.cpp` của `maxvoltar/freeink-sdk` (nhánh `kaft`, commit f51e4f3) và bản EPDiy của nó (`Free-Ink/epdiy`, nhánh `esp32s31`, commit 76d3793). CrossPoint ghi rằng vẽ lại chỉ các điểm ảnh thay đổi để lại vết của khung trước, và DU để lại bóng khi thay đổi quá một phần tư màn hình. M3 vẫn đo chế độ Nhanh (DU) và Nét (GL16); nếu chúng để lại bóng chữ thì giữ kiểu CrossPoint làm mặc định.

Số pha của DU (20 theo hãng; thử 14, 10, 8) chọn ở M3 theo số đo và mắt nhìn.

### 7.5 Dữ liệu trên thẻ nhớ

```
/                 sách ở bất kỳ đâu trên thẻ đều được quét
/books/           nơi lưu sách tải lên qua Wi-Fi
/fonts/           font TTF/OTF thêm
/.ro-m4p/         dữ liệu của ROM (tái tạo được, trừ vị trí đọc và đánh dấu)
    library.idx       chỉ mục thư viện
    books/<mã>/       vị trí đọc, đánh dấu, chỉ mục dàn trang
    resume.bin        ảnh trang cuối để mở máy nhanh
    crash/            lý do treo
```

### 7.6 Bố cục flash

| Vùng | Địa chỉ | Kích thước |
|---|---|---|
| Bootloader | 0x2000 | |
| Bảng phân vùng | 0x8000 | |
| nvs (cài đặt) | 0x9000 | 24 KB |
| phy_init | 0xF000 | 4 KB |
| ota_0 (firmware, ngăn 1) | 0x10000 | 6 MB |
| ota_1 (firmware, ngăn 2) | 0x610000 | 6 MB |
| otadata (ngăn nào được khởi động) | 0xC10000 | 8 KB |
| coredump | 0xFF0000 | 64 KB |

Flash DIO 80 MHz như firmware hãng. Hai ngăn firmware (từ 2026-12-18) để máy tự cập nhật từ thẻ nhớ: bản mới ghi vào ngăn đang không chạy. Nạp qua cáp vẫn ghi app vào 0x10000, nhưng phải ghi kèm `build/ota_data_initial.bin` vào 0xC10000 (lệnh `idf.py flash` tự làm), nếu không máy có thể vẫn khởi động bản cũ ở ngăn 2.

## 8. Các mốc và việc cụ thể

Ký hiệu: **[SIM]** làm và thử trên Mac; **[MÁY]** cần chủ máy ghi máy và gửi log. Việc [SIM] không chờ máy thật. Việc [MÁY] của một mốc chỉ bắt đầu khi mốc phần cứng trước đó đã đạt.

### M0 — Chẩn đoán phần cứng

- [x] Cài ESP-IDF 6.1; khung dự án; build ra `.bin` cho esp32s31.
- [x] Bản chẩn đoán: I2C, bộ mở rộng IO, phím, pin, đèn; không đụng panel.
- [x] **[MÁY]** Sao lưu flash 16 MB.
- [x] **[MÁY]** Ghi M0, gửi log.

Kết quả đo ngày 2026-12-18: 6/6 chip I2C; pin 4337–4345 mV khi cắm sạc ở 100% (cao hơn mốc 4211 mV của đường cong xả); giữ POWER 3 giây tắt được máy kể cả khi đang cắm USB; bật lại bằng POWER khoảng 1 giây. Firmware gốc dùng bố cục nvs / otadata / app0 / app1 / spiffs / coredump.

Đạt khi: `IO expander: ok`; tìm thấy 6/6 chip I2C; pin có số hợp lý; nút AI bật/tắt đèn; Vol± đổi độ sáng; giữ POWER 3 giây tắt máy.

### M1 — Panel và cảm ứng [MÁY]

- [x] Đưa mã hãng vào `vendor_epd/`, giữ nguyên, kèm giấy phép; ghi rõ commit nguồn (`firmware/components/vendor_epd/README.md`).
- [x] Bật PSRAM (octal, 200 MHz).
- [x] Khởi tạo panel theo trình tự của hãng; đọc VCOM (5.5). Máy này không có bản ghi hiệu chỉnh nên dùng mức mặc định (1600 mV từ 2026-12-18).
- [x] Hình thử: xoá trắng, 16 dải xám, một trang chữ, viền 2 px. Chủ máy xác nhận ngày 2026-12-18: đủ 16 mức xám, chữ đúng chiều, hình căn chỉnh đúng, dấu chạm đúng chỗ.
- [x] Ghi log cho từng kiểu làm mới: số pha, thời gian bật nguồn, thời gian vẽ.
- [x] Driver cảm ứng và phím viền; in toạ độ ra log và vẽ dấu tại điểm chạm. Chủ máy đã chạm thử: bốn góc, giữa và ba phím viền (HOME 100, PREV 200, NEXT 300 tại y = 1600) đều đúng toạ độ.
- [x] Sự kiện phím có bấm ngắn / giữ.
- [x] Phân vùng core dump hoạt động: thử treo có chủ đích lưu được 6272 byte, đọc lại đúng checksum sau khi khởi động lại.

Số đo ngày 2026-12-18 (bản thử M1, toàn màn hình, CPU 320 MHz, log ở `backup/logs/m1-benchmark.txt`):

| Waveform | Số pha | Thời gian vẽ |
|---|---|---|
| DU | 8 | 101 ms |
| DU | 14 | 177 ms |
| DU | 20 | 252 ms |
| GL16 8 mức xám | 30 | 378 ms |
| GC16 rút gọn | 36 | 454 ms |
| GL16 rút gọn | 37 | 467 ms |
| GC16 / GL16 đầy đủ | 48 | 605 ms |

Một pha mất khoảng 12,6 ms. Mỗi lần vẽ cộng thêm 26 ms tính điểm ảnh thay đổi, 8 ms chép bộ đệm, và 42–49 ms bật nguồn panel nếu nguồn đang tắt. Xoá sạch màn hình (3 chu kỳ đen/trắng) mất khoảng 820 ms.

Điều khiển bản thử từ máy tính: `python tools/serial_cmd.py COM3 out.txt "b:34"` chạy phép đo; `+` và `-` đổi hình thử.

Đạt khi: hình thử hiện đúng, không sọc, không lệch; chạm 4 góc và 3 phím viền cho toạ độ đúng; có số thời gian một pha waveform.

### M2 — Bộ đọc

Đã bỏ trình giả lập (xem bảng quyết định); các mục [SIM] dưới đây làm và thử thẳng trên máy.

- [x] Vẽ chữ, phần đầu (`firmware/main/font.c`): FreeType 2.13 (thành phần `espressif/freetype`), Roboto Regular nhúng sẵn (Apache-2.0, `firmware/main/fonts/`), bộ đệm nét chữ trong PSRAM, chữ khử răng cưa bằng hai mức xám 3 và 5 như CrossPoint. Chưa làm: ba kiểu đậm/nghiêng, font trên thẻ, chuẩn hoá NFC (chữ tách dấu hiện đang vẽ bằng dấu rời của font).
- [x] TXT, phần đầu (`firmware/main/reader.c`): UTF-8, đọc theo khối 4 KB, ngắt dòng theo từ, căn đều, cắt từ quá dài, dàn trang cả file lúc mở (văn bản mẫu 27 KB: 28 trang trong 156 ms), dòng trạng thái trang/tổng/%. Lật bằng phím, phím viền và chạm nửa trái/phải; vị trí đọc lưu trong NVS, khởi động lại về đúng trang (đã thử). Thẻ của chủ máy chỉ có EPUB nên đang thử bằng văn bản mẫu nhúng (`tools/make_sample_txt.py`). Chưa làm: UTF-16, nhận biết tiêu đề chương, lưu chỉ mục trang lên thẻ.
- [x] ZIP và EPUB, phần chữ (`firmware/main/zip.c`, `epub.c`): mục lục ZIP trong RAM, giải nén theo dòng bằng tinfl trong ROM; `container.xml` → OPF → thứ tự đọc; XHTML → văn bản (đoạn, ký tự thực thể, bỏ `head`/`style`/`script`), mỗi chương sang trang mới. Sách được chuyển một lần thành `/.ro-m4p/books/<mã>/text-v1.txt`; bảng trang (`pages.idx`) và vị trí đọc (`pos`) lưu cùng thư mục. Đã mở lần lượt cả 58 cuốn EPUB trên thẻ của chủ máy, không lỗi (log `backup/logs/m2-epub-all-books.txt`): chuyển trung bình 1,1 s (lâu nhất 8 s), dàn trang trung bình 0,9 s (lâu nhất 6,3 s cho 10.138 trang), mở lại từ bảng trang đã lưu 4 ms. Bấm ngắn POWER mở cuốn kế tiếp trong `/books` (tạm, tới khi có Thư viện).
- [x] Mục lục EPUB (6.2): lấy từ NCX, không có thì từ tài liệu nav, không có nữa thì đánh số các phần; lưu thành `toc` cạnh bản chữ (bản chữ nay là `text-v2.txt`, bản v1 bị xoá khi mở lại sách). Khi đọc, chạm 1/3 giữa màn hình mở Mục lục (tạm, tới khi có bảng nhanh); chạm một mục để nhảy tới. Đã thử trên máy.
- [x] Thư viện, bản đầu (7.1): danh sách sách trong `/books` xếp theo tên file, 10 cuốn mỗi trang, phần trăm đã đọc, chạm để mở; HOME khi đọc = về Thư viện, HOME trong Thư viện = quay lại sách. Chữ giao diện vẽ bằng Roboto (`firmware/main/gfx.c`), bộ đệm nét chữ giữ nhiều cỡ. Đã thử trên máy (log `backup/logs/m2-library-toc.txt`). Chưa làm: tên sách/tác giả từ OPF, thư mục con, sách ngoài `/books`, xếp theo mới đọc, xem thông tin/xoá.
- [x] Đậm, nghiêng, tiêu đề theo thẻ (6.3): Roboto đủ 4 kiểu nhúng sẵn; `b`/`strong`, `i`/`em`/`cite`, `h1`–`h6` (h1–h2 cỡ 48 px, h3 trở xuống 40 px, luôn đậm, không căn đều). Bản chữ nay là `text-v3.txt` có mã kiểu chữ (xem `reader.h`); bảng trang lưu thêm kiểu chữ ở đầu mỗi trang. Đã chuyển lại cả 58 cuốn trên máy, không lỗi (log `backup/logs/m2-styles-all-books.txt`): 48 cuốn có thẻ tiêu đề, 52 cuốn có đậm hoặc nghiêng, 3 cuốn không có kiểu nào theo thẻ.
- [x] Kiểu dáng theo CSS (6.4), phần đầu (`firmware/main/epub.c`): đọc mọi file CSS trong manifest và thuộc tính `style`; hiểu `font-weight`, `font-style`, `text-align: center`, `font-size`. Chỉ nhận bộ chọn đơn (`thẻ`, `.lớp`, `thẻ.lớp`); bộ chọn nhiều phần (`div.x p`), có `:`, `[`, `#` và khối `@` bị bỏ qua. Khối có cỡ chữ từ 1,2 lần (từ 1,6 lần) thành tiêu đề nhỏ (lớn), nhưng chỉ khi nó còn căn giữa hoặc đậm, vì có sách đặt cỡ lớn cho cả phần chữ thường. Đoạn căn giữa dùng mã mới `\x07`; bản chữ nay là `text-v5.txt`. Đã chuyển lại cả 58 cuốn trên máy, không lỗi (log `backup/logs/m2-css-all-books.txt`): 54 cuốn có tiêu đề (bộ HP 1–7 từ 0 lên 22–81 tiêu đề mỗi cuốn), 55 cuốn có đoạn căn giữa. Còn 4 cuốn không có tiêu đề nào và "Đời Sống Bí Ẩn Của Cây" chỉ có 1 (tiêu đề chương của nó đặt bằng bộ chọn `div.h1 p`); mục lục của các cuốn này vẫn dùng được. Chưa làm: thụt đầu dòng, căn phải, ngắt trang theo CSS, kế thừa kiểu từ khối cha (ví dụ `div` căn giữa chứa `p`).
- [x] Tên sách và tác giả (6.2): lấy `dc:title`, `dc:creator` từ OPF lúc chuyển sách, lưu thành file `meta` cạnh bản chữ; Thư viện hiện tên sách và tác giả (sách chưa mở lần nào vẫn hiện tên file).
- [x] Ảnh trong sách (6.5), phần đầu (`firmware/main/image.c`): thẻ `img` và `image` (SVG) thành một dòng ảnh trong bản chữ (mã `\x08`, kèm kích thước, nên dàn trang không phải giải mã ảnh); bản chữ nay là `text-v6.txt`. JPEG giải mã bằng TJpgDec trong ROM (chỉ baseline 3 thành phần màu), PNG bằng bộ đọc tự viết trên tinfl của ROM (không xen kẽ). Ảnh thu nhỏ cho vừa bề rộng và một trang (không phóng to), 16 mức xám có dither. Trên 58 cuốn (log `backup/logs/m2-images-all-books.txt`): 1341 ảnh nhận được, 327 ảnh bỏ qua (JPEG luỹ tiến hoặc xám, PNG xen kẽ, ảnh rất nhỏ); 49 lần vẽ không lỗi. Bìa cỡ 1100x1500 mất 1,5-2,5 giây để giải mã. Chưa làm: JPEG luỹ tiến, bộ đệm ảnh đã thu nhỏ, bìa cho màn hình tắt máy.
- [x] Dàn trang dần (`reader.c`): mở sách chỉ dàn tới trang đang đọc, phần còn lại làm trong vòng lặp chính lúc rảnh (30 ms mỗi vòng) rồi mới lưu bảng trang; khi chưa xong dòng trạng thái chưa có tổng số trang, phần trăm tính theo vị trí byte. Cuốn 1 MB: trang đầu hiện ngay sau khi chuyển sách, dàn xong sau khoảng 1,5 giây.
- [x] Menu khi đọc và Cài đặt, bản đầu (`main.c`, theo menu trong sách và danh sách cài đặt của CrossPoint): chạm giữa trang mở Menu (Mục lục, Thư viện, Cài đặt, Làm sạch màn hình, Đèn); Thư viện có nút Cài đặt ở góc trên phải. Cài đặt có: cỡ chữ 28-52 px, giãn dòng 1,1-1,6, lề Hẹp/Vừa/Rộng, căn đều, làm sạch sau N trang, độ sáng và độ ấm đèn; lưu NVS; đổi cỡ chữ / giãn dòng / lề thì dàn trang lại và giữ chỗ đang đọc. Chưa có các mục còn lại của 7.3 (font, lật trang Nhanh/Nét, profile đèn, ngôn ngữ, tự ngủ, nâng cao).
- [x] Vuốt (7.2): vuốt sang trái hoặc lên = trang sau, sang phải hoặc xuống = trang trước, cả khi đọc lẫn trong Thư viện và Mục lục. Chạm nay báo lúc nhả tay. Chưa thử được bằng lệnh qua cổng log; chờ chủ máy thử.
- [x] Màn hình chính (theo màn Home của CrossPoint, do chủ máy yêu cầu ngày 2026-12-18): trên là 5 cuốn đọc gần đây kèm ảnh bìa và tiến độ, cuốn mới nhất lớn hơn (bìa 250x366, bốn cuốn còn lại 139x204); dưới là 4 nút có biểu tượng: Thư viện, Quản lý file, Chuyển file, Cài đặt. Phím HOME khi đọc về màn hình chính; HOME lần nữa về lại trang sách. Danh sách gần đây lưu ở `/.ro-m4p/recent.txt`; ảnh bìa thu nhỏ (ảnh đầu tiên của sách) lưu thành `cover-big.g8`, `cover-small.g8` trong thư mục dữ liệu của sách, tạo một lần khi màn hình chính cần.
- [x] Quản lý file: duyệt thư mục trên thẻ (bỏ thư mục ẩn), mở sách EPUB/TXT ở bất kỳ thư mục nào. Chưa có xoá, đổi tên.
- [ ] Chuyển file: xem M5 bên dưới (đã viết, chờ thử với trình duyệt).
- [x] Cài đặt, bản hai (theo SettingsList của CrossPoint): chia nhóm Đọc sách / Màn hình / Đèn / Phím / Máy; mục bật-tắt là nút gạt, đổi ngay khi chạm; mục nhiều lựa chọn có giá trị và mũi tên, chạm thì mở pop-up danh sách để chọn; Thông tin máy mở pop-up xem. Mục mới: Hiện ảnh trong sách, Dòng trạng thái, Đảo Vol+ / Vol−. Các cài đặt được ghi vào log lúc khởi động.
- [x] Cỡ và phông chữ giao diện (chủ máy yêu cầu 2026-12-18): Cài đặt › Hiển thị có "Cỡ chữ giao diện" Nhỏ / Vừa / Lớn (100 / 115 / 130%, mặc định Vừa vì cỡ cũ hơi nhỏ) — chữ và chiều cao các dòng cùng phóng theo, số dòng mỗi trang tự tính; và "Phông chữ giao diện": Roboto có sẵn hoặc một file TTF/OTF trong thư mục `fonts` của thẻ (tối đa 9 file, mỗi file tối đa 8 MB, nạp vào PSRAM; ký tự phông đó thiếu thì lấy của Roboto). Đã thử đổi cỡ và mở pop-up phông qua cổng log; chưa nhìn trên máy.
- [x] Thư mục trên thẻ: lúc bật máy tạo `books`, `fonts`, `waiting_screen`, `.ro-m4p` nếu chưa có.
- [x] Icon màn hình chính vẽ lại (88 px, nét tròn, khử răng cưa): sách dựng, thư mục, hai mũi tên, bánh răng. Sinh bằng `tools/make_icons.py` ra `main/icons.h`.
- [x] Cài đặt chia bốn nhóm: Hệ thống, Đọc sách, Hiển thị, Màn hình ngủ; mở Cài đặt thấy danh sách nhóm, chạm để vào, HOME để ra.
- [x] Ngủ (bản đơn giản, chưa phải light sleep của M6): giữ POWER 3 giây, hoặc không thao tác trong "Tự ngủ sau" (5/10/15/30/60 phút hoặc Không, mặc định 10), máy hiện màn hình ngủ, tháo thẻ rồi tắt nguồn; bấm POWER là bật lại vào đúng trang. "Hình khi ngủ": ảnh PNG/JPEG ngẫu nhiên trong `waiting_screen` (không có thì bìa sách), bìa sách đang đọc, hoặc giữ trang đang đọc kèm nhãn. Đã thử 2026-12-18: lệnh `z` hiện bìa HP 1 rồi máy tắt hẳn dù đang cắm USB. Chưa thử: ảnh trong `waiting_screen`, tự ngủ theo giờ.
- [x] Ngủ, bản hai (chủ máy yêu cầu 2026-12-18): phím nguồn luôn là phím ngủ / thức. Bấm một lần: hiện màn hình ngủ, tắt đèn, máy vẫn có điện và chỉ chờ phím nguồn (cảm ứng, phím khác không đánh thức); bấm lần nữa: hiện lại trang ngay. Ngủ quá "Tắt nguồn sau khi ngủ" (Ngay / 10 / 30 / 60 phút / 3 giờ, mặc định 30 phút) thì tháo thẻ và tắt nguồn hẳn; lúc đó bấm phím nguồn là máy khởi động lại vào đúng trang. Trong lúc ngủ CPU vẫn chạy (chưa có light sleep, thuộc M6) nên vẫn tốn pin như lúc chờ. Hình khi ngủ (ảnh trong `waiting_screen` hoặc bìa sách) được phóng hoặc thu cho phủ kín màn hình, phần thừa cắt đều hai phía. Đã thử qua cổng log: ngủ / thức bằng lệnh `z`, bìa HP 1 (483x726) và một ảnh PNG 900x600 trong `waiting_screen`. Chưa thử: bấm phím nguồn thật, tự tắt sau khi ngủ.
- [x] Thêm cài đặt ngủ (2026-12-18): "Thức dậy bằng" (Phím nguồn / Phím bất kỳ: thêm Vol+, Vol−, AI; cảm ứng vẫn không đánh thức), "Cách hiện ảnh" (Cắt kín màn hình / Hiện cả ảnh trên nền trắng), "Thứ tự ảnh" (Ngẫu nhiên / Lần lượt, số thứ tự lưu trong NVS `sleep_idx`). Đã thử qua cổng log: đổi từng mục, ngủ / thức với bìa sách ở cả hai cách hiện. Chưa thử: thức bằng phím Vol / AI thật, thứ tự lần lượt với nhiều ảnh trong `waiting_screen`.
- [x] Ngôn ngữ giao diện (Cài đặt › Hệ thống › "Ngôn ngữ (Language)"): Tiếng Việt, English. Chữ trong mã nguồn là tiếng Việt; `lang.c` giữ bảng dịch, `gfx_text` / `gfx_width` tự tra cả chuỗi, chuỗi định dạng thì bọc `T()`. Thêm ngôn ngữ = thêm một cột vào bảng. Chưa dịch: trang web chuyển file (`web/index.html`), nhãn "Phần N" trong mục lục tự tạo. Đã thử qua cổng log: đổi sang English, mở Cài đặt, màn hình chính, mở sách, đổi lại; không lỗi. Chưa nhìn màn hình thật để soát chữ tiếng Anh có bị tràn dòng không.
- [x] Hướng đọc sách (Cài đặt › Đọc sách, 2026-12-18): Dọc / Ngang / Ngang đảo chiều. Chỉ trang sách xoay (1216x684, dàn trang lại, bảng trang ghi kèm hướng); menu, cài đặt, màn hình chính vẫn dọc. Ngang = cạnh trên của trang nằm ở cạnh phải của máy cầm dọc (phím viền nằm bên phải). Chạm trái / phải và vuốt tính theo chiều của trang. gfx_rotate() đổi phép ánh xạ toạ độ trong gfx.c. Đã thử qua cổng log: HP 1 dàn lại 1433 trang ngang trong 1 giây, lật trang ở cả hai hướng ngang, về dọc 1220 trang. Chưa thử: nhìn màn hình thật, chạm và vuốt khi trang nằm ngang.
- [x] Pin (2026-12-18): đọc phần trăm và chiều dòng điện từ BQ27220 (I2C 0x55, thanh ghi 0x2C và 0x0C) mỗi phút; hiện ở dòng trạng thái, màn hình chính và Thông tin máy. Chưa làm: tự tắt khi pin cạn, trạng thái sạc từ CX25601N.
- [x] Phông chữ đọc sách (Cài đặt › Đọc sách): một file TTF/OTF trong `fonts`; chữ đậm và nghiêng do FreeType tạo từ nét thường (FT_GlyphSlot_Embolden / Oblique); ký tự phông không có lấy của Roboto. Bảng trang ghi kèm số nhận ra phông.
- [x] Menu khi đọc thêm: Dấu trang (danh sách, lưu theo vị trí byte trong `bookmarks` của thư mục dữ liệu sách, tối đa 64), Đánh dấu / Bỏ dấu trang này (trang có dấu hiện một dải đen ở góc trên phải), Đi tới… (chọn phần trăm), Xoá bộ đệm cuốn này.
- [x] Nhóm cài đặt "Dòng trạng thái": bật tắt cả dòng, số trang, phần trăm, tên ở giữa (không / tên sách / tên chương), thanh tiến trình (không / cả cuốn / chương), pin.
- [x] Xoá bộ đệm sách (Cài đặt › Hệ thống, và từng cuốn trong menu khi đọc): xoá bản chữ, mục lục, bảng trang, ảnh bìa; giữ vị trí đọc và dấu trang. Đã thử xoá một cuốn (HP 1 chuyển lại trong 0,9 giây); chưa thử xoá tất cả.
- [x] Thao tác quay lại (chủ máy yêu cầu 2026-12-18): vuốt sang phải = lùi một cấp ở Cài đặt, Quản lý file, menu khi đọc và các màn hình chuyển file; mọi màn hình con có nút "‹" ở góc trên trái; phím HOME về thẳng màn hình chính. Thư viện và mục lục giữ vuốt để đổi trang. Đã thử qua cổng log (lệnh `B`); chưa thử vuốt thật.
- [x] Cập nhật firmware từ thẻ nhớ (Cài đặt › Hệ thống): chép `build/ro_m4p.bin` vào thư mục gốc của thẻ với tên `firmware.bin`; máy kiểm tra đó là firmware RO-m4p, ghi vào ngăn còn lại, kiểm tra mã băm rồi khởi động lại. Đã thử trên máy: ghi 3,8 MB mất 28 giây, khởi động từ 0x610000.
- [ ] Từ điển và chọn chữ bằng cách giữ tay (tra từ, bôi đen đoạn): đã làm ngày 2026-12-18 (commit 2814bf0, 380f44c) rồi gỡ bỏ cùng ngày theo yêu cầu của chủ máy. Muốn làm lại thì lấy mã từ hai commit đó. Dòng hướng dẫn ở đáy các màn hình con cũng đã tắt.
- [x] Chạm khi đọc (đổi 2026-12-18): chạm một lần ở bất kỳ đâu = trang sau (chờ 0,4 giây xem có lần chạm thứ hai không); chạm hai hoặc ba lần liền nhau = menu. Trang trước: vuốt, phím viền PREV hoặc Vol+.
- [x] Màn hình chính, bản ba (chủ máy yêu cầu 2026-12-18): bìa nào cũng đúng một kích thước (to 250x366, nhỏ 140x200; ảnh cắt đều hai phía cho vừa, bìa của bản trước tự tạo lại); sách không có bìa hiện chữ đầu của ba từ đầu trong tên sách; chỉ cuốn đọc gần nhất hiện tiến trình. Thêm hàng "Ưa thích" dưới hàng đọc gần đây: bốn cuốn một trang, vuốt để sang trang, tối đa 24 cuốn (`.ro-m4p/favorites.txt`). Gắn sao bằng ngôi sao ở mép phải mỗi dòng của Thư viện, hoặc "Thêm vào ưa thích" trong menu khi đọc. Đã thử qua cổng log: gắn / gỡ qua menu, mở cuốn ưa thích từ màn hình chính. Chưa thử: chạm ngôi sao trong Thư viện, vuốt đổi trang hàng Ưa thích, nhìn bố cục trên màn hình thật.
- [x] Icon màn hình chính thu nhỏ còn 72 px, nét mảnh hơn (khoảng 3,5 px).
- [x] Ghi lại crash: lúc khởi động, nếu có core dump thì ghi tóm tắt (task, pc, ra, cause) vào log và vào `/.ro-m4p/crash.txt` trên thẻ trước khi xoá. Lý do: ngày 2026-12-18 máy treo một lần trong lượt thử 58 cuốn (USB ngừng trả lời, phải tắt bật lại), không tái hiện được và không còn dấu vết.
- [x] Hình cục pin (chủ máy yêu cầu 2026-12-19): thay cho chữ "99% · sạc". Hình nằm ngang, ruột tô đen theo phần trăm, đang sạc thì có tia sét ở giữa (trắng trên phần đã tô, đen trên phần còn trống); vẽ bằng `battery_icon` / `battery_draw`. Hình cao bằng các chữ số của số phần trăm (0,71 cỡ chữ) và đứng trên cùng chân chữ, nên mép trên và mép dưới của hình ngang với chữ số (bản đầu to hơn chữ và căn theo giữa dòng, chủ máy thấy lơ lửng). Số phần trăm đứng bên trái hình, bật tắt bằng Cài đặt › Hiển thị › "Hiện phần trăm pin" (NVS `batt_pct`, mặc định bật). Pin hiện ở hai nơi: dòng trạng thái khi đọc (chữ cỡ 22, xoay theo hướng đọc) và góc phải của dòng tiêu đề (`title_battery`, chữ cỡ 24, chân chữ ngang chân chữ của tiêu đề) trên màn hình chính và mọi màn hình dùng khung tiêu đề chung `list_frame` / `plain_frame`: Thư viện, Quản lý file, Cài đặt, Chuyển file (cả danh sách Wi-Fi, bàn phím, các thông báo), và vì chung khung nên cả Mục lục, Dấu trang, Menu, Đi tới. Chữ tiêu đề (và đường dẫn ở Quản lý file) dừng trước pin, dài quá thì có dấu ba chấm; trường hợp duy nhất bị cắt là "Cài đặt › Dòng trạng thái" ở cỡ giao diện Lớn khi pin đúng 100%. Pin được đọc 5 giây một lần (`battery_poll`, gọi từ vòng lặp chính, vòng chờ `modal_input` và vòng chờ của màn hình ổ đĩa USB); phần trăm hoặc trạng thái sạc đổi thì riêng vùng pin ở dòng tiêu đề được vẽ lại, trang sách thì chờ lần lật trang kế. "Đang sạc" bắt đầu khi dòng vào trên 20 mA và thôi khi dòng về 0, để số đo quanh 0 không làm màn hình nhấp nháy; pin đầy mà vẫn cắm sạc thì không có tia sét (trạng thái cắm sạc từ chip sạc CX25601N vẫn chưa đọc). Hình đã dựng thử bằng Python trên Mac ở cả ba cỡ giao diện. Đã thử trên máy: khởi động, màn hình chính, trang sách, Thư viện, Quản lý file, Cài đặt, Chuyển file, bật tắt mục cài đặt, không lỗi; ở màn hình chính vùng pin tự vẽ lại khi dòng sạc về 0. Chưa thử: chủ máy nhìn bản mới trên màn hình thật; tia sét hiện lên khi cắm cáp ở màn hình ổ đĩa USB.
- [x] Về đúng màn hình trước khi ngủ (chủ máy yêu cầu 2026-12-19; trước đó thức dậy luôn về trang sách): thức dậy thì vẽ lại màn hình đang hiện lúc ngủ (`screen_redraw`: trang sách, màn hình chính, Thư viện, Quản lý file, mục lục, menu khi đọc, Cài đặt, pop-up), lần vẽ đầu là GC16 đầy đủ. Nếu máy tắt nguồn hẳn trong lúc ngủ thì màn hình đó, cùng nhóm Cài đặt, pop-up, số trang của các danh sách và thư mục của Quản lý file, được ghi vào NVS (khoá `resume`) ngay trước các xung tắt nguồn, rồi lấy lại và xoá ở lần bật máy sau; bản ghi sai cỡ hoặc có số ngoài khoảng thì bỏ. Đã thử qua cổng log (log `backup/logs/m3-battery-resume.txt`): ngủ / thức bằng `z` ở cả bảy màn hình ngoài trang sách đều về đúng chỗ (Thư viện trang 2, `/sd/books` trang 2, pop-up Cỡ chữ giao diện…); lệnh thử mới `Z` (ghi rồi khởi động lại) về đúng Cài đặt › Hiển thị, Thư viện trang 2, Quản lý file `/sd/books` trang 2; thoát Cài đặt sau đó về đúng trang sách; khởi động lần nữa thì về trang sách như thường. Chưa thử: tắt nguồn thật rồi bấm phím nguồn. Đèn không được khôi phục khi bật máy lại.
- [x] Nút AI đổi việc (chủ máy yêu cầu 2026-12-19): bấm ngắn = mở menu khi đang đọc sách (bấm lần nữa để đóng), lùi một cấp ở mọi màn hình khác (kể cả các màn hình có vòng chờ riêng: chuyển file, bàn phím, dấu trang, đi tới, hỏi có / không, ổ đĩa USB); giữ 0,5 giây = bật / tắt đèn ở mọi nơi (`ai_poll`). Việc cũ của giữ nút AI (đổi số trang giữa hai lần làm sạch) bỏ, vì đã có trong Cài đặt. Menu khi đọc thêm dòng "Hướng đọc sách" (dòng thứ sáu, trước "Đèn"): mở pop-up ba lựa chọn như trong Cài đặt, chọn xong máy dàn trang lại và về đúng chỗ đang đọc. Menu nay 10 dòng. Lệnh thử: `a` = bấm nút AI, `A` = giữ. Đã thử qua cổng log (`backup/logs/m3-ai-key.txt`): mở / đóng menu, đổi sang Ngang rồi về Dọc (về lại đúng trang 5), bật / tắt đèn, lùi trong Cài đặt. Chưa thử: bấm nút thật, nhìn menu 10 dòng ở cỡ giao diện Lớn (dòng cuối kết thúc ở y ≈ 1200 trên 1216).
- [x] Ngôi sao trong menu khi đọc (chủ máy yêu cầu 2026-12-19): dòng "Thêm vào / Bỏ khỏi ưa thích" có ngôi sao ở mép phải thay cho mũi tên, sao đen = cuốn đang đọc đã ở trong mục Ưa thích, sao viền = chưa. Đã thử qua cổng log (`backup/logs/m3-menu-star.txt`): gắn rồi gỡ, menu vẽ lại không lỗi. Chưa nhìn trên màn hình thật.
- [x] Chọn bản firmware khi cập nhật từ thẻ (chủ máy yêu cầu 2026-12-19): máy tìm mọi file `.bin` ở thư mục gốc của thẻ là firmware RO-m4p (tối đa 6) và hiện pop-up để chọn, có một bản cũng hiện (`update_pick`); mỗi dòng có tên file, phiên bản và ngày giờ dựng. Chọn xong máy hỏi lại rồi mới cài. Tên `firmware.bin` không còn bắt buộc. Đã thử trên máy (`backup/logs/m3-update-pick.txt`, `m3-update-pick2.txt`): thẻ có hai bản và một file `.bin` khác loại thì pop-up có đúng hai bản; huỷ, chọn rồi trả lời Không, chọn rồi cài (khởi động từ 0x610000). Các file thử đã xoá khỏi thẻ. Chưa nhìn pop-up trên màn hình thật. Ghi nhận khi thử: sau khi thoát chế độ ổ đĩa USB, máy vẫn nhận lệnh qua cổng log nhưng không gửi log ra nữa cho tới lần khởi động lại; chưa tìm nguyên nhân.
- [x] Menu khi đọc bỏ dòng "Màn hình chính" (chủ máy yêu cầu 2026-12-19): dòng đó thừa vì phím HOME đã về màn hình chính. Menu còn 9 dòng, kết thúc ở "Xoá bộ đệm cuốn này".
- [x] Màn hình chính: vạch chia và hàng bốn nút dời xuống (chủ máy yêu cầu 2026-12-19; ở cỡ giao diện Lớn tên sách của hàng Ưa thích chạm vào vạch chia). `HOME_BAR_Y` nay cố định ở `H - ICON_SIZE - 70` (y = 1074) thay vì lùi lên theo cỡ giao diện, vì nhãn dưới biểu tượng không to quá cỡ Vừa: vạch xuống 10 / 16 / 22 điểm ảnh ở cỡ Nhỏ / Vừa / Lớn; từ tên sách tới vạch còn 75 / 48 / 20, từ nhãn tới đáy màn hình còn 20 / 16 / 16. Đã thử qua cổng log: chạm nút Cài đặt và cuốn đầu của hàng Ưa thích ở vị trí mới đều trúng. Chưa thử: chủ máy nhìn trên màn hình thật.
- [x] Ô, nút và pop-up bo góc, viền mảnh (chủ máy yêu cầu 2026-12-19: khung cũ viền dày 3-6 px, góc vuông, trông thô cứng). `round_box` vẽ khung viền 2 px, góc bo bán kính 8-16 px, đường cong khử răng cưa bằng các mức xám 3 và 5 như chữ; tô được phần trong (pop-up đè lên màn hình khác) và cắt được phần góc ngoài (ảnh bìa, thanh "Đi tới"). Dùng cho: pop-up Cài đặt và ô chọn trong đó, ô nhập và các phím của bàn phím (phím Aa đang bật viền 4 px), thanh và các nút của "Đi tới" (nút "Đi tới" viền 3 px), khung bìa sách ở màn hình chính, nhãn màn hình ngủ, hộp "Đang mở sách…" (trước chỉ có hai vạch trên dưới). Chưa đổi: nút gạt, thanh tiến trình, biểu tượng thư mục, vạch sóng Wi-Fi. Cùng lúc: chữ trong ô nhập, trên phím, trên nút "Đi tới" và trong hộp "Đang mở sách…" nay căn giữa ô theo chiều dọc bằng `text_mid` (trước đặt theo số cố định hoặc `S(40)`, đúng ở cỡ Nhỏ nhưng thấp dần ở cỡ Vừa và Lớn: 6 px ở ô nhập cỡ Lớn). Đã dựng thử bằng Python trên Mac; đã thử trên máy qua cổng log: màn hình chính, pop-up, "Đi tới", không lỗi. Chưa thử: bàn phím (máy tự vào mạng đã lưu nên không tới được màn hình đó); chủ máy nhìn trên màn hình thật.
- [x] Rà lại chữ giao diện và bản tiếng Anh (chủ máy yêu cầu 2026-12-19: tiếng Anh chưa ổn, "on the card" đổi thành "on SD"). (1) Bảng `lang.c` viết lại phần tiếng Anh: sửa ngữ pháp và cách dùng từ ("%d%% read", "Refresh screen", "Full refresh every", "Status bar", "Immediately", "In order", "1 page" khác "%d pages", "button" thay "key"…), thẻ nhớ gọi thống nhất là "SD card" / "SD" ("Pictures on SD", "Update firmware from SD"). (2) Chú thích dưới tên năm nhóm Cài đặt viết lại cho khớp với những mục đang có trong nhóm (thêm cập nhật, ảnh, phần trăm, pin, phím thức dậy), cả hai ngôn ngữ. (3) Chữ không còn bị cắt "…" ở cỡ giao diện Lớn: dòng Cài đặt chia chỗ theo bề rộng thật của nhãn và giá trị (trước nhãn bị chặn cứng ở 384 px, "Cập nhật firmware từ thẻ nhớ" bị cắt ở mọi cỡ); nhãn menu khi đọc rộng hơn; thông báo danh sách trống ở Thư viện và Quản lý file xuống dòng; vài chuỗi rút gọn ("Mật khẩu (nếu có)", "Mã trên: vào mạng. Mã dưới: mở trang.", "Cài đặt › %s" một dấu cách). (4) Nhãn "Phần N" của mục lục tự tạo được dịch khi hiện (`toc_title`). Kiểm bằng script trên Mac: mọi chuỗi có dấu trong mã đều có trong bảng, không mục thừa, chuỗi định dạng hai ngôn ngữ khớp nhau, và đo bằng phông Roboto ở ba cỡ giao diện thì chỉ còn tên phông tuỳ chọn quá dài là có thể bị cắt. Đã thử trên máy ở tiếng Anh, cỡ Lớn: năm nhóm Cài đặt, pop-up ngôn ngữ và thông tin máy, Thư viện, không lỗi. Chưa thử: chủ máy đọc lại trên màn hình thật.
- [x] Thanh tiến trình bo góc (chủ máy yêu cầu 2026-12-19): thanh dưới cuốn đang đọc ở màn hình chính vẽ bằng `round_box` (bán kính 5, viền 2); thanh 5 điểm ảnh ở dòng trạng thái khi đọc bớt bốn điểm ảnh ở góc. Đã thử: màn hình chính vẽ không lỗi; chưa nhìn trên màn hình thật.
- [ ] **[SIM]** Ngắt dòng, dàn trang, vẽ trang (6.10–6.12).
- [ ] **[SIM]** Vị trí đọc và điều hướng (6.13, 6.14).
- [ ] **[SIM]** Test: sách mẫu sinh bằng script (tiếng Việt, chương dài, ảnh, EPUB lỗi); so ảnh trang với ảnh chuẩn.
- [x] **[MÁY]** Thẻ nhớ (5.9): `firmware/main/sdcard.c`. Thẻ 16 GB của chủ máy gắn được ở 4-bit, 20 MHz, tên file dài UTF-8; thư mục gốc có `books`, `bookshelf`, `fonts` (log `backup/logs/m2-sd-boot.txt`). Chưa làm: unmount và kéo chân về 0 trước khi ngủ (làm cùng M6).
- [ ] **[MÁY]** Mở một cuốn EPUB cố định; lật trang bằng phím và chạm.

Đạt khi: test trên Mac qua hết; trên máy đọc được EPUB và TXT tiếng Việt, tắt/bật vẫn đúng trang.

### M3 — Lật trang nhanh [MÁY]

- [ ] Bộ đệm ảnh trang trước/sau trong PSRAM; luồng dựng trang nền.
- [ ] Tách luồng nhập / giao diện / panel; xếp hàng và gộp thao tác.
- [ ] Chọn waveform theo bảng 7.4; đếm trang để làm sạch định kỳ.
- [ ] Giữ nguồn panel giữa các lần lật; chọn thời gian giữ theo số đo.
- [ ] Chỉ mục dàn trang trên thẻ.
- [ ] Bản build đo hiệu năng: mỗi lần lật ghi thời gian từ chạm đến bắt đầu vẽ và đến vẽ xong.
- [ ] Thử DU 20 / 14 / 10 / 8 pha.

Đạt khi: có số đo trên 100 trang (trung vị và xấu nhất) cho từng số pha; chủ máy chọn mức ngắn nhất mà chữ không bóng mờ sau 50 trang liên tục.

### M4 — Giao diện

- [ ] **[SIM]** Bộ vẽ giao diện: danh sách, nút, thanh trượt, công tắc, hộp thoại, thông báo.
- [ ] **[SIM]** Thư viện (6.15, 7.1).
- [ ] **[SIM]** Bảng nhanh, mục lục, đánh dấu, nhảy tới %.
- [ ] **[SIM]** Cài đặt đủ 5 nhóm (7.3); lưu và nạp.
- [ ] **[SIM]** Chuỗi Anh / Việt.
- [ ] **[SIM]** Bảng phím và vùng chạm (7.2).
- [ ] **[MÁY]** Lưu cài đặt vào NVS; profile đèn và đường cong độ sáng (5.6); rung (5.14).

Đạt khi: mọi mục cài đặt đổi được và còn nguyên sau khi tắt/bật; nút AI bật/tắt đèn và đổi profile; tiếng Việt đủ dấu trên máy.

### M5 — Chuyển file

Đã viết theo File Transfer của CrossPoint, làm thẳng trên máy (`main/transfer.c`, `main/web/index.html`, phần "Chuyển file" trong `main.c`). Đã thử qua cổng log: bật điểm phát, chạy máy chủ, quét mạng, danh sách, bàn phím, thoát thì Wi-Fi tắt. **Chưa thử với trình duyệt thật và chưa thử vào mạng có mật khẩu** (máy tính dùng để phát triển không có Wi-Fi) nên các mục dưới chưa đánh dấu xong.

- [ ] Trang web: xem thư mục, tải nhiều file lên có thanh tiến độ (kéo thả được), tải về, thư mục mới, đổi tên, chuyển, xoá, xoá nhiều mục; thẻ trạng thái máy. Viết xong, chờ thử. Bản 2026-12-19 (chủ máy báo trang chưa hợp với điện thoại: bảng năm cột và bốn nút mỗi dòng tràn ngang): bảng đổi thành danh sách, mỗi mục một dòng gồm ô chọn, tên, "loại · kích thước" và nút "⋯" mở hàng thao tác (Tải về, Đổi tên, Chuyển, Xoá); nút cao tối thiểu 44 px, thanh nút xếp hai cột, thẻ trạng thái xếp lưới; từ 700 px trở lên hàng thao tác luôn hiện như cũ. API của máy không đổi. Đã xem bằng Chrome trên Mac với máy chủ giả ở bề rộng 360, 390 và 1000 px. Chưa thử trên điện thoại thật; từ Mac không nối được tới máy qua Wi-Fi (kết nối bị từ chối ngay) nên chưa tải được trang từ máy thật. Cùng ngày: trang có hai ngôn ngữ và tự dùng ngôn ngữ đang chọn trên máy (`/api/status` trả thêm `"lang"`, lấy từ `lang_code()`); chữ nằm trong đối tượng `L` của trang, thêm ngôn ngữ là thêm một khối cùng khoá, thiếu khoá nào thì lấy tiếng Anh. Đã xem cả hai ngôn ngữ bằng Chrome với máy chủ giả.
- [ ] Bàn phím nhập mật khẩu (5 hàng, Aa, ?123); màn Chuyển file; vẽ QR. Viết xong, chờ xem trên máy.
- [ ] **[MÁY]** Wi-Fi tự phát (mạng mở `RO-m4p`, 192.168.4.1, `ro-m4p.local`, DNS bắt mọi tên miền): QR để vào mạng và QR địa chỉ trang web. Chờ thử bằng điện thoại.
- [ ] **[MÁY]** Wi-Fi vào mạng có sẵn: quét, chọn, nhập mật khẩu, nhớ mạng (tối đa 8, tự vào lại), mạng ẩn, QR địa chỉ. Chờ thử.
- [ ] Chưa làm so với CrossPoint: Calibre Wireless, OPDS, tải lên qua WebSocket, WebDAV, các trang web Cài đặt / Phông chữ, xoá thư mục còn file bên trong.
- [x] Chuyển file được ưu tiên (chủ máy yêu cầu 2026-12-18): vào màn Chuyển file (Wi-Fi hay USB) thì phần đọc sách dừng, cuốn đang mở và file EPUB của nó được đóng; thoát ra thì mở lại đúng trang.
- [x] RAM trong: bảng nhớ đệm chữ (164 KB) và bảng mục lục (24 KB) trước nằm cố định ở RAM trong, làm Wi-Fi không khởi động được; đã chuyển sang PSRAM. RAM trong trống: 301 KB lúc bật máy, 166 KB khi máy chủ web đang chạy (bộ đệm Wi-Fi mặc định). Dàn trang không chậm đi (cuốn 1,2 MB: 1,30 giây so với 1,48 giây trước đó).
- [x] **[MÁY]** USB ổ đĩa (5.10): dòng "Kết nối USB" trong màn Chuyển file; `main/usbdrive.c` dùng esp_tinyusb 3.0.1, GPIO36 xuống thấp, thẻ tháo khỏi máy rồi giao cho máy tính. Đã thử với Windows 2026-12-18: hiện ổ đĩa 14,6 GB FAT32, ghi 4 MB mất khoảng 1 giây, đọc lại đúng; bấm Eject thì máy tự thoát, gắn lại thẻ, mở lại sách, cổng log trở lại. Đã thử với macOS 2026-12-19 (log `backup/logs/m3-usb-mac.txt`): ổ đĩa hiện sau 3–5 giây, USB tốc độ cao, tên thiết bị "RO-m4p e-reader"; ghi một file 8 MB tên tiếng Việt rồi tháo, gắn lại ổ và đọc lại đúng SHA-256 (ghi 3,9 MB/s, đọc 5,2 MB/s); tháo ổ kiểu unmount thì máy vẫn ở chế độ USB, bấm Eject thì máy tự thoát sau 2–3 giây, gắn lại thẻ, thấy file vừa ghi và mở lại đúng trang; vào lại chế độ USB lần hai cũng được. macOS để lại các file `._tên` và thư mục `.fseventsd` trên thẻ; mọi chỗ quét thư mục của máy đều bỏ qua tên bắt đầu bằng dấu chấm. Chưa thử thoát bằng phím HOME (trong chế độ này không có cổng log để ra lệnh).
- [ ] **[MÁY]** Đặt giờ từ trình duyệt (5.8).
- [ ] Thư viện tự cập nhật sau khi nhận file.

Đạt khi: gửi được sách từ điện thoại và máy tính qua cả hai kiểu Wi-Fi; máy hiện thành ổ đĩa trên Mac, chép sách vào rồi đọc được; rời màn Chuyển file thì Wi-Fi tắt.

### M6 — Nguồn [MÁY]

- [ ] Chính sách tần số CPU.
- [ ] Ngủ và thức theo trình tự của hãng (5.12), dùng module `s31_sleep` của hãng.
- [ ] Tự ngủ, tự tắt; tắt nguồn bằng phím.
- [ ] Lưu và vẽ lại ảnh trang cuối khi mở máy.
- [ ] Pin: phần trăm, biểu tượng sạc, cảnh báo và tự tắt khi pin yếu (5.7).
- [ ] Đưa phần cứng không dùng về trạng thái nghỉ (5.13).

Đạt khi: 50 lần ngủ/thức không lỗi hình, không treo; có số đo dòng khi đọc, khi ngủ, và thời gian từ bấm POWER đến trang sách; để ngủ qua đêm và ghi mức pin hao.

### M7 — XTC, thử bền, phát hành

- [ ] **[SIM]** Đọc XTC (6.7).
- [ ] **[MÁY]** Thử bền: 1.200 lần lật trang liên tục; 50 lần ngủ/thức; 20 lần cắm/rút USB; gửi 50 file qua Wi-Fi; dùng tới khi pin cạn.
- [ ] Lưu lý do treo ra thẻ (5.15).
- [ ] Gói phát hành: một file ghi từ địa chỉ 0, mã SHA-256, hướng dẫn cài và quay về firmware cũ.
- [ ] File giấy phép của các thành phần bên ngoài.

Đạt khi: qua hết bài thử bền không treo, không tự khởi động lại; cài thành công từ firmware gốc và từ một ROM khác.

## 9. Tiêu chí hoàn thành bản 1.0

- Mọi mục ở 3.1 chạy được trên máy thật.
- M0–M7 đều đạt.
- Mục tiêu tốc độ (xác nhận lại sau M1 và M3):
  - Từ chạm đến khi ứng dụng nhận: dưới 30 ms ở 95% số lần.
  - Trang đã dựng sẵn: bắt đầu vẽ trong vòng 20 ms.
  - Thời gian vẽ: bằng sàn của waveform đã chọn, không cộng thêm độ trễ phần mềm đáng kể.
  - Mở lại sách đã có chỉ mục: dưới 1 giây.
- Không có lỗi treo đã biết mà chưa xử lý.

## 10. Thử nghiệm

| Loại | Chạy ở đâu | Khi nào |
|---|---|---|
| Test từng khối của bộ đọc | Mac | Trước và sau mỗi thay đổi |
| So ảnh trang với ảnh chuẩn | Mac | Khi đổi dàn trang hoặc vẽ chữ |
| Thử tay trên cửa sổ giả lập | Mac | Khi đổi giao diện |
| Danh sách kiểm của từng mốc | Máy thật | Cuối mỗi mốc |
| Đo hiệu năng 100 trang | Máy thật | M3 và sau mỗi thay đổi về tốc độ |
| Thử bền | Máy thật | M7 và trước mỗi bản phát hành |

Giả lập không thay được: tốc độ và bóng mờ thật của e-ink, cảm ứng, nguồn, pin, ngủ/thức, Wi-Fi, USB. QEMU của ESP-IDF 6.1 không hỗ trợ ESP32-S31.

## 11. Việc cần chủ máy

| Khi nào | Việc |
|---|---|
| Ngay | Sao lưu flash, ghi M0, gửi toàn bộ log (theo `firmware/README.md`) |
| Cuối mỗi mốc [MÁY] | Ghi bản mới, làm theo danh sách kiểm, gửi log và mô tả những gì thấy trên màn hình |
| M3 | Nhìn và chọn mức waveform: chữ có bóng mờ không sau 50 trang |
| M4 | Xem cỡ chữ, lề, độ sáng mặc định có hợp mắt không |
| M6 | Để máy ngủ qua đêm, ghi mức pin trước và sau |
| Bất kỳ lúc nào | Yêu cầu commit khi muốn lưu mã nguồn vào git |

## 12. Điểm còn mở

| Việc | Hướng mặc định | Chốt khi |
|---|---|---|
| Thẻ định dạng exFAT | ESP-IDF 6.1 không có sẵn tuỳ chọn; bản đầu chỉ hỗ trợ FAT32 | M2 |
| Firmware chip cảm ứng khác bản 0x04 | Đã chốt: máy này đúng bản 0x04 | M1 |
| Chip Bluetooth audio không trả VCOM | Đã chốt: chip trả lời (`AT+GVER=V1.00`) nhưng báo `AT ERROR` cho slot 470, tức máy này không có bản ghi; dùng 1600 mV (mục 5.5) | M1 |
| Khử răng cưa ở chế độ Nét có đáng thời gian vẽ thêm | Đo ở M3 | M3 |
| Ảnh trong sách ở chế độ Nhanh | Dither đen/trắng; trang có ảnh lớn dùng GC16 | M3 |
| Giấy phép bản Roboto nhúng | Ghi rõ bản và giấy phép khi đưa font vào | M2 |

## 13. Giới hạn và rủi ro

- **Không có máy để thử khi viết code.** Mỗi mốc [MÁY] cần chủ máy ghi máy và gửi log.
- **Khối lượng lớn.** Đây là việc của nhiều phiên làm việc.
- **E-ink có sàn vật lý.** Waveform vẫn mất 100–600 ms dù phần mềm tối ưu tới đâu; đo được một pha khoảng 12,6 ms (xem M1).
- **Chế độ Nhanh chỉ có đen/trắng**, chữ kém mịn hơn chế độ Nét.
- **Bảng waveform của hãng chỉ có một dải nhiệt 0–50 °C** và hãng ghi là "thử nghiệm cho tới khi có LUT của nhà máy".
- **ESP32-S31 là target preview trong ESP-IDF 6.1.**
- **Ngủ là phần dễ lỗi nhất** trên chip này; dùng nguyên trình tự và mã của hãng.
- **Giấy phép:** phát hành bản build cho người khác phải kèm thông báo giấy phép của mã hãng (MIT), EPDiy (LGPL-3.0) và các thư viện ở 4.5.
- **Sao lưu flash trước lần ghi đầu tiên.** Sau khi flash phải tắt/bật nguồn bằng tay.

## 14. Môi trường

- ESP-IDF 6.1 (tag `v6.1`, đúng bản hãng dùng), môi trường Python 3.12. Gỡ bằng cách xoá `~/esp/esp-idf-v6.1` và `~/.espressif`.
- Kích hoạt: `export PATH=/opt/homebrew/opt/python@3.12/libexec/bin:$PATH && . ~/esp/esp-idf-v6.1/export.sh`
- Build: `cd firmware && idf.py build`. Target đã đặt là `esp32s31` (lần đầu cần `idf.py --preview set-target esp32s31`).
- Ghi máy: esptool 5.7.0 đi kèm, `--chip esp32s31`.
- Mac (dùng từ 2026-12-19): máy hiện ở cổng `/dev/cu.usbmodem1101`. Các script trong `tools/` chạy bằng Python của ESP-IDF (`~/.espressif/python_env/idf6.1_py3.12_env/bin/python`, có sẵn pyserial và esptool). Tuỳ chọn `reset` của `tools/capture_log.py` trước đây không reset được máy trên macOS (RTS = 1 cùng DTR = 1 là "không làm gì"); đã thêm nhánh hạ DTR trước cho macOS / Linux, nhánh Windows giữ nguyên. Build sạch mất khoảng 30 giây; nạp 3,8 MB qua esptool mất khoảng 1 phút.
- Trình giả lập sẽ cần thêm SDL2 (`brew install sdl2`), chưa cài.
- Windows (đã dùng cho M0): ESP-IDF 6.1 cài bằng `eim` vào `D:\esp\v6.1\esp-idf`, công cụ ở `C:\Espressif\tools`. Kích hoạt: `. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1`. Chi tiết ở `firmware/README.md`.

## 15. Các hướng đã loại

- **CrossPoint / Kaft:** chủ máy đã thử CrossPoint, chậm và lag. Đọc mã cho thấy chế độ "nhanh" của nó vẫn là waveform 16 mức xám toàn màn hình (khoảng 36 pha mỗi lần lật), chạy trên Arduino với một vòng lặp chính, không có light sleep.
- **Meta Page 1.6.0:** có đường vẽ nhanh DU 14 pha, nhưng mới 15 commit trong 6 ngày, gần như chưa có người dùng, giấy phép GPL-3.0. Chủ máy muốn dự án riêng.
- **Viết lại cả phần điều khiển panel:** waveform là dữ liệu của tấm panel, không suy ra được từ tài liệu, viết sai có thể hại màn hình.

## 16. Nguồn

- Hãng: https://github.com/CloudZao/Metalio-E-INK4-Plus (commit `6ef40d7`, 2026-12-11). File chuẩn: `main/boards/metalio-e-ink4-plus/config.h`, `main/sysmgmt/power/policy/README.en.md`, `main/boards/common/display/epdiy/panel/epd_board_adapter.c`, `docs/ble_chip-audio-protocol.en.md`, `tools/vcom/README.md`.
- ESP-IDF cho ESP32-S31: https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s31/get-started/index.html
- FreeInk SDK, ghi chú đo trên máy thật: https://github.com/maxvoltar/freeink-sdk/blob/kaft/docs/metalio-eink4-plus-support.md
- CrossPoint (đặc tả XTC): https://github.com/crosspoint-reader/crosspoint-reader
