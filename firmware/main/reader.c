#include "reader.h"

#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "font.h"

// Màn hình dọc và các số mặc định của PLAN mục 7.3: lề 32 px, giãn dòng 1,3, căn đều hai bên.
#define W 684
#define H 1216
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

// ---------- Vẽ ----------

// Dọc (x, y) -> ngang gốc: cột = y, hàng = W-1-x. Điểm ảnh cột chẵn nằm ở nửa thấp của byte.
// Chỉ làm tối đi, để hai nét chữ chồng mép không xoá nhau.
static void put(uint8_t *fb, int x, int y, uint8_t gray) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    uint8_t *b = fb + (W - 1 - x) * (H / 2) + y / 2;
    if (y & 1) {
        if (gray < (*b >> 4)) *b = (uint8_t)((*b & 0x0F) | (gray << 4));
    } else {
        if (gray < (*b & 0x0F)) *b = (uint8_t)((*b & 0xF0) | gray);
    }
}

static int draw_char(uint8_t *fb, int x, int baseline, uint32_t cp) {
    const glyph_t *g = font_glyph(cp);
    if (g == NULL) return 0;
    for (int gy = 0; gy < g->h; ++gy) {
        for (int gx = 0; gx < g->w; ++gx) {
            const uint8_t gray = g->gray[gy * g->w + gx];
            if (gray != 15) put(fb, x + g->left + gx, baseline - g->top + gy, gray);
        }
    }
    return g->advance;
}

static int advance_of(uint32_t cp) {
    const glyph_t *g = font_glyph(cp);
    return g ? g->advance : 0;
}

// ---------- Dàn trang ----------

#define MAX_LINE_CP 512
#define MAX_LINE_WORDS 128
#define MAX_WORD_CP 64

static uint32_t line_cp[MAX_LINE_CP];
static struct {
    uint16_t start, len;
    int width;
} words[MAX_LINE_WORDS];
static int n_words, n_cp, line_w, space_w;

static void flush_line(uint8_t *fb, int y, bool justify) {
    if (fb != NULL && n_words > 0) {
        const int gaps = n_words - 1;
        int extra = justify && gaps > 0 ? CONTENT_W - line_w : 0;
        if (extra > CONTENT_W / 4) extra = 0;  // dòng quá thưa thì để lệch trái
        int x = MARGIN;
        for (int i = 0; i < n_words; ++i) {
            for (int k = 0; k < words[i].len; ++k) x += draw_char(fb, x, y + font_ascent(), line_cp[words[i].start + k]);
            if (i < gaps) x += space_w + extra / gaps + (i < extra % gaps);
        }
    }
    n_words = n_cp = line_w = 0;
}

static bool is_space(int32_t c) { return c == ' ' || c == '\t' || c == '\r' || c == 0xA0 || c == 0xFEFF; }

// Dàn một trang bắt đầu ở offset; vẽ vào fb nếu fb khác NULL.
// Trả về offset của trang kế tiếp, hoặc -1 nếu trang này là trang cuối.
static long layout_page(long start, uint8_t *fb) {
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
            } else if (c == '\f') {
                // Sang trang (hết chương), trừ khi trang này còn trống.
                if (n_words > 0 || y > TOP) {
                    flush_line(fb, y, false);
                    return rd_tell();
                }
                para_break = false;
            } else if (!is_space(c)) {
                break;
            }
        }
        if (c < 0) {
            flush_line(fb, y, false);
            return -1;
        }
        // Một từ: tới khoảng trắng kế tiếp. Từ dài hơn một dòng thì cắt ở chỗ vừa.
        uint32_t word[MAX_WORD_CP];
        int wn = 0, ww = 0;
        bool break_after = false;
        for (;;) {
            word[wn++] = (uint32_t)c;
            ww += advance_of((uint32_t)c);
            const long next_off = rd_tell();
            c = rd_char();
            if (c < 0 || is_space(c)) break;
            if (c == '\n') {
                break_after = true;
                break;
            }
            if (wn == MAX_WORD_CP || ww + advance_of((uint32_t)c) > CONTENT_W) {
                rd_seek(next_off);
                break;
            }
        }

        if (para_break && n_words > 0) {
            flush_line(fb, y, false);
            y += LINE_H + PARA_GAP;
        } else if (n_words > 0 &&
                   (line_w + space_w + ww > CONTENT_W || n_words == MAX_LINE_WORDS || n_cp + wn > MAX_LINE_CP)) {
            flush_line(fb, y, true);
            y += LINE_H;
        }
        if (n_words == 0 && y + LINE_H > BOTTOM) return word_off;
        para_break = break_after;

        words[n_words].start = (uint16_t)n_cp;
        words[n_words].len = (uint16_t)wn;
        words[n_words].width = ww;
        for (int k = 0; k < wn; ++k) line_cp[n_cp++] = word[k];
        line_w += (n_words > 0 ? space_w : 0) + ww;
        ++n_words;
    }
}

// ---------- Bảng trang ----------

static long *pages;
static int n_pages;

// Bảng trang lưu trên thẻ: phần đầu rồi các vị trí byte. Đổi cách dàn trang thì tăng số phiên bản.
typedef struct {
    uint32_t magic, layout, text_size, pages;
} index_header_t;
#define INDEX_MAGIC 0x58444952u  // "RIDX"
#define INDEX_LAYOUT ((1u << 24) | (READER_FONT_PX << 16) | (MARGIN << 8) | (LINE_H & 0xFF))

static bool index_load(const char *index_path, uint32_t text_size) {
    FILE *f = fopen(index_path, "rb");
    if (f == NULL) return false;
    index_header_t head;
    bool ok = fread(&head, sizeof(head), 1, f) == 1 && head.magic == INDEX_MAGIC && head.layout == INDEX_LAYOUT &&
              head.text_size == text_size && head.pages > 0 && head.pages < 1000000;
    if (ok) {
        pages = malloc(head.pages * sizeof(long));
        ok = pages != NULL && fread(pages, sizeof(long), head.pages, f) == head.pages;
        n_pages = ok ? (int)head.pages : 0;
    }
    fclose(f);
    return ok;
}

static void index_save(const char *index_path, uint32_t text_size) {
    FILE *f = fopen(index_path, "wb");
    if (f == NULL) return;
    const index_header_t head = {INDEX_MAGIC, INDEX_LAYOUT, text_size, (uint32_t)n_pages};
    const bool ok = fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pages, sizeof(long), (size_t)n_pages, f) == (size_t)n_pages;
    if (fclose(f) != 0 || !ok) remove(index_path);
}

bool reader_open(FILE *f, const char *path, const char *index_path) {
    if (file) fclose(file);
    free(pages);
    pages = NULL;
    n_pages = 0;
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
    if (!font_init(READER_FONT_PX)) return false;
    space_w = advance_of(' ');

    const int64_t t0 = esp_timer_get_time();
    fseek(file, 0, SEEK_END);
    const uint32_t text_size = (uint32_t)ftell(file);
    buf_pos = 0;
    buf_len = buf_i = 0;
    fseek(file, 0, SEEK_SET);
    const bool from_index = index_path != NULL && index_load(index_path, text_size);
    if (!from_index) {
        free(pages);
        pages = NULL;
        n_pages = 0;
        int capacity = 0;
        for (long off = 0; off >= 0; off = layout_page(off, NULL)) {
            if (n_pages == capacity) {
                capacity = capacity ? capacity * 2 : 256;
                long *grown = realloc(pages, (size_t)capacity * sizeof(long));
                if (grown == NULL) break;
                pages = grown;
            }
            pages[n_pages++] = off;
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

void reader_draw(int page, uint8_t *fb) { layout_page(pages[page], fb); }
