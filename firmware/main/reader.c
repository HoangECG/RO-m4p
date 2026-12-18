#include "reader.h"

#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "font.h"
#include "gfx.h"

// Màn hình dọc và các số mặc định của PLAN mục 7.3: lề 32 px, giãn dòng 1,3, căn đều hai bên.
#define W GFX_W
#define H GFX_H
#define MARGIN 32
#define CONTENT_W (W - 2 * MARGIN)
#define LINE_H (READER_FONT_PX * 13 / 10)
#define PARA_GAP (LINE_H / 2)
#define TOP MARGIN
#define BOTTOM (H - 56)  // chừa chỗ cho dòng trạng thái
#define READER_FONT_PX 36

static const char *TAG = "reader";

// ---------- Đọc file theo khối, không nạp cả file ----------

static FILE *file;
static uint8_t buf[4096];
static long buf_pos;  // vị trí trong file của buf[0]
static int buf_len, buf_i;

static void rd_seek(long offset) {
    if (offset >= buf_pos && offset <= buf_pos + buf_len) {
        buf_i = (int)(offset - buf_pos);
        return;
    }
    fseek(file, offset, SEEK_SET);
    buf_pos = offset;
    buf_len = buf_i = 0;
}

static long rd_tell(void) { return buf_pos + buf_i; }

static int rd_byte(void) {
    if (buf_i >= buf_len) {
        buf_pos += buf_len;
        buf_i = 0;
        buf_len = (int)fread(buf, 1, sizeof(buf), file);
        if (buf_len <= 0) {
            buf_len = 0;
            return -1;
        }
    }
    return buf[buf_i++];
}

// Một ký tự UTF-8; -1 khi hết file; U+FFFD cho byte sai.
static int32_t rd_char(void) {
    const int b = rd_byte();
    if (b < 0x80) return b;
    int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : -1;
    if (more < 0) return 0xFFFD;
    uint32_t cp = (uint32_t)b & (0x3Fu >> more);
    while (more--) {
        const int c = rd_byte();
        if (c < 0) return -1;
        if ((c & 0xC0) != 0x80) {
            --buf_i;  // byte này mở đầu ký tự kế tiếp
            return 0xFFFD;
        }
        cp = (cp << 6) | ((uint32_t)c & 0x3F);
    }
    return (int32_t)cp;
}

// ---------- Dàn trang ----------

// Kiểu chữ đang áp dụng: FONT_BOLD, FONT_ITALIC, và mức tiêu đề của đoạn hiện tại.
#define ST_HEAD_BIG 4
#define ST_HEAD_SMALL 8
#define ST_HEAD (ST_HEAD_BIG | ST_HEAD_SMALL)
#define ST_CENTER 16
#define ST_PARAGRAPH (ST_HEAD | ST_CENTER)  // hết ở cuối đoạn

#define MAX_LINE_CP 512
#define MAX_LINE_WORDS 128
#define MAX_WORD_CP 64

static uint32_t line_cp[MAX_LINE_CP];
static uint8_t line_style[MAX_LINE_CP];  // kiểu của từng ký tự
static struct {
    uint16_t start, len;
    int width;
} words[MAX_LINE_WORDS];
static int n_words, n_cp, line_w;
static uint8_t line_head;  // mức tiêu đề và căn giữa của dòng đang gom

static int px_of(uint8_t style) { return style & ST_HEAD_BIG ? 48 : style & ST_HEAD_SMALL ? 40 : READER_FONT_PX; }
static int line_h_of(uint8_t style) { return px_of(style) * 13 / 10; }
// Tiêu đề luôn đậm.
static int font_of(uint8_t style) { return (style & (FONT_BOLD | FONT_ITALIC)) | (style & ST_HEAD ? FONT_BOLD : 0); }

static void flush_line(uint8_t *fb, int y, bool justify) {
    if (fb != NULL && n_words > 0) {
        const int px = px_of(line_head), space_w = gfx_advance(px, 0, ' ');
        const int gaps = n_words - 1;
        int extra = justify && gaps > 0 && !line_head ? CONTENT_W - line_w : 0;
        if (extra > CONTENT_W / 4) extra = 0;  // dòng quá thưa thì để lệch trái
        int x = line_head & ST_CENTER ? MARGIN + (CONTENT_W - line_w) / 2 : MARGIN;
        const int ascent = font_ascent(px);
        for (int i = 0; i < n_words; ++i) {
            for (int k = words[i].start; k < words[i].start + words[i].len; ++k) {
                x += gfx_char(fb, x, y + ascent, px, font_of(line_style[k] | (line_head & ST_HEAD)), line_cp[k]);
            }
            if (i < gaps) x += space_w + extra / gaps + (i < extra % gaps);
        }
    }
    n_words = n_cp = line_w = 0;
}

static bool is_space(int32_t c) { return c == ' ' || c == '\t' || c == '\r' || c == 0xA0 || c == 0xFEFF; }

// Mã kiểu chữ trong file chữ (xem reader.h). Trả về true nếu c là một mã và đã áp dụng vào *style.
static bool style_code(int32_t c, uint8_t *style) {
    switch (c) {
        case 1: *style |= FONT_BOLD; return true;
        case 2: *style &= (uint8_t)~FONT_BOLD; return true;
        case 3: *style |= FONT_ITALIC; return true;
        case 4: *style &= (uint8_t)~FONT_ITALIC; return true;
        case 5: *style = (uint8_t)((*style & ~ST_HEAD) | ST_HEAD_BIG); return true;
        case 6: *style = (uint8_t)((*style & ~ST_HEAD) | ST_HEAD_SMALL); return true;
        case 7: *style |= ST_CENTER; return true;
        default: return false;
    }
}

static uint8_t next_style;  // kiểu chữ ở đầu trang kế tiếp, do layout_page đặt

// Dàn một trang bắt đầu ở offset với kiểu chữ style; vẽ vào fb nếu fb khác NULL.
// Trả về offset của trang kế tiếp (và đặt next_style), hoặc -1 nếu trang này là trang cuối.
static long layout_page(long start, uint8_t style, uint8_t *fb) {
    rd_seek(start);
    n_words = n_cp = line_w = 0;
    int y = TOP;
    bool para_break = false;
    for (;;) {
        long word_off;
        int32_t c;
        for (;;) {
            word_off = rd_tell();
            c = rd_char();
            if (c == '\n') {
                para_break = true;
                style &= (uint8_t)~ST_PARAGRAPH;  // tiêu đề và căn giữa hết ở cuối đoạn
            } else if (c == '\f') {
                // Sang trang (hết chương), trừ khi trang này còn trống.
                style = 0;
                if (n_words > 0 || y > TOP) {
                    flush_line(fb, y, false);
                    next_style = 0;
                    return rd_tell();
                }
                para_break = false;
            } else if (!is_space(c) && !style_code(c, &style)) {
                break;
            }
        }
        if (c < 0) {
            flush_line(fb, y, false);
            return -1;
        }
        // Một từ: tới khoảng trắng kế tiếp. Từ dài hơn một dòng thì cắt ở chỗ vừa.
        const uint8_t word_style = style;  // kiểu ở đầu từ, cũng là kiểu đầu trang nếu trang kế bắt đầu ở từ này
        const int px = px_of(style), space_w = gfx_advance(px, 0, ' ');
        uint32_t word[MAX_WORD_CP];
        uint8_t wstyle[MAX_WORD_CP];
        int wn = 0, ww = 0;
        for (;;) {
            wstyle[wn] = style & (FONT_BOLD | FONT_ITALIC);
            word[wn++] = (uint32_t)c;
            ww += gfx_advance(px, font_of(style), (uint32_t)c);
            long next_off;
            do {
                next_off = rd_tell();
                c = rd_char();
            } while (style_code(c, &style));
            if (c < 0 || is_space(c)) break;
            if (c == '\n' || c == '\f') {
                // Để vòng ngoài xử lý ký tự này (hết đoạn, hết chương).
                rd_seek(next_off);
                break;
            }
            if (wn == MAX_WORD_CP || ww + gfx_advance(px, font_of(style), (uint32_t)c) > CONTENT_W) {
                rd_seek(next_off);
                break;
            }
        }

        if (para_break && n_words > 0) {
            flush_line(fb, y, false);
            y += line_h_of(line_head) + PARA_GAP;
        } else if (n_words > 0 &&
                   (line_w + space_w + ww > CONTENT_W || n_words == MAX_LINE_WORDS || n_cp + wn > MAX_LINE_CP)) {
            flush_line(fb, y, true);
            y += line_h_of(line_head);
        }
        if (n_words == 0) {
            // Tiêu đề cách đoạn trước thêm một khoảng, trừ khi ở đầu trang.
            if (para_break && (word_style & ST_HEAD) && y > TOP) y += PARA_GAP;
            if (y + line_h_of(word_style) > BOTTOM) {
                next_style = word_style;
                return word_off;
            }
            line_head = word_style & ST_PARAGRAPH;
        }
        para_break = false;

        words[n_words].start = (uint16_t)n_cp;
        words[n_words].len = (uint16_t)wn;
        words[n_words].width = ww;
        for (int k = 0; k < wn; ++k) {
            line_style[n_cp] = wstyle[k];
            line_cp[n_cp++] = word[k];
        }
        line_w += (n_words > 0 ? space_w : 0) + ww;
        ++n_words;
    }
}

// ---------- Bảng trang ----------

static long *pages;          // vị trí byte đầu mỗi trang
static uint8_t *page_style;  // kiểu chữ đang áp dụng ở đầu mỗi trang
static int n_pages;

// Bảng trang lưu trên thẻ: phần đầu, các vị trí byte, rồi các kiểu chữ. Đổi cách dàn trang thì tăng số phiên bản.
typedef struct {
    uint32_t magic, layout, text_size, pages;
} index_header_t;
#define INDEX_MAGIC 0x58444952u  // "RIDX"
#define INDEX_LAYOUT ((3u << 24) | (READER_FONT_PX << 16) | (MARGIN << 8) | (LINE_H & 0xFF))

static void pages_free(void) {
    free(pages);
    free(page_style);
    pages = NULL;
    page_style = NULL;
    n_pages = 0;
}

static bool index_load(const char *index_path, uint32_t text_size) {
    FILE *f = fopen(index_path, "rb");
    if (f == NULL) return false;
    index_header_t head;
    bool ok = fread(&head, sizeof(head), 1, f) == 1 && head.magic == INDEX_MAGIC && head.layout == INDEX_LAYOUT &&
              head.text_size == text_size && head.pages > 0 && head.pages < 1000000;
    if (ok) {
        pages = malloc(head.pages * sizeof(long));
        page_style = malloc(head.pages);
        ok = pages != NULL && page_style != NULL && fread(pages, sizeof(long), head.pages, f) == head.pages &&
             fread(page_style, 1, head.pages, f) == head.pages;
        n_pages = (int)head.pages;
        if (!ok) pages_free();
    }
    fclose(f);
    return ok;
}

static void index_save(const char *index_path, uint32_t text_size) {
    FILE *f = fopen(index_path, "wb");
    if (f == NULL) return;
    const index_header_t head = {INDEX_MAGIC, INDEX_LAYOUT, text_size, (uint32_t)n_pages};
    const size_t n = (size_t)n_pages;
    const bool ok = fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pages, sizeof(long), n, f) == n &&
                    fwrite(page_style, 1, n, f) == n;
    if (fclose(f) != 0 || !ok) remove(index_path);
}

bool reader_open(FILE *f, const char *path, const char *index_path) {
    if (file) fclose(file);
    pages_free();
    buf_pos = 0;
    buf_len = buf_i = 0;
    file = f;
    if (file == NULL) {
        ESP_LOGW(TAG, "cannot open %s", path);
        return false;
    }
    const int b0 = rd_byte(), b1 = rd_byte();
    if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
        ESP_LOGW(TAG, "%s is UTF-16, not supported yet", path);
        fclose(file);
        file = NULL;
        return false;
    }

    const int64_t t0 = esp_timer_get_time();
    fseek(file, 0, SEEK_END);
    const uint32_t text_size = (uint32_t)ftell(file);
    buf_pos = 0;
    buf_len = buf_i = 0;
    fseek(file, 0, SEEK_SET);
    const bool from_index = index_path != NULL && index_load(index_path, text_size);
    if (!from_index) {
        int capacity = 0;
        uint8_t style = 0;
        for (long off = 0; off >= 0; off = layout_page(off, style, NULL), style = next_style) {
            if (n_pages == capacity) {
                capacity = capacity ? capacity * 2 : 256;
                long *grown = realloc(pages, (size_t)capacity * sizeof(long));
                uint8_t *grown_style = grown ? realloc(page_style, (size_t)capacity) : NULL;
                if (grown) pages = grown;
                if (grown_style) page_style = grown_style;
                if (grown_style == NULL) break;
            }
            pages[n_pages] = off;
            page_style[n_pages++] = style;
        }
        if (index_path != NULL && n_pages > 0) index_save(index_path, text_size);
    }
    ESP_LOGI(TAG, "opened %s: %u bytes, %d pages, %s in %d ms", path, (unsigned)text_size, n_pages,
             from_index ? "index loaded" : "paginated", (int)((esp_timer_get_time() - t0) / 1000));
    return n_pages > 0;
}

int reader_page_count(void) { return n_pages; }

long reader_page_offset(int page) { return pages[page]; }

int reader_page_of_offset(long offset) {
    int page = 0;
    while (page + 1 < n_pages && pages[page + 1] <= offset) ++page;
    return page;
}

void reader_draw(int page, uint8_t *fb) { layout_page(pages[page], page_style[page], fb); }
