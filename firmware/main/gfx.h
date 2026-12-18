// Vẽ chữ vào bộ đệm 4 bit/điểm ảnh của panel (ngang gốc 1216x684) theo toạ độ màn hình dọc 684x1216.
#pragma once
#include <stdint.h>

#define GFX_W 684
#define GFX_H 1216

// Hướng của toạ độ vẽ: dọc 684x1216 (mặc định), ngang 1216x684 (cạnh trên của trang nằm ở cạnh phải của máy cầm
// dọc, phím viền nằm bên phải), hoặc ngang quay ngược lại. Áp dụng cho mọi hàm vẽ tới lần gọi sau.
enum { GFX_PORTRAIT, GFX_LANDSCAPE, GFX_LANDSCAPE_FLIP };
void gfx_rotate(int rotation);

// Vẽ một ký tự với đường chân chữ ở y = baseline; trả về bước tiến của bút. style: xem font.h.
int gfx_char(uint8_t *fb, int x, int baseline, int px, int style, uint32_t codepoint);

int gfx_advance(int px, int style, uint32_t codepoint);

// Chữ giao diện (gfx_width, gfx_text): cỡ chữ nhân với percent / 100, kiểu chữ là style (0 hoặc FONT_UI).
void gfx_ui(int percent, int style);

// Bề rộng của một chuỗi UTF-8 chữ giao diện.
int gfx_width(int px, const char *utf8);

// Một điểm ảnh, mức xám 0 (đen) .. 15 (trắng); chỉ làm tối đi.
void gfx_pixel(uint8_t *fb, int x, int y, uint8_t gray);

// Tô một hình chữ nhật bằng một mức xám (ghi đè, khác gfx_pixel), theo hướng vẽ đang đặt.
void gfx_fill(uint8_t *fb, int x, int y, int w, int h, uint8_t gray);

// Vẽ một dòng UTF-8 chữ giao diện, mép trên của dòng ở y. Dài hơn max_w thì cắt và thêm dấu ba chấm. Trả về bề rộng đã vẽ.
int gfx_text(uint8_t *fb, int x, int y, int px, const char *utf8, int max_w);
