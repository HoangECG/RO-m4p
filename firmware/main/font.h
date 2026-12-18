// Nét chữ từ FreeType với Roboto nhúng sẵn (PLAN mục 6.8). Nét chữ đã dựng được giữ lại theo từng cỡ.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int16_t w, h;       // cỡ ảnh nét chữ
    int16_t left, top;  // từ điểm đặt bút tới góc trên trái của ảnh; top đo lên trên đường chân chữ
    int16_t advance;    // bước tiến của bút
    uint8_t *gray;      // w*h byte, mỗi byte là mức xám của panel: 0 = đen .. 15 = trắng
} glyph_t;

#define FONT_BOLD 1
#define FONT_ITALIC 2
#define FONT_UI 4  // phông chữ giao diện do người dùng chọn; chưa chọn thì là Roboto thường
// Chữ của trang sách: thêm vào FONT_BOLD | FONT_ITALIC. Đã chọn phông đọc sách thì dùng phông đó (đậm và nghiêng
// do FreeType tự tạo từ một file), chưa chọn thì là Roboto.
#define FONT_READ 8

// Nét chữ ở cỡ px (dưới 128), kiểu = 0, FONT_BOLD | FONT_ITALIC, hoặc FONT_UI. Ký tự font không có trả về ô vuông
// của font; riêng phông giao diện thiếu ký tự nào thì lấy ký tự đó của Roboto.
// NULL khi hết bộ nhớ hoặc bộ đệm đầy.
const glyph_t *font_glyph(int px, int style, uint32_t codepoint);

int font_ascent(int px, int style);  // px từ đỉnh dòng tới đường chân chữ

// Chọn phông chữ giao diện từ một file TTF/OTF (nạp cả file vào PSRAM, tối đa 8 MB); NULL = dùng lại Roboto.
// Trả về false nếu file không đọc được hoặc không phải font, khi đó giao diện dùng Roboto.
bool font_ui_load(const char *path);
// Như trên, cho phông chữ của trang sách.
bool font_read_load(const char *path);
