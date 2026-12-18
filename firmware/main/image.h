// Ảnh trong sách (PLAN mục 6.5): JPEG thường (baseline, màu) và PNG không xen kẽ, lấy từ file ZIP đang mở.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Kích thước của ảnh ở đường dẫn path trong ZIP. false nếu không có, hoặc là loại ảnh không vẽ được.
bool image_size(const char *path, int *w, int *h);

// Vẽ ảnh thu nhỏ còn w x h điểm ảnh (không phóng to) ở (x, y) của màn hình dọc, 16 mức xám có dither.
void image_draw(const char *path, uint8_t *fb, int x, int y, int w, int h);

// Ảnh thu nhỏ 8 bit xám, vừa trong max_w x max_h (không phóng to). Người gọi free. NULL nếu không đọc được.
uint8_t *image_thumbnail(const char *path, int max_w, int max_h, int *w, int *h);
// Như image_thumbnail, cho một file ảnh nằm thẳng trên thẻ nhớ (ảnh màn hình ngủ).
uint8_t *image_file_thumbnail(const char *file, int max_w, int max_h, int *w, int *h);
// Thu nhỏ tiếp một ảnh xám đã có.
uint8_t *image_shrink(const uint8_t *gray, int w, int h, int max_w, int max_h, int *out_w, int *out_h);
// Phóng to hoặc thu nhỏ một ảnh xám cho phủ kín out_w x out_h, phần thừa cắt đều hai phía; whole = hiện cả ảnh,
// phần màn hình thừa để trắng. Người gọi free.
uint8_t *image_cover(const uint8_t *gray, int w, int h, int out_w, int out_h, bool whole);
// Vẽ một ảnh xám 8 bit ở (x, y), 16 mức xám có dither.
void image_blit(const uint8_t *gray, int w, int h, uint8_t *fb, int x, int y);
