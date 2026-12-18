// EPUB -> văn bản UTF-8 (PLAN mục 6.2, 6.3): đọc container.xml và OPF, rồi chuyển từng chương XHTML theo thứ tự đọc.
#pragma once
#include <stdbool.h>

// Ghi nội dung chữ của sách vào out_path: mỗi đoạn một dòng, ký tự sang trang (\f) giữa các chương.
// Ghi mục lục vào toc_path: mỗi dòng "vị trí byte trong file chữ<TAB>tên mục".
// Ghi tên sách và tác giả vào meta_path: hai dòng, dòng nào không có thì để trống.
bool epub_to_text(const char *epub_path, const char *out_path, const char *toc_path, const char *meta_path);
