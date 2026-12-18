#pragma once

// Ngôn ngữ giao diện. Chữ trong mã nguồn là tiếng Việt; tr() đổi sang ngôn ngữ đang chọn.
// gfx_text và gfx_width tự gọi tr() cho cả chuỗi, nên chỉ chuỗi định dạng (snprintf) mới cần T() ở chỗ dùng.
enum { LANG_VI, LANG_EN };

void lang_set(int lang);
// Mã của ngôn ngữ đang chọn ("vi", "en"), để trang web chuyển file dùng cùng ngôn ngữ với máy.
const char *lang_code(void);
// Bản dịch của chuỗi tiếng Việt vi; không có trong bảng (tên sách, tên file…) thì trả lại chính nó.
const char *tr(const char *vi);
#define T(vi) tr(vi)
