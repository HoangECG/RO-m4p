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

// Nét chữ ở cỡ px, kiểu = 0 hoặc FONT_BOLD | FONT_ITALIC. Ký tự font không có trả về ô vuông của font.
// NULL khi hết bộ nhớ hoặc bộ đệm đầy.
const glyph_t *font_glyph(int px, int style, uint32_t codepoint);

int font_ascent(int px);  // px từ đỉnh dòng tới đường chân chữ
