// EPUB -> văn bản UTF-8 (PLAN mục 6.2, 6.3): đọc container.xml và OPF, rồi chuyển từng chương XHTML theo thứ tự đọc.
#pragma once
#include <stdbool.h>

// Ghi nội dung chữ của sách vào out_path: mỗi đoạn một dòng, ký tự sang trang (\f) giữa các chương.
bool epub_to_text(const char *epub_path, const char *out_path);
