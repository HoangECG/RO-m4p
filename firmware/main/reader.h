// Bộ đọc TXT: dàn trang cả file lúc mở, vẽ từng trang vào bộ đệm của panel (PLAN mục 6.6, 6.10–6.12).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// Nhận một file TXT UTF-8 đã mở (bộ đọc giữ và tự đóng) và dàn trang; path chỉ để ghi log.
// index_path (có thể NULL): nơi lưu bảng trang, để lần mở sau khỏi dàn trang lại.
// Trả về false nếu f là NULL hoặc file không phải UTF-8.
bool reader_open(FILE *f, const char *path, const char *index_path);

int reader_page_count(void);
long reader_page_offset(int page);       // vị trí byte đầu trang; trang đếm từ 0
int reader_page_of_offset(long offset);  // trang chứa vị trí byte này

// Vẽ một trang vào bộ đệm 4 bit/điểm ảnh của panel (ngang gốc 1216x684), bộ đệm đã được xoá trắng.
void reader_draw(int page, uint8_t *fb);
