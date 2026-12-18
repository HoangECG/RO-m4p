// Từ điển StarDict trên thẻ nhớ: name.ifo, name.idx và name.dict (hoặc name.dict.dz đã nén).
#pragma once
#include <stdbool.h>

// Mở từ điển theo đường dẫn file .ifo: nạp bảng từ (.idx) vào PSRAM. false nếu thiếu file, sai định dạng
// hoặc không đủ bộ nhớ. Mở từ điển khác thì từ điển cũ được đóng.
bool dict_open(const char *ifo_path);
void dict_close(void);
bool dict_is_open(void);

// Tra một từ lấy từ trang sách (còn dính dấu câu cũng được). Thử lần lượt: nguyên dạng, chữ thường, rồi bỏ các đuôi
// tiếng Anh thường gặp (s, es, ed, ing…). Trả về nghĩa dạng chữ thuần (người gọi free) và ghi từ đã khớp vào head;
// NULL nếu không có.
char *dict_lookup(const char *word, char *head, int head_size);
