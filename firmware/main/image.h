// Ảnh trong sách (PLAN mục 6.5): JPEG thường (baseline, màu) và PNG không xen kẽ, lấy từ file ZIP đang mở.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Kích thước của ảnh ở đường dẫn path trong ZIP. false nếu không có, hoặc là loại ảnh không vẽ được.
bool image_size(const char *path, int *w, int *h);

// Vẽ ảnh thu nhỏ còn w x h điểm ảnh (không phóng to) ở (x, y) của màn hình dọc, 16 mức xám có dither.
void image_draw(const char *path, uint8_t *fb, int x, int y, int w, int h);
