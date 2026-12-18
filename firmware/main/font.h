// Nét chữ từ FreeType với Roboto nhúng sẵn (PLAN mục 6.8). Một cỡ chữ tại một thời điểm.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int16_t w, h;       // cỡ ảnh nét chữ
    int16_t left, top;  // từ điểm đặt bút tới góc trên trái của ảnh; top đo lên trên đường chân chữ
    int16_t advance;    // bước tiến của bút
    uint8_t *gray;      // w*h byte, mỗi byte là mức xám của panel: 0 = đen .. 15 = trắng
} glyph_t;

// Đặt cỡ chữ (px). Gọi lại với cỡ khác sẽ bỏ các nét chữ đã dựng.
bool font_init(int px);

// Ký tự font không có trả về ô vuông của font. NULL chỉ khi hết bộ nhớ.
const glyph_t *font_glyph(uint32_t codepoint);

int font_ascent(void);  // px từ đỉnh dòng tới đường chân chữ
