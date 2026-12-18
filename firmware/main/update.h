// Cập nhật firmware từ một file trên thẻ nhớ (file build/ro_m4p.bin của bản dựng mới, chép vào thẻ).
#pragma once
#include <stdbool.h>
#include <stddef.h>

// Kiểm tra file có phải firmware của máy này không; ghi "phiên bản, ngày giờ dựng" của nó vào version.
bool update_check(const char *path, char *version, size_t size);

// Ghi file vào ngăn firmware còn lại và đặt ngăn đó làm ngăn khởi động; progress (có thể NULL) nhận phần trăm.
// Thành công thì trả về NULL và người gọi khởi động lại máy; lỗi thì trả về tên bước bị lỗi, firmware đang chạy
// không bị đụng tới.
const char *update_install(const char *path, void (*progress)(int percent));
