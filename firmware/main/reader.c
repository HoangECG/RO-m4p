#include "reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "font.h"
#include "gfx.h"
#include "image.h"

// Màn hình dọc; các số mặc định của PLAN mục 7.3: cỡ chữ 36 px, lề 32 px, giãn dòng 1,3, căn đều hai bên.
static struct {
    int px, line, margin;
    bool justify, images, landscape;
    uint32_t font_id;
} layout = {36, 13, 32, true, true, false, 0};

void reader_set_layout(int font_px, int line_tenths, int margin, bool justify, bool images, bool landscape, uint32_t font_id) {
    layout.font_id = font_id;
    layout.landscape = landscape;
    layout.images = images;
    layout.px = font_px;
    layout.line = line_tenths;
    layout.margin = margin;
    layout.justify = justify;
}

#define W (layout.landscape ? GFX_H : GFX_W)
#define H (layout.landscape ? GFX_W : GFX_H)
#define MARGIN layout.margin
#define CONTENT_W (W - 2 * MARGIN)
#define LINE_H (READER_FONT_PX * layout.line / 10)
#define PARA_GAP (LINE_H / 2)
#define TOP 32
#define BOTTOM (H - 56)  // chừa chỗ cho dòng trạng thái
#define READER_FONT_PX layout.px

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
    long off;  // vị trí byte của từ trong file
} words[MAX_LINE_WORDS];
static int n_words, n_cp, line_w;
static uint8_t line_head;  // mức tiêu đề và căn giữa của dòng đang gom

// Tiêu đề lớn bằng 4/3 và tiêu đề nhỏ bằng 10/9 cỡ chữ thường (48 và 40 px khi chữ thường 36 px).
static int px_of(uint8_t style) {
    return style & ST_HEAD_BIG ? READER_FONT_PX * 4 / 3 : style & ST_HEAD_SMALL ? READER_FONT_PX * 10 / 9 : READER_FONT_PX;
}
static int line_h_of(uint8_t style) { return px_of(style) * layout.line / 10; }
// Tiêu đề luôn đậm.
static int font_of(uint8_t style) { return FONT_READ | (style & (FONT_BOLD | FONT_ITALIC)) | (style & ST_HEAD ? FONT_BOLD : 0); }

// Tìm từ ở một điểm của trang (reader_word_at): flush_line so từng từ với điểm này thay vì vẽ.
static struct {
    bool on, found;
    int x, y;
    char *out;
    int size;
    long off;
} probe;

static int (*word_shade)(long word_offset);

void reader_set_shade(int (*shade)(long word_offset)) { word_shade = shade; }

static void utf8_put(char **p, const char *end, uint32_t cp) {
    const int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (*p + n >= end) return;
    if (n == 1) {
        *(*p)++ = (char)cp;
        return;
    }
    *(*p)++ = (char)((0xF00 >> n) | (cp >> (6 * (n - 1))));
    for (int i = n - 2; i >= 0; --i) *(*p)++ = (char)(0x80 | ((cp >> (6 * i)) & 0x3F));
}

static void flush_line(uint8_t *fb, int y, bool justify) {
    const bool probing = probe.on && !probe.found && probe.y >= y && probe.y < y + line_h_of(line_head);
    if ((fb != NULL || probing) && n_words > 0) {
        const int px = px_of(line_head), space_w = gfx_advance(px, FONT_READ, ' ');
        const int gaps = n_words - 1;
        int extra = justify && layout.justify && gaps > 0 && !line_head ? CONTENT_W - line_w : 0;
        if (extra > CONTENT_W / 4) extra = 0;  // dòng quá thưa thì để lệch trái
        int x = line_head & ST_CENTER ? MARGIN + (CONTENT_W - line_w) / 2 : MARGIN;
        const int ascent = font_ascent(px, FONT_READ);
        for (int i = 0; i < n_words; ++i) {
            if (probing && probe.x >= x - space_w / 2 && probe.x < x + words[i].width + space_w / 2) {
                char *p = probe.out;
                for (int k = words[i].start; k < words[i].start + words[i].len; ++k) utf8_put(&p, probe.out + probe.size, line_cp[k]);
                *p = 0;
                probe.off = words[i].off;
                probe.found = true;
            }
            const int gap = space_w + (gaps > 0 ? extra / gaps + (i < extra % gaps) : 0);
            const int shade = fb != NULL && word_shade != NULL ? word_shade(words[i].off) : 0;
            // Hai từ liền nhau cùng được tô thì tô luôn khoảng trắng giữa chúng.
            if (shade) gfx_fill(fb, x, y, words[i].width + (i < gaps && word_shade(words[i + 1].off) ? gap : 0), line_h_of(line_head), (uint8_t)shade);
            for (int k = words[i].start; k < words[i].start + words[i].len; ++k) {
                const int font = font_of(line_style[k] | (line_head & ST_HEAD));
                x += fb != NULL ? gfx_char(fb, x, y + ascent, px, font, line_cp[k]) : gfx_advance(px, font, line_cp[k]);
            }
            if (i < gaps) x += gap;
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
            } else if (c == TEXT_IMAGE) {
                // Ảnh: thu nhỏ cho vừa bề rộng và vừa một trang, đặt giữa. Không đủ chỗ thì sang trang.
                char spec[320];
                int n = 0, iw = 0, ih = 0, at = 0;
                for (int b; (b = rd_byte()) >= 0 && b != '\n';) {
                    if (n < (int)sizeof(spec) - 1) spec[n++] = (char)b;
                }
                spec[n] = 0;
                if (sscanf(spec, "%d %d %n", &iw, &ih, &at) < 2 || iw <= 0 || ih <= 0 || !layout.images) continue;
                if (n_words > 0) {
                    flush_line(fb, y, false);
                    y += line_h_of(line_head) + PARA_GAP;
                }
                int dw = iw, dh = ih;
                if (dw > CONTENT_W) {
                    dh = (int)((int64_t)dh * CONTENT_W / dw);
                    dw = CONTENT_W;
                }
                if (dh > BOTTOM - TOP) {
                    dw = (int)((int64_t)dw * (BOTTOM - TOP) / dh);
                    dh = BOTTOM - TOP;
                }
                if (dw < 1) dw = 1;
                if (dh < 1) dh = 1;
                if (y + dh > BOTTOM && y > TOP) {
                    next_style = style;
                    return word_off;
                }
                if (fb != NULL) image_draw(spec + at, fb, MARGIN + (CONTENT_W - dw) / 2, y, dw, dh);
                y += dh + PARA_GAP;
                para_break = true;
                style &= (uint8_t)~ST_PARAGRAPH;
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
        const int px = px_of(style), space_w = gfx_advance(px, FONT_READ, ' ');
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
        words[n_words].off = word_off;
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
static int n_pages, capacity;
static int64_t busy_us;      // thời gian đã dùng để dàn trang cuốn đang mở
static bool complete;        // đã dàn tới hết file
static uint32_t text_size;
static char index_file[96];  // nơi lưu bảng trang khi dàn xong; rỗng = không lưu

// Bảng trang lưu trên thẻ: phần đầu, các vị trí byte, rồi các kiểu chữ. Đổi cách dàn trang thì tăng số phiên bản.
typedef struct {
    uint32_t magic, layout, text_size, pages, font;
} index_header_t;
#define INDEX_MAGIC 0x58444952u  // "RIDX"
#define INDEX_LAYOUT ((6u << 24) | ((uint32_t)READER_FONT_PX << 16) | ((uint32_t)MARGIN << 8) | (layout.images ? 0x80u : 0) | (layout.landscape ? 0x40u : 0) | (uint32_t)layout.line)

static void pages_free(void) {
    free(pages);
    free(page_style);
    pages = NULL;
    page_style = NULL;
    n_pages = capacity = 0;
}

static bool index_load(const char *index_path) {
    FILE *f = fopen(index_path, "rb");
    if (f == NULL) return false;
    index_header_t head;
    bool ok = fread(&head, sizeof(head), 1, f) == 1 && head.magic == INDEX_MAGIC && head.layout == INDEX_LAYOUT &&
              head.font == layout.font_id && head.text_size == text_size && head.pages > 0 && head.pages < 1000000;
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

static void index_save(const char *index_path) {
    FILE *f = fopen(index_path, "wb");
    if (f == NULL) return;
    const index_header_t head = {INDEX_MAGIC, INDEX_LAYOUT, text_size, (uint32_t)n_pages, layout.font_id};
    const size_t n = (size_t)n_pages;
    const bool ok = fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pages, sizeof(long), n, f) == n &&
                    fwrite(page_style, 1, n, f) == n;
    if (fclose(f) != 0 || !ok) remove(index_path);
}

static bool page_add(long off, uint8_t style) {
    if (n_pages == capacity) {
        const int bigger = capacity ? capacity * 2 : 256;
        long *grown = realloc(pages, (size_t)bigger * sizeof(long));
        if (grown) pages = grown;
        uint8_t *grown_style = grown ? realloc(page_style, (size_t)bigger) : NULL;
        if (grown_style == NULL) return false;
        page_style = grown_style;
        capacity = bigger;
    }
    pages[n_pages] = off;
    page_style[n_pages++] = style;
    return true;
}

void reader_close(void) {
    if (file) fclose(file);
    file = NULL;
    pages_free();
}

bool reader_open(FILE *f, const char *path, const char *index_path) {
    reader_close();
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
    text_size = (uint32_t)ftell(file);
    buf_pos = 0;
    buf_len = buf_i = 0;
    fseek(file, 0, SEEK_SET);
    snprintf(index_file, sizeof(index_file), "%s", index_path ? index_path : "");
    complete = index_path != NULL && index_load(index_path);
    busy_us = 0;
    if (!complete && !page_add(0, 0)) return false;
    ESP_LOGI(TAG, "opened %s: %u bytes, %s in %d ms", path, (unsigned)text_size,
             complete ? "page index loaded" : "pages will be laid out as needed", (int)((esp_timer_get_time() - t0) / 1000));
    return true;
}

// Dàn trang cuối cùng đã biết để tìm chỗ bắt đầu của trang kế tiếp.
static void paginate_step(void) {
    const int64_t t0 = esp_timer_get_time();
    const long off = layout_page(pages[n_pages - 1], page_style[n_pages - 1], NULL);
    if (off >= 0 && page_add(off, next_style)) {
        busy_us += esp_timer_get_time() - t0;
        return;
    }
    complete = true;
    ESP_LOGI(TAG, "pagination complete: %d pages, %d ms of layout", n_pages, (int)((busy_us + esp_timer_get_time() - t0) / 1000));
    if (off < 0 && index_file[0]) index_save(index_file);
}

void reader_paginate(int ms) {
    const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (!complete && esp_timer_get_time() < end) paginate_step();
}

bool reader_complete(void) { return complete; }

bool reader_has_page(int page) {
    while (!complete && n_pages <= page) paginate_step();
    return page >= 0 && page < n_pages;
}

long reader_text_size(void) { return (long)text_size; }

int reader_page_count(void) { return n_pages; }

long reader_page_offset(int page) { return pages[page]; }

int reader_page_of_offset(long offset) {
    while (!complete && pages[n_pages - 1] <= offset) paginate_step();
    int page = 0;
    while (page + 1 < n_pages && pages[page + 1] <= offset) ++page;
    return page;
}

void reader_draw(int page, uint8_t *fb) { layout_page(pages[page], page_style[page], fb); }

bool reader_word_at(int page, int x, int y, char *out, int size, long *offset) {
    probe.on = true;
    probe.found = false;
    probe.x = x;
    probe.y = y;
    probe.out = out;
    probe.size = size;
    out[0] = 0;
    layout_page(pages[page], page_style[page], NULL);
    probe.on = false;
    *offset = probe.off;
    return probe.found;
}

void reader_snippet(long offset, long last_word, char *out, int size) {
    char *p = out;
    rd_seek(offset);
    for (int32_t c; p + 5 < out + size;) {
        const long at = rd_tell();
        if ((c = rd_char()) < 0) break;
        if (last_word >= 0 && at > last_word && (c < ' ' || is_space(c))) break;
        if (c == TEXT_IMAGE) {
            while ((c = rd_byte()) >= 0 && c != '\n') {}
        } else if (c < ' ' || is_space(c)) {
            if (p > out && p[-1] != ' ') *p++ = ' ';
        } else {
            utf8_put(&p, out + size, (uint32_t)c);
        }
    }
    *p = 0;
}
