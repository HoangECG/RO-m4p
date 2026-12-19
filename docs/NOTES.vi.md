# RO-m4p

ROM chỉ để đọc sách cho máy **Metalio E-Ink 4 Plus** (chip ESP32-S31, màn hình e-ink 684×1216, 16 mức xám). Toàn bộ ứng dụng viết mới bằng C trên ESP-IDF 6.1; riêng phần điều khiển panel lấy nguyên mã của hãng.

Ghi chú cho người phát triển (README tiếng Anh cho người dùng ở [../README.md](../README.md)). File này là bản tóm tắt để mang dự án sang máy tính khác và làm tiếp: cài gì, build và nạp thế nào, mã nằm ở đâu, sửa một thứ thì đụng vào chỗ nào. Lịch sử chi tiết từng việc (số đo, ngày thử, cái gì chưa thử) nằm ở [docs/PLAN.md](PLAN.md).

Cập nhật: 2026-12-19.

## Mục lục

1. [Trạng thái hiện tại](#1-trạng-thái-hiện-tại)
2. [Dựng lại môi trường trên máy tính khác](#2-dựng-lại-môi-trường-trên-máy-tính-khác)
3. [Build, nạp, xem log](#3-build-nạp-xem-log)
4. [Quay về firmware gốc](#4-quay-về-firmware-gốc)
5. [Cấu trúc thư mục](#5-cấu-trúc-thư-mục)
6. [Bản đồ mã nguồn](#6-bản-đồ-mã-nguồn)
7. [Cách dùng máy](#7-cách-dùng-máy)
8. [Cài đặt](#8-cài-đặt)
9. [Dữ liệu trên thẻ nhớ và trong flash](#9-dữ-liệu-trên-thẻ-nhớ-và-trong-flash)
10. [Sửa những thứ hay sửa](#10-sửa-những-thứ-hay-sửa)
11. [Thử qua cổng log](#11-thử-qua-cổng-log)
12. [Những điều dễ vấp](#12-những-điều-dễ-vấp)
13. [Chưa thử và chưa làm](#13-chưa-thử-và-chưa-làm)

## 1. Trạng thái hiện tại

Máy đang chạy bản ROM này và dùng để đọc sách hằng ngày được. Đã có:

- Đọc EPUB và TXT tiếng Việt: chữ đậm, nghiêng, tiêu đề, căn giữa (theo thẻ và theo CSS của sách), ảnh JPEG baseline và PNG, mục lục, dấu trang, nhảy tới phần trăm, nhớ vị trí từng cuốn.
- Màn hình chính: cuốn đang đọc (bìa lớn, có tiến trình), bốn cuốn gần đây, hàng "Ưa thích", bốn nút Thư viện / Quản lý file / Chuyển file / Cài đặt.
- Thư viện (thư mục `books`), Quản lý file (duyệt cả thẻ).
- Chuyển file: Wi-Fi (vào mạng có sẵn hoặc tự phát, trang web quản lý file, mã QR) và USB (thẻ nhớ hiện thành ổ đĩa).
- Cài đặt năm nhóm, lưu trong flash; giao diện Tiếng Việt / English; cỡ và phông chữ giao diện; phông chữ đọc sách từ thẻ; đọc dọc hoặc ngang.
- Ngủ / thức bằng phím nguồn, hình khi ngủ, tự ngủ, tự tắt nguồn; thức dậy hoặc bật máy lại thì về đúng màn hình trước khi ngủ.
- Pin: hình cục pin ở góc phải dòng tiêu đề của mọi màn hình (màn hình chính, Thư viện, Quản lý file, Cài đặt, Chuyển file…) và ở dòng trạng thái khi đọc, có tia sét khi đang sạc; số phần trăm bật tắt được.
- Cập nhật firmware từ thẻ nhớ, không cần máy tính.
- Chống lưu ảnh: lật trang bằng sóng 36 pha, cứ N trang làm sạch một lần bằng sóng 48 pha.

Đã làm rồi gỡ theo yêu cầu: từ điển (StarDict) và giữ tay để chọn chữ. Mã còn trong commit `2814bf0` và `380f44c`.

Chưa có: ngủ tiết kiệm pin thật (light sleep), XTC, đồng hồ, tự tắt khi pin cạn. Xem [mục 13](#13-chưa-thử-và-chưa-làm).

## 2. Dựng lại môi trường trên máy tính khác

Mọi thứ cần thiết nằm trong repo, kể cả bản sao lưu firmware gốc (16 MB) và log các lần thử. Những thứ **không** nằm trong repo và phải tạo lại: ESP-IDF, thư mục `build/`, `sdkconfig`, `managed_components/` (ba thứ sau tự sinh khi build).

### 2.1 Lấy mã

```
git clone https://github.com/HoangECG/RO-m4p.git
```

Trước khi rời máy cũ nhớ `git push`, vì các commit chỉ được tạo cục bộ.

### 2.2 Cài ESP-IDF 6.1

Phải đúng bản **v6.1** (bản hãng dùng; ESP32-S31 là target "preview" của bản này).

- **Windows:** cài bằng trình cài `eim` của Espressif, chọn v6.1. Trên máy đang dùng, IDF nằm ở `D:\esp\v6.1\esp-idf`, công cụ ở `C:\Espressif\tools`. Kích hoạt trong mỗi cửa sổ PowerShell:
  ```powershell
  . C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
  ```
- **macOS / Linux:** clone tag `v6.1` của `esp-idf`, chạy `./install.sh esp32s31`, rồi mỗi cửa sổ terminal chạy `. <đường dẫn>/export.sh`. Cần Python 3.12.

### 2.3 Python cho các script trong `tools/`

```
pip install esptool pyserial
```

Trên máy đang dùng, chúng nằm trong một môi trường riêng: `D:\esp\esptool-venv\Scripts\python.exe`.

### 2.4 Lần build đầu tiên trên bản clone mới

```
cd firmware
idf.py --preview set-target esp32s31
idf.py build
```

`set-target` chỉ chạy một lần; nó sinh `sdkconfig` từ [firmware/sdkconfig.defaults](../firmware/sdkconfig.defaults). Lần build đầu tự tải bốn thành phần ghi trong [firmware/main/idf_component.yml](../firmware/main/idf_component.yml) (FreeType, mDNS, qrcode, esp_tinyusb), nên cần mạng.

### 2.5 Nối máy

Cắm cáp USB-C có dữ liệu, bật máy. Cổng là `COMx` trên Windows (Device Manager → Ports; máy đang dùng là `COM3`) hoặc `/dev/cu.usbmodem*` trên Mac. Nếu không thấy cổng: tắt máy, giữ nút AI rồi bấm POWER để vào chế độ nạp.

## 3. Build, nạp, xem log

Các lệnh dưới đây chạy trong thư mục `firmware`, sau khi đã kích hoạt ESP-IDF.

### Build

```powershell
idf.py build
```

Kết quả: `build/ro_m4p.bin`. Một số cảnh báo của trình biên dịch bị coi là lỗi (ví dụ `format-truncation`), nên cũng làm hỏng build.

### Nạp qua cáp (Windows)

```powershell
python ..\tools\esptool-win.py --chip esp32s31 -p COM3 --before default-reset --after hard-reset --no-stub write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0xc10000 build\ota_data_initial.bin 0x10000 build\ro_m4p.bin
```

- **Luôn ghi kèm `0xc10000 build\ota_data_initial.bin`.** Máy có hai ngăn firmware; thiếu file này thì máy có thể vẫn khởi động bản cũ nằm ở ngăn thứ hai.
- Sau khi đổi `sdkconfig.defaults` hoặc `partitions.csv`, ghi thêm: `0x2000 build\bootloader\bootloader.bin 0x8000 build\partition_table\partition-table.bin`.
- `tools/esptool-win.py` là esptool kèm một cách vòng cho lỗi cổng USB trên Windows. Trên Mac / Linux dùng thẳng `idf.py -p <cổng> flash` (lệnh này tự ghi đủ các file).
- Nạp xong máy tự khởi động lại vào bản mới và mở lại đúng trang đang đọc. Sách và cài đặt không bị đụng tới.

### Cập nhật không cần cáp

Chép `build/ro_m4p.bin` vào thư mục gốc của thẻ nhớ (tên gì cũng được, miễn đuôi `.bin`; để được nhiều bản cùng lúc, tối đa 6), rồi trên máy vào Cài đặt › Hệ thống › Cập nhật firmware từ thẻ nhớ. Máy hiện pop-up liệt kê các bản firmware RO-m4p tìm thấy (tên file, phiên bản, ngày giờ dựng), kể cả khi chỉ có một bản; chạm một bản để chọn, máy hỏi lại rồi mới cài. Mất khoảng nửa phút.

### Xem log

```powershell
python ..\tools\capture_log.py COM3 15 out.txt          # ghi log 15 giây
python ..\tools\capture_log.py COM3 15 out.txt reset    # khởi động lại máy rồi ghi
```

Trên Mac / Linux: `idf.py -p <cổng> monitor` (thoát bằng `Ctrl+]`); các script trong `tools/` cũng chạy được, thay `COM3` bằng tên cổng (ví dụ `/dev/cu.usbmodem1101`). Máy chỉ gửi log khi chương trình đọc cổng bật DTR. Lúc khởi động, log in toàn bộ cài đặt (`m1: setting <khoá> = <giá trị>`) và cuốn đang mở (`m1: book: <đường dẫn>, page N, …`).

## 4. Quay về firmware gốc

Bản sao lưu toàn bộ flash của hãng: [backup/metalio-backup-16MB.bin](../backup/metalio-backup-16MB.bin) (16.777.216 byte, SHA-256 ở file `.sha256` bên cạnh).

```powershell
python tools\esptool-win.py --chip esp32s31 -p COM3 --no-stub write-flash 0 backup\metalio-backup-16MB.bin
```

Muốn sao lưu lại từ máy (ví dụ một máy khác): `python tools\backup_flash.py COM3 out.bin`. Lệnh `read-flash` của esptool bị đứt cổng giữa chừng trên Windows nên dùng script này (đọc từng khúc 128 KB có kiểm MD5); đọc hai lần và so SHA-256.

## 5. Cấu trúc thư mục

```
README.md                 giới thiệu và hướng dẫn cho người dùng (tiếng Anh)
CLAUDE.md, AGENTS.md      quy tắc làm việc cho trợ lý AI
docs/
  PLAN.md                 kế hoạch, các mốc, nhật ký từng việc đã làm và số đo
  metalio-4plus.yaml      thông số phần cứng (chân, địa chỉ I2C, trình tự nguồn)
firmware/
  CMakeLists.txt
  sdkconfig.defaults      cấu hình build (flash, PSRAM, USB, Wi-Fi…)
  partitions.csv          bố cục flash
  main/                   toàn bộ mã của ROM (mục 6)
    fonts/                Roboto 4 kiểu, nhúng vào firmware
    web/index.html        trang web chuyển file, nhúng vào firmware
  components/vendor_epd/  mã panel của hãng, KHÔNG sửa (xem README trong đó)
tools/                    script Python chạy trên máy tính
backup/
  metalio-backup-16MB.bin firmware gốc của hãng
  logs/                   log các lần thử trên máy thật
```

## 6. Bản đồ mã nguồn

Tất cả trong [firmware/main/](../firmware/main/).

| File | Việc |
|---|---|
| [main.c](../firmware/main/main.c) | Gần như toàn bộ ứng dụng: khởi động phần cứng, phím và cảm ứng, mọi màn hình, cài đặt, vòng lặp chính |
| [reader.c](../firmware/main/reader.c) | Bộ đọc: ngắt dòng, dàn trang, vẽ trang, bảng trang lưu trên thẻ |
| [epub.c](../firmware/main/epub.c) | EPUB → bản chữ có mã kiểu: OPF, mục lục, XHTML, CSS |
| [zip.c](../firmware/main/zip.c) | Đọc ZIP, giải nén theo dòng |
| [image.c](../firmware/main/image.c) | Giải mã JPEG / PNG, thu phóng, cắt bìa |
| [font.c](../firmware/main/font.c) | FreeType, các phông, bộ đệm nét chữ trong PSRAM |
| [gfx.c](../firmware/main/gfx.c) | Vẽ chữ và hình vào bộ đệm khung, xoay trang |
| [lang.c](../firmware/main/lang.c) | Bảng dịch Việt → Anh |
| [sdcard.c](../firmware/main/sdcard.c) | Gắn / tháo thẻ nhớ |
| [transfer.c](../firmware/main/transfer.c) | Wi-Fi, máy chủ web, DNS, mDNS |
| [usbdrive.c](../firmware/main/usbdrive.c) | Thẻ nhớ thành ổ đĩa USB |
| [update.c](../firmware/main/update.c) | Cập nhật firmware từ thẻ |
| [icons.h](../firmware/main/icons.h) | Icon màn hình chính, **sinh ra** từ `tools/make_icons.py` |

### Các phần trong main.c (theo thứ tự trong file)

| Phần | Tên để tìm |
|---|---|
| Bảng cài đặt và lưu NVS | `settings[]`, `setting_text`, `settings_load`, `setting_set` |
| Phông chữ từ thẻ | `fonts_scan`, `font_apply` |
| Pin | `gauge_read`, `battery_read`, `battery_icon`, `battery_draw`, `title_battery`, `battery_poll` |
| Dấu trang, bộ đệm sách | `marks_load`, `mark_toggle`, `cache_clear_dir` |
| Mở sách, vẽ trang, dòng trạng thái | `open_book`, `show_page`, `status_line` |
| Khung chung của màn hình con | `plain_frame`, `list_frame`, `LIST_TOP`, `LIST_BOTTOM`, macro `S()` |
| Ô, nút, pop-up bo góc; chữ căn giữa ô | `round_box`, `text_mid` |
| Ưa thích và ngôi sao | `fav_load`, `fav_toggle`, `star` |
| Thư viện, mục lục | `show_library`, `show_toc` |
| Ảnh bìa | `COVER_BIG_*`, `COVER_SMALL_*`, `cover_make`, `cover_load` |
| Màn hình chính | `HOME_*`, `show_home` |
| Màn hình ngủ | `show_sleep` |
| Quản lý file, menu khi đọc | `show_files`, `MENU_*`, `show_menu` |
| Cài đặt và pop-up | `show_settings`, `show_popup` |
| Màn hình trước khi ngủ | `screen_redraw`, `resume_save`, `resume_take` |
| Phím, cảm ứng | `DOUBLE_TAP_MS`, `key_event_t`, `IN_TAP`… |
| Các màn hình tự có vòng lặp riêng | `bookmarks_modal`, `goto_modal`, bàn phím (`KB_*`), `show_wifi_list`, `transfer_modal` |
| Khởi động và vòng lặp chính | `app_main` |

Màn hình đang hiện được giữ trong biến `screen` (`SCR_READ`, `SCR_HOME`, `SCR_LIBRARY`, `SCR_FILES`, `SCR_TOC`, `SCR_MENU`, `SCR_SETTINGS`, `SCR_POPUP`); vòng lặp chính trong `app_main` xử lý phím và chạm theo giá trị đó.

### Vài quy ước nên biết trước khi sửa

- **Toạ độ:** giao diện luôn dọc, `W` = 684, `H` = 1216. Màu là mức xám 0 (đen) … 15 (trắng).
- **Cỡ giao diện:** kích thước nào phải lớn theo "Cỡ chữ giao diện" thì bọc trong `S(...)`.
- **Bộ nhớ:** RAM trong rất ít (Wi-Fi cần phần lớn). Bảng lớn phải xin ở PSRAM: `heap_caps_calloc(..., MALLOC_CAP_SPIRAM)`.
- **Làm mới màn hình:** lật trang dùng `page_waveform()` (36 pha), làm sạch dùng `MY_WAVEFORM` (48 pha), menu và pop-up dùng `my_waveform_fast_du()`.
- **Chữ trên màn hình** viết bằng tiếng Việt ngay trong mã; bản dịch tra tự động (xem mục 10).
- **File nguồn dùng xuống dòng LF.**

## 7. Cách dùng máy

### Phím

| Phím | Tác dụng |
|---|---|
| POWER, bấm | Ngủ / thức |
| POWER, giữ 3 giây | Tắt máy |
| AI, bấm | Đang đọc sách: mở menu (bấm lần nữa để đóng). Ở mọi màn hình khác: lùi một cấp |
| AI, giữ nửa giây | Bật / tắt đèn, ở mọi màn hình |
| Vol+ / Vol− | Trang trước / sau (đảo được trong Cài đặt) |
| HOME (viền) | Về thẳng màn hình chính; từ màn hình chính về lại trang sách |
| PREV / NEXT (viền) | Trang trước / sau |

### Chạm

| Ở đâu | Thao tác |
|---|---|
| Đang đọc | Chạm một lần = trang sau. Chạm hai hoặc ba lần liền = menu. Vuốt trái / lên = trang sau, vuốt phải / xuống = trang trước |
| Thư viện, Mục lục | Chạm dòng để mở; vuốt để đổi trang danh sách; ngôi sao ở mép phải mỗi dòng Thư viện = gắn / gỡ ưa thích |
| Cài đặt, Quản lý file, menu, Chuyển file | Vuốt sang phải = lùi một cấp; nút "‹" ở góc trên trái cũng vậy |
| Màn hình chính | Chạm bìa để mở sách; vuốt để sang trang khác của hàng Ưa thích |

### Menu khi đọc

Mục lục · Dấu trang · Đánh dấu / Bỏ dấu trang này · Thêm vào / Bỏ khỏi ưa thích · Đi tới… · Hướng đọc sách (pop-up Dọc / Ngang / Ngang đảo chiều) · Đèn (nút gạt) · Làm sạch màn hình · Cài đặt · Xoá bộ đệm cuốn này. Về màn hình chính bằng phím HOME (menu không có dòng riêng cho việc này).

### Chuyển file

- **Wi-Fi:** "Vào mạng Wi-Fi" hoặc "Tạo điểm phát Wi-Fi" (mạng mở `RO-m4p`), rồi mở địa chỉ hiện trên màn hình (hoặc `http://ro-m4p.local/`, hoặc quét QR) bằng trình duyệt: tải lên, tải về, tạo thư mục, đổi tên, chuyển, xoá.
- **USB:** "Kết nối USB" biến thẻ nhớ thành ổ đĩa trên máy tính. Bấm Eject trên máy tính (hoặc HOME trên máy) để thoát. Trong lúc đó cổng USB không còn là cổng nạp / log.
- Vào Chuyển file thì phần đọc sách dừng hẳn; thoát ra máy mở lại đúng trang.

### Thêm phông chữ, hình ngủ

- Phông TTF / OTF: chép vào thư mục `fonts` của thẻ (tối đa 9 file, mỗi file tối đa 8 MB), rồi chọn trong Cài đặt.
- Hình khi ngủ: chép ảnh PNG / JPEG vào thư mục `waiting_screen`.

## 8. Cài đặt

| Nhóm | Mục |
|---|---|
| Hệ thống | Ngôn ngữ · Đảo Vol+ / Vol− · Xoá bộ đệm sách · Cập nhật firmware từ thẻ nhớ · Thông tin máy |
| Đọc sách | Cỡ chữ · Phông chữ đọc sách · Giãn dòng · Lề · Căn đều hai bên · Hiện ảnh trong sách · Hướng đọc sách (Dọc / Ngang / Ngang đảo chiều) |
| Dòng trạng thái | Hiện dòng trạng thái · Số trang · Phần trăm đã đọc · Tên ở giữa (không / tên sách / tên chương) · Thanh tiến trình (không / cả cuốn / chương) · Pin |
| Hiển thị | Cỡ chữ giao diện (Nhỏ / Vừa / Lớn) · Phông chữ giao diện · Làm sạch màn hình sau N trang · Độ sáng đèn · Độ ấm đèn · Hiện phần trăm pin |
| Màn hình ngủ | Tự ngủ sau · Tắt nguồn sau khi ngủ · Thức dậy bằng (phím nguồn / phím bất kỳ) · Hình khi ngủ · Cách hiện ảnh (cắt kín / hiện cả ảnh) · Thứ tự ảnh (ngẫu nhiên / lần lượt) |

Mục bật-tắt là nút gạt; mục nhiều lựa chọn có mũi tên và mở pop-up.

## 9. Dữ liệu trên thẻ nhớ và trong flash

### Thẻ nhớ (FAT32)

```
/books/              sách (Thư viện đọc thư mục này)
/fonts/              phông TTF/OTF thêm
/waiting_screen/     ảnh cho màn hình ngủ
/*.bin               nếu có: các bản firmware để cập nhật từ thẻ
/.ro-m4p/            dữ liệu của ROM
    recent.txt           các cuốn đọc gần đây
    favorites.txt        các cuốn ưa thích (tối đa 24)
    crash.txt            tóm tắt lần treo gần nhất
    books/<mã>/          một thư mục cho mỗi cuốn:
        text-v6.txt          bản chữ đã chuyển từ EPUB   ┐
        toc, meta            mục lục, tên sách và tác giả│ bộ đệm, xoá thì
        pages.idx            bảng trang                  │ máy tự tạo lại
        cover-big.g8, cover-small.g8   ảnh bìa           ┘
        pos                  vị trí đang đọc             ┐ không tạo lại được
        bookmarks            dấu trang                   ┘
```

Bốn thư mục đầu được tạo tự động lúc bật máy nếu chưa có.

### Flash

| Vùng | Địa chỉ | Kích thước |
|---|---|---|
| Bootloader | 0x2000 | |
| Bảng phân vùng | 0x8000 | |
| nvs (cài đặt) | 0x9000 | 24 KB |
| phy_init | 0xF000 | 4 KB |
| ota_0 (firmware, ngăn 1) | 0x10000 | 6 MB |
| ota_1 (firmware, ngăn 2) | 0x610000 | 6 MB |
| otadata (ngăn nào khởi động) | 0xC10000 | 8 KB |
| coredump | 0xFF0000 | 64 KB |

Cài đặt nằm trong NVS, namespace `ro`. Khoá: `book`, `font`, `line`, `margin`, `justify`, `images`, `orient`, `status`, `st_page`, `st_pct`, `st_title`, `st_bar`, `st_batt`, `ui_size`, `ui_font`, `read_font`, `clean_every`, `bright`, `warm`, `sleep_after`, `sleep_off`, `sleep_wake`, `sleep_img`, `sleep_fit`, `sleep_order`, `sleep_idx`, `lang`, `swap_vol`, `batt_pct`. Khoá `resume` (màn hình trước khi ngủ) chỉ tồn tại từ lúc máy tắt nguồn trong khi ngủ tới lần bật máy kế tiếp.

## 10. Sửa những thứ hay sửa

**Thêm một mục cài đặt.** Trong `main.c`: thêm biến `set_...`, thêm tên vào enum `SET_...`, thêm một dòng vào bảng `settings[]` (nhóm, nhãn, khoá NVS, kiểu dòng, biến, mảng các giá trị, số giá trị) **đúng vị trí thứ tự của enum**, và nếu giá trị cần hiện bằng chữ thì thêm một nhánh trong `setting_text`. Việc lưu, nạp, vẽ dòng và pop-up đều tự chạy theo bảng.

**Thêm hoặc sửa chữ trên giao diện.** Viết chuỗi tiếng Việt ngay trong mã, rồi thêm cặp `{"tiếng Việt", "English"}` vào bảng trong `lang.c`. Chuỗi vẽ qua `gfx_text` được tra tự động; chuỗi định dạng (`"%d trang"`) phải bọc `T("...")` trước khi đưa vào `snprintf`. Quên thêm vào bảng thì bản English hiện nguyên tiếng Việt.

**Thêm một ngôn ngữ.** Thêm một cột vào bảng của `lang.c`, một giá trị vào enum trong `lang.h` (và mã của nó trong `lang_code`), một lựa chọn cho mục `SET_LANG`, và một khối chữ cùng mã đó trong đối tượng `L` của `web/index.html` (trang web chuyển file dùng ngôn ngữ của máy).

**Đổi icon màn hình chính.** Sửa hình trong [tools/make_icons.py](../tools/make_icons.py) (cỡ `SIZE`, độ dày `STROKE`), chạy `python tools/make_icons.py preview.png` để xem thử; script ghi đè `firmware/main/icons.h`.

**Đổi hình ngôi sao.** Hàm `star` trong `main.c`: `soft` = độ bo tròn đầu cánh (đang là 0,24 × bán kính), hệ số `0.5f` = độ mập của cánh (nhỏ hơn thì cánh nhọn và gầy hơn), `stroke` = độ dày viền của sao rỗng.

**Đổi kích thước bìa và bố cục màn hình chính.** `COVER_BIG_W/H`, `COVER_SMALL_W/H` và các `HOME_*` trong `main.c`. Đổi kích thước bìa thì bìa cũ trên thẻ tự được tạo lại.

**Đổi thời gian chờ chạm hai lần.** `DOUBLE_TAP_MS` (đang là 400 ms). Số này cũng là độ trễ của mỗi lần chạm lật trang.

**Thêm mục vào menu khi đọc.** Thêm tên vào enum `MENU_...`, vẽ dòng trong `show_menu`, xử lý trong nhánh `SCR_MENU` của vòng lặp chính.

**Đổi cách dàn trang hoặc định dạng bản chữ.** Trong `reader.c`, tăng số phiên bản ở đầu macro `INDEX_LAYOUT` (đang là `6u`) để máy bỏ bảng trang cũ. Đổi định dạng bản chữ do `epub.c` sinh ra thì đổi `BOOK_TEXT` trong `main.c` (đang là `text-v6.txt`) sang số mới.

**Đổi bố cục flash.** `partitions.csv` (chú thích trong file phải là ASCII), rồi nạp lại cả bootloader và bảng phân vùng.

**Mã của hãng** trong `components/vendor_epd` không sửa; cần chỉnh thì làm ở `shim/` của nó.

## 11. Thử qua cổng log

Firmware nhận lệnh một ký tự qua cổng log, nên thử được mà không cần chạm vào máy:

```powershell
python tools\serial_cmd.py COM3 out.txt "h:4,5:4,0:6"
```

Mỗi phần là `lệnh:số giây chờ`; log được ghi nối vào file.

| Lệnh | Tác dụng |
|---|---|
| `n` / `p` | Trang sau / trước |
| `=N.` | Tới trang N của cuốn đang đọc |
| `h` | Phím HOME |
| `B` | Lùi một cấp (như vuốt phải) |
| `a` / `A` | Nút AI bấm ngắn / giữ |
| `m` | Mở menu khi đọc |
| `S` | Mở Cài đặt |
| `z` | Ngủ; `z` lần nữa = thức |
| `Z` | Ghi màn hình đang hiện rồi khởi động lại, như khi máy tắt nguồn trong lúc ngủ |
| `c` | Đổi số trang giữa hai lần làm sạch |
| `s` | Liệt kê thẻ nhớ |
| `0`–`9` | Chạm mục thứ mấy của màn hình đang hiện |

Chữ số nghĩa là gì tuỳ màn hình: màn hình chính `0` = cuốn lớn, `1`–`4` = bốn cuốn nhỏ, `5`–`8` = bốn nút, `9` = cuốn ưa thích đầu tiên; danh sách = dòng thứ k; Cài đặt = nhóm rồi dòng; pop-up = lựa chọn; đang đọc = một lần chạm (trang sau). Ở bàn phím trên màn hình: gõ thẳng ký tự, Enter = OK, ESC = huỷ.

Thử xong nên đưa máy về đúng cuốn, trang và cài đặt ban đầu (đọc ở log lúc khởi động, về trang bằng `=N.`). Log đưa vào `backup/logs/` không được chứa tên hay mật khẩu Wi-Fi.

## 12. Những điều dễ vấp

- **Nạp thiếu `ota_data_initial.bin`** → máy chạy bản cũ ở ngăn 2 (xem mục 3).
- **Không thấy cổng COM** → giữ AI rồi bấm POWER. Khi máy đang ở chế độ "Kết nối USB" thì cũng không có cổng log.
- **Wi-Fi không khởi động** → thường do hết RAM trong; kiểm tra có bảng lớn nào mới thêm mà chưa đặt ở PSRAM.
- **Build hỏng vì `format-truncation`** → bộ đệm của `snprintf` quá nhỏ so với chuỗi có thể dài nhất; tăng cỡ bộ đệm.
- **Sách hiện sai sau khi sửa bộ đọc** → bộ đệm cũ còn trên thẻ: Cài đặt › Hệ thống › Xoá bộ đệm sách, hoặc tăng số phiên bản (mục 10).
- **Tên sách trùng một chuỗi giao diện** (ví dụ cuốn tên "Cài đặt") sẽ bị dịch khi máy ở English. Chưa sửa.
- **Thẻ nhớ phải là FAT32**; exFAT chưa hỗ trợ. Không rút thẻ khi máy đang bật.
- **Git trên Windows** báo "LF will be replaced by CRLF": bỏ qua được.
- `CLAUDE.md` và `AGENTS.md` nhắc tới `.agent/PROTOCOL.md`, file này không có trong repo.

## 13. Chưa thử và chưa làm

### Viết xong nhưng chưa ai thử trên máy thật

- Trang web chuyển file trên điện thoại thật (bản cho điện thoại mới chỉ xem bằng Chrome trên Mac với máy chủ giả).
- Bàn phím và ô nhập với khung bo góc mới, nhìn trên màn hình thật.
- Thoát chế độ USB bằng phím HOME (USB ổ đĩa trên Mac đã thử 2026-12-19).
- Hình cục pin bản mới (cao bằng chữ số, có ở mọi dòng tiêu đề) trên màn hình thật; tia sét hiện lên khi cắm cáp ở màn hình ổ đĩa USB.
- Bật máy lại bằng phím nguồn sau khi máy tắt nguồn thật trong lúc ngủ (đã thử bằng lệnh `Z`).
- Chữ tiếng Anh trên màn hình thật (đã đo bằng script trên Mac ở ba cỡ giao diện, chưa ai đọc lại trên máy).
- Chạm và vuốt khi đọc ngang.
- Thức dậy bằng Vol / AI; hình ngủ "lần lượt" với nhiều ảnh; tự tắt nguồn sau khi ngủ.
- "Xoá bộ đệm sách" cho tất cả các cuốn (xoá từng cuốn đã thử).

### Chưa làm

- Ngủ tiết kiệm pin thật (light sleep theo trình tự của hãng): hiện lúc ngủ CPU vẫn chạy.
- Tự tắt khi pin cạn; trạng thái sạc từ chip sạc.
- XTC; JPEG luỹ tiến hoặc xám; PNG xen kẽ; TXT UTF-16; chuẩn hoá dấu tiếng Việt (NFC).
- CSS: thụt đầu dòng, căn phải, kế thừa kiểu từ khối cha.
- Đồng hồ; đặt giờ từ trình duyệt.
- Xoá / đổi tên trong Quản lý file trên máy.
- Lật trang nhanh đen-trắng (DU) và dựng sẵn trang kế tiếp (mốc M3 trong PLAN).

Danh sách đầy đủ theo từng mốc: [docs/PLAN.md](PLAN.md), mục 8.

## Nguồn và giấy phép

- Mã panel của hãng: https://github.com/CloudZao/Metalio-E-INK4-Plus, commit `6ef40d7` (MIT; EPDiy gốc LGPL-3.0). Chi tiết ở [firmware/components/vendor_epd/README.md](../firmware/components/vendor_epd/README.md).
- Phông Roboto: [firmware/main/fonts/LICENSE.Roboto](../firmware/main/fonts/LICENSE.Roboto).
- Cách làm mới màn hình và nhiều thiết kế giao diện tham khảo CrossPoint: https://github.com/crosspoint-reader/crosspoint-reader.
