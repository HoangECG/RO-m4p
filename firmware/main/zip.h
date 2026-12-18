// Đọc file ZIP: mục lục nằm trong RAM, nội dung giải nén theo dòng (PLAN mục 6.1). Một file tại một thời điểm.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t method;  // 0 = lưu nguyên, 8 = deflate
    uint32_t comp_size, size, offset;
} zip_entry_t;

bool zip_open(const char *path);
void zip_close(void);
bool zip_find(const char *name, zip_entry_t *entry);

// Giải nén một mục, đưa từng khối cho sink. Dừng và trả về false nếu sink trả về false hoặc dữ liệu hỏng.
// sink được phép gọi lại zip_extract cho một mục khác (bộ chuyển EPUB đọc kích thước ảnh giữa chừng một chương).
bool zip_extract(const zip_entry_t *entry, bool (*sink)(const uint8_t *data, size_t len, void *ctx), void *ctx);

// Giải nén cả mục vào bộ nhớ, thêm byte 0 ở cuối. Người gọi free. NULL nếu không có hoặc lớn hơn max_size.
char *zip_read_all(const char *name, size_t max_size);
