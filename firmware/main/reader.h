// Bộ đọc TXT: dàn trang cả file lúc mở, vẽ từng trang vào bộ đệm của panel (PLAN mục 6.6, 6.10–6.12).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// Mã kiểu chữ trong file chữ (bộ chuyển EPUB ghi ra, bộ đọc hiểu). Đậm và nghiêng giữ tới mã tắt;
// tiêu đề áp dụng cho đoạn chứa nó, tới ký tự xuống dòng. Ký tự sang trang (\f) xoá mọi kiểu.
#define TEXT_BOLD_ON '\x01'
#define TEXT_BOLD_OFF '\x02'
#define TEXT_ITALIC_ON '\x03'
#define TEXT_ITALIC_OFF '\x04'
#define TEXT_HEAD_BIG '\x05'    // h1, h2
#define TEXT_HEAD_SMALL '\x06'  // h3 trở xuống
#define TEXT_CENTER '\x07'      // đoạn căn giữa, tới ký tự xuống dòng như tiêu đề
// Một ảnh, chiếm cả dòng: mã này, rồi "rộng cao đường-dẫn-trong-ZIP", tới ký tự xuống dòng.
// Bộ đọc vẽ ảnh bằng image_draw, nên file ZIP của sách phải đang mở lúc vẽ trang.
#define TEXT_IMAGE '\x08'

// Nhận một file TXT UTF-8 đã mở (bộ đọc giữ và tự đóng) và dàn trang; path chỉ để ghi log.
// index_path (có thể NULL): nơi lưu bảng trang, để lần mở sau khỏi dàn trang lại.
// Trả về false nếu f là NULL hoặc file không phải UTF-8.
// Trang được dàn dần: reader_open chỉ chuẩn bị, các hàm bên dưới dàn thêm khi cần, và vòng lặp chính gọi
// reader_paginate lúc rảnh cho tới khi reader_complete() (lúc đó bảng trang được lưu).
bool reader_open(FILE *f, const char *path, const char *index_path);

// Đóng file và bỏ bảng trang của cuốn đang mở (bảng trang dàn dở thì mất, lần mở sau dàn lại).
void reader_close(void);

// Cỡ chữ (px), giãn dòng (phần mười: 13 = 1,3), lề trái phải (px), căn đều, có hiện ảnh không, trang ngang
// (1216x684; người gọi đặt gfx_rotate trước reader_draw), và một số nhận ra phông đọc sách đang dùng (bảng trang
// đã lưu chỉ dùng lại khi số này không đổi). Gọi trước reader_open.
void reader_set_layout(int font_px, int line_tenths, int margin, bool justify, bool images, bool landscape, uint32_t font_id);

void reader_paginate(int ms);     // dàn thêm trong khoảng ms mili giây
bool reader_complete(void);       // đã biết hết các trang
bool reader_has_page(int page);   // dàn tới trang này (đếm từ 0) nếu cần; false nếu sách không dài tới đó
long reader_text_size(void);

int reader_page_count(void);              // số trang đã biết; là tổng số trang khi reader_complete()
long reader_page_offset(int page);       // vị trí byte đầu trang; trang đếm từ 0
int reader_page_of_offset(long offset);  // trang chứa vị trí byte này (dàn tới đó nếu cần)

// Vẽ một trang vào bộ đệm 4 bit/điểm ảnh của panel (ngang gốc 1216x684), bộ đệm đã được xoá trắng.
void reader_draw(int page, uint8_t *fb);

// Từ nằm ở điểm (x, y) của một trang, theo toạ độ của trang, và vị trí byte của nó; false nếu ở đó không có chữ.
bool reader_word_at(int page, int x, int y, char *out, int size, long *offset);

// Chữ kể từ vị trí byte offset, bỏ mã kiểu chữ và ảnh: tới hết từ bắt đầu ở last_word, hoặc tới khi đầy out
// nếu last_word âm (cho danh sách dấu trang).
void reader_snippet(long offset, long last_word, char *out, int size);

// Nền của từng từ khi vẽ trang: shade nhận vị trí byte của từ, trả về mức xám của nền (0 = không tô).
// Dùng cho vùng đang chọn và các đoạn đã bôi đen.
void reader_set_shade(int (*shade)(long word_offset));
