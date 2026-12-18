#include "epub.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"

#include "image.h"
#include "reader.h"
#include "zip.h"

static const char *TAG = "epub";

// ---------- XML của container.xml và OPF: chỉ cần tìm thẻ và đọc thuộc tính ----------

// Thẻ mở kế tiếp có tên (bỏ tiền tố không gian tên) bằng name, tính từ p. Trả về vị trí sau tên thẻ; *end là dấu '>'.
static const char *next_tag(const char *p, const char *name, const char **end) {
    const size_t len = strlen(name);
    while ((p = strchr(p, '<')) != NULL) {
        ++p;
        const char *n = p;
        while (isalnum((unsigned char)*n) || *n == '-' || *n == '_') ++n;
        if (*n == ':') {
            p = ++n;
            while (isalnum((unsigned char)*n) || *n == '-' || *n == '_') ++n;
        }
        if ((size_t)(n - p) == len && strncmp(p, name, len) == 0) {
            *end = strchr(n, '>');
            return *end ? n : NULL;
        }
    }
    return NULL;
}

// Giá trị của thuộc tính name trong khoảng [p, end).
static bool attr(const char *p, const char *end, const char *name, char *out, size_t out_size) {
    const size_t len = strlen(name);
    for (; p + len + 2 < end; ++p) {
        if (!isspace((unsigned char)p[-1]) || strncmp(p, name, len) != 0) continue;
        const char *q = p + len;
        while (q < end && isspace((unsigned char)*q)) ++q;
        if (q >= end || *q != '=') continue;
        ++q;
        while (q < end && isspace((unsigned char)*q)) ++q;
        if (q >= end || (*q != '"' && *q != '\'')) continue;
        const char quote = *q++;
        const char *close = memchr(q, quote, (size_t)(end - q));
        if (close == NULL || (size_t)(close - q) >= out_size) return false;
        memcpy(out, q, (size_t)(close - q));
        out[close - q] = 0;
        return true;
    }
    return false;
}

// Đường dẫn trong ZIP của href, tính từ thư mục chứa OPF: bỏ #phần, giải mã %XX, gộp "../".
static void resolve(const char *opf_path, const char *href, char *out, size_t out_size) {
    const char *slash = strrchr(opf_path, '/');
    size_t n = slash ? (size_t)(slash - opf_path) + 1 : 0;
    if (n >= out_size) n = 0;
    memcpy(out, opf_path, n);
    while (*href && *href != '#' && n + 1 < out_size) {
        if (strncmp(href, "../", 3) == 0 && (n == 0 || out[n - 1] == '/')) {
            href += 3;
            if (n > 0) --n;
            while (n > 0 && out[n - 1] != '/') --n;
        } else if (href[0] == '%' && isxdigit((unsigned char)href[1]) && isxdigit((unsigned char)href[2])) {
            const char hex[3] = {href[1], href[2], 0};
            out[n++] = (char)strtol(hex, NULL, 16);
            href += 3;
        } else {
            out[n++] = *href++;
        }
    }
    out[n] = 0;
}

// ---------- XHTML -> văn bản ----------

static struct {
    FILE *out;
    enum { S_TEXT, S_TAG, S_COMMENT, S_ENTITY } state;
    char name[12];  // tên thẻ đang đọc, chữ thường
    int name_len;
    bool name_done, closing, self_closing;
    int dashes;         // số dấu '-' liền trước, để nhận "-->"
    char skip[8];       // đang bỏ qua nội dung của thẻ này (head, style, script)
    char entity[10];
    int entity_len;
    bool line_start, pending_space;
    char attrs[256];  // phần thuộc tính của thẻ đang đọc, bắt đầu bằng một khoảng trắng
    int attrs_len;
    uint8_t stack[128];  // kiểu mà mỗi thẻ đang mở đã bật
    int depth;
    int bold, italic;  // số thẻ đậm / nghiêng đang mở
    int n_head, n_bold, n_italic, n_center;  // số tiêu đề, quãng đậm / nghiêng, đoạn căn giữa đã ghi, để ghi log
    int n_image, n_image_skipped;
    const char *chapter_path;  // file chương đang chuyển, để tính đường dẫn ảnh
    bool failed;
    char buf[4096];
    size_t buf_len;
    long total;  // số byte chữ đã đưa ra
} h;

static void out_byte(char c) {
    ++h.total;
    h.buf[h.buf_len++] = c;
    if (h.buf_len == sizeof(h.buf)) {
        if (fwrite(h.buf, 1, h.buf_len, h.out) != h.buf_len) h.failed = true;
        h.buf_len = 0;
    }
}

static void newline(void) {
    if (!h.line_start) out_byte('\n');
    h.line_start = true;
    h.pending_space = false;
}

// Một byte chữ (UTF-8 đi qua nguyên vẹn). Khoảng trắng liền nhau gộp thành một.
static void text_byte(char c) {
    if (h.skip[0]) return;
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
        h.pending_space = true;
        return;
    }
    if (h.pending_space && !h.line_start) out_byte(' ');
    h.pending_space = false;
    h.line_start = false;
    out_byte(c);
}

static void text_codepoint(uint32_t cp) {
    if (cp == 0xA0) cp = ' ';
    if (cp < 0x80) {
        text_byte((char)cp);
    } else if (cp < 0x800) {
        text_byte((char)(0xC0 | (cp >> 6)));
        text_byte((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        text_byte((char)(0xE0 | (cp >> 12)));
        text_byte((char)(0x80 | ((cp >> 6) & 0x3F)));
        text_byte((char)(0x80 | (cp & 0x3F)));
    } else {
        text_byte((char)(0xF0 | (cp >> 18)));
        text_byte((char)(0x80 | ((cp >> 12) & 0x3F)));
        text_byte((char)(0x80 | ((cp >> 6) & 0x3F)));
        text_byte((char)(0x80 | (cp & 0x3F)));
    }
}

static void entity_done(void) {
    static const struct {
        const char *name;
        uint32_t cp;
    } named[] = {
        {"amp", '&'},      {"lt", '<'},       {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
        {"nbsp", 0xA0},    {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"lsquo", 0x2018},
        {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"copy", 0xA9},    {"laquo", 0xAB},
        {"raquo", 0xBB},   {"deg", 0xB0},     {"times", 0xD7},
    };
    h.entity[h.entity_len] = 0;
    if (h.entity[0] == '#') {
        const bool hex = h.entity[1] == 'x' || h.entity[1] == 'X';
        const uint32_t cp = (uint32_t)strtoul(h.entity + (hex ? 2 : 1), NULL, hex ? 16 : 10);
        if (cp >= 0x20 && cp <= 0x10FFFF) text_codepoint(cp);
        return;
    }
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i) {
        if (strcmp(h.entity, named[i].name) == 0) {
            text_codepoint(named[i].cp);
            return;
        }
    }
}

// ---------- Tập con CSS (PLAN mục 6.4) ----------

// Những gì bộ đọc hiểu: đậm, nghiêng, cỡ chữ lớn (thành tiêu đề), căn giữa. Phần còn lại của CSS bị bỏ qua.
#define CSS_BOLD 1
#define CSS_ITALIC 2
#define CSS_BIG 4      // cỡ chữ từ 1,2 lần: tiêu đề nhỏ
#define CSS_HUGE 8     // cỡ chữ từ 1,6 lần: tiêu đề lớn
#define CSS_CENTER 16
#define EL_PARAGRAPH_CODE 64  // (chỉ trong ngăn xếp thẻ) khối này đã ghi mã tiêu đề hoặc căn giữa

// Các quy tắc có ít nhất một kiểu ở trên, theo tên lớp hoặc tên thẻ.
#define MAX_RULES 400
static struct {
    char name[31];
    bool is_class;
    uint8_t flags;
} *rules;
static int n_rules;

static void copy_lower(const char *p, const char *end, char *out, size_t out_size) {
    while (p < end && isspace((unsigned char)*p)) ++p;
    while (end > p && isspace((unsigned char)end[-1])) --end;
    size_t n = 0;
    for (; p < end && n + 1 < out_size; ++p) out[n++] = (char)tolower((unsigned char)*p);
    out[n] = 0;
}

// Kiểu của một dãy khai báo "thuộc tính: giá trị; ..." trong [p, end).
static uint8_t css_declarations(const char *p, const char *end) {
    uint8_t flags = 0;
    while (p < end) {
        const char *semi = memchr(p, ';', (size_t)(end - p));
        if (semi == NULL) semi = end;
        const char *colon = memchr(p, ':', (size_t)(semi - p));
        if (colon != NULL) {
            char prop[20], value[40];
            copy_lower(p, colon, prop, sizeof(prop));
            copy_lower(colon + 1, semi, value, sizeof(value));
            if (strcmp(prop, "font-weight") == 0) {
                if (strncmp(value, "bold", 4) == 0 || atoi(value) >= 600) flags |= CSS_BOLD;
            } else if (strcmp(prop, "font-style") == 0) {
                if (strncmp(value, "italic", 6) == 0 || strncmp(value, "oblique", 7) == 0) flags |= CSS_ITALIC;
            } else if (strcmp(prop, "text-align") == 0) {
                if (strncmp(value, "center", 6) == 0) flags |= CSS_CENTER;
            } else if (strcmp(prop, "font-size") == 0) {
                char *unit;
                float ratio = strtof(value, &unit);
                if (unit == value) {
                    ratio = strncmp(value, "xx-large", 8) == 0 ? 2.0f : strncmp(value, "x-large", 7) == 0 ? 1.5f
                          : strncmp(value, "large", 5) == 0 ? 1.2f : 1.0f;
                } else if (*unit == '%') {
                    ratio /= 100;
                } else if (strncmp(unit, "px", 2) == 0) {
                    ratio /= 16;
                } else if (strncmp(unit, "pt", 2) == 0) {
                    ratio /= 12;
                } else if (strncmp(unit, "em", 2) != 0 && strncmp(unit, "rem", 3) != 0) {
                    ratio = 1;
                }
                if (ratio >= 1.6f) {
                    flags |= CSS_HUGE;
                } else if (ratio >= 1.2f) {
                    flags |= CSS_BIG;
                }
            }
        }
        p = semi + 1;
    }
    return flags;
}

static uint8_t css_lookup(const char *name, bool is_class) {
    for (int i = 0; i < n_rules; ++i) {
        if (rules[i].is_class == is_class && strcmp(rules[i].name, name) == 0) return rules[i].flags;
    }
    return 0;
}

// Một bộ chọn đơn: ".lớp", "thẻ.lớp" hoặc "thẻ". Bộ chọn có :, [, # hoặc gồm nhiều phần ("div.x p", "a > b")
// bị bỏ qua: áp dụng phần cuối của chúng cho mọi thẻ thì cả cuốn sách thành căn giữa.
static void css_add(const char *p, const char *end, uint8_t flags) {
    char sel[64];
    copy_lower(p, end, sel, sizeof(sel));
    if (sel[0] == 0 || strpbrk(sel, " \t\r\n>+~*:[#") != NULL) return;
    const char *dot = strrchr(sel, '.');
    const char *name = dot ? dot + 1 : sel;
    if (strlen(name) >= sizeof(rules[0].name)) return;
    for (int i = 0; i < n_rules; ++i) {
        if (rules[i].is_class == (dot != NULL) && strcmp(rules[i].name, name) == 0) {
            rules[i].flags |= flags;
            return;
        }
    }
    if (rules == NULL || n_rules == MAX_RULES) return;
    // Lớp viết trong sách giữ nguyên hoa thường ở thuộc tính class; so sánh sau khi đổi về chữ thường.
    strcpy(rules[n_rules].name, name);
    rules[n_rules].is_class = dot != NULL;
    rules[n_rules++].flags = flags;
}

// Đọc một file CSS (sửa tại chỗ: chú thích thành khoảng trắng).
static void css_parse(char *css) {
    for (char *c = css; (c = strstr(c, "/*")) != NULL;) {
        char *close = strstr(c + 2, "*/");
        const char *stop = close ? close + 2 : c + strlen(c);
        while (c < stop) *c++ = ' ';
    }
    for (const char *p = css;;) {
        while (isspace((unsigned char)*p)) ++p;
        const char *open = strchr(p, '{');
        if (open == NULL) return;
        if (*p == '@') {
            // @media, @font-face...: bỏ cả khối, kể cả các khối lồng bên trong.
            int depth = 1;
            for (p = open + 1; *p && depth > 0; ++p) depth += *p == '{' ? 1 : *p == '}' ? -1 : 0;
            continue;
        }
        const char *close = strchr(open, '}');
        if (close == NULL) return;
        const uint8_t flags = css_declarations(open + 1, close);
        while (flags != 0 && p < open) {
            const char *comma = memchr(p, ',', (size_t)(open - p));
            if (comma == NULL) comma = open;
            css_add(p, comma, flags);
            p = comma + 1;
        }
        p = close + 1;
    }
}

static bool in_list(const char *name, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(name, list[i]) == 0) return true;
    }
    return false;
}

// Đậm và nghiêng lồng nhau được đếm, chỉ ghi mã khi bật lần đầu và tắt lần cuối.
static void inline_style(uint8_t flags, bool on) {
    for (int bold = 1; bold >= 0; --bold) {
        if (!(flags & (bold ? CSS_BOLD : CSS_ITALIC))) continue;
        int *depth = bold ? &h.bold : &h.italic;
        if (on && (*depth)++ == 0) {
            out_byte(bold ? TEXT_BOLD_ON : TEXT_ITALIC_ON);
            ++*(bold ? &h.n_bold : &h.n_italic);
        }
        if (!on && *depth > 0 && --*depth == 0) out_byte(bold ? TEXT_BOLD_OFF : TEXT_ITALIC_OFF);
    }
}

// Thẻ ảnh (img của XHTML, image của SVG): ghi một dòng ảnh cho bộ đọc (xem reader.h).
static void image_tag(void) {
    char src[256], path[512], spec[540];
    const char *attrs = h.attrs + 1, *end = h.attrs + h.attrs_len;
    if (!attr(attrs, end, "src", src, sizeof(src)) && !attr(attrs, end, "xlink:href", src, sizeof(src)) &&
        !attr(attrs, end, "href", src, sizeof(src))) {
        return;
    }
    int w, height;
    resolve(h.chapter_path, src, path, sizeof(path));
    // Ảnh rất nhỏ là hình trang trí hoặc khoảng đệm.
    if (strchr(path, '\n') != NULL || !image_size(path, &w, &height) || w * height < 256) {
        ++h.n_image_skipped;
        return;
    }
    newline();
    out_byte(TEXT_IMAGE);
    snprintf(spec, sizeof(spec), "%d %d %s", w, height, path);
    for (const char *c = spec; *c; ++c) out_byte(*c);
    out_byte('\n');
    h.line_start = true;
    h.pending_space = false;
    ++h.n_image;
}

static void tag_done(void) {
    static const char *const blocks[] = {"p",  "div", "br", "li", "tr", "hr", "dt", "dd", "pre", "blockquote", "section",
                                         "article", "table", "body", "h1", "h2", "h3", "h4", "h5", "h6"};
    static const char *const voids[] = {"br", "hr", "img", "meta", "link", "input", "col", "area", "base", "wbr"};
    h.name[h.name_len] = 0;
    h.attrs[h.attrs_len] = 0;
    if (h.skip[0]) {
        if (h.closing && strcmp(h.name, h.skip) == 0) h.skip[0] = 0;
        return;
    }
    if (h.name[0] == '!' || h.name[0] == '?' || h.name[0] == 0) return;
    if (!h.closing && !h.self_closing &&
        (strcmp(h.name, "head") == 0 || strcmp(h.name, "style") == 0 || strcmp(h.name, "script") == 0)) {
        strcpy(h.skip, h.name);
        return;
    }
    if (!h.closing && (strcmp(h.name, "img") == 0 || strcmp(h.name, "image") == 0)) image_tag();
    const bool block = in_list(h.name, blocks, sizeof(blocks) / sizeof(blocks[0]));
    if (h.self_closing || in_list(h.name, voids, sizeof(voids) / sizeof(voids[0]))) {
        if (block) newline();
        return;
    }

    // Thẻ đóng: bỏ những gì thẻ mở tương ứng đã bật (ghi trong ngăn xếp).
    if (h.closing) {
        uint8_t flags = 0;
        if (h.depth > 0 && --h.depth < (int)sizeof(h.stack)) flags = h.stack[h.depth];
        inline_style(flags, false);
        if (block && (flags & EL_PARAGRAPH_CODE)) {
            // Mã tiêu đề và căn giữa hết ở ký tự xuống dòng, nên luôn ghi một ký tự.
            out_byte('\n');
            h.line_start = true;
            h.pending_space = false;
        } else if (block) {
            newline();
        }
        return;
    }

    // Thẻ mở: kiểu từ tên thẻ, từ CSS theo thẻ và theo lớp, và từ thuộc tính style.
    char value[200];
    uint8_t flags = css_lookup(h.name, false);
    if (attr(h.attrs + 1, h.attrs + h.attrs_len, "class", value, sizeof(value))) {
        for (char *token = strtok(value, " \t\r\n"); token != NULL; token = strtok(NULL, " \t\r\n")) {
            for (char *c = token; *c; ++c) *c = (char)tolower((unsigned char)*c);
            flags |= css_lookup(token, true);
        }
    }
    if (attr(h.attrs + 1, h.attrs + h.attrs_len, "style", value, sizeof(value))) {
        flags |= css_declarations(value, value + strlen(value));
    }
    if (strcmp(h.name, "b") == 0 || strcmp(h.name, "strong") == 0) flags |= CSS_BOLD;
    if (strcmp(h.name, "i") == 0 || strcmp(h.name, "em") == 0 || strcmp(h.name, "cite") == 0) flags |= CSS_ITALIC;
    // Cỡ chữ lớn chỉ thành tiêu đề khi khối còn căn giữa hoặc đậm: có sách đặt cỡ lớn cho cả phần chữ thường.
    if (!(flags & (CSS_CENTER | CSS_BOLD))) flags &= (uint8_t)~(CSS_BIG | CSS_HUGE);
    if (h.name[0] == 'h' && h.name[1] >= '1' && h.name[1] <= '6' && h.name[2] == 0) {
        flags = (uint8_t)((flags & ~(CSS_BIG | CSS_HUGE)) | (h.name[1] <= '2' ? CSS_HUGE : CSS_BIG));
    }
    if (block) {
        newline();
        if (flags & (CSS_BIG | CSS_HUGE)) {
            out_byte(flags & CSS_HUGE ? TEXT_HEAD_BIG : TEXT_HEAD_SMALL);
            ++h.n_head;
            flags |= EL_PARAGRAPH_CODE;
        }
        if (flags & CSS_CENTER) {
            out_byte(TEXT_CENTER);
            ++h.n_center;
            flags |= EL_PARAGRAPH_CODE;
        }
    }
    inline_style(flags, true);
    if (h.depth < (int)sizeof(h.stack)) h.stack[h.depth] = flags;
    ++h.depth;
}

static bool html_sink(const uint8_t *data, size_t len, void *ctx) {
    (void)ctx;
    for (size_t i = 0; i < len; ++i) {
        const char c = (char)data[i];
        switch (h.state) {
            case S_TEXT:
                if (c == '<') {
                    h.state = S_TAG;
                    h.name_len = 0;
                    h.attrs[0] = ' ';
                    h.attrs_len = 1;
                    h.name_done = h.closing = h.self_closing = false;
                } else if (c == '&') {
                    h.state = S_ENTITY;
                    h.entity_len = 0;
                } else {
                    text_byte(c);
                }
                break;
            case S_TAG:
                if (c == '>') {
                    tag_done();
                    h.state = S_TEXT;
                } else if (!h.name_done) {
                    if (c == '/' && h.name_len == 0) {
                        h.closing = true;
                    } else if (isspace((unsigned char)c) || c == '/' || h.name_len == (int)sizeof(h.name) - 1) {
                        h.name_done = true;
                        h.self_closing = c == '/';
                    } else {
                        h.name[h.name_len++] = (char)tolower((unsigned char)c);
                        if (h.name_len == 3 && memcmp(h.name, "!--", 3) == 0) {
                            h.state = S_COMMENT;
                            h.dashes = 0;
                        }
                    }
                } else {
                    if (!isspace((unsigned char)c)) h.self_closing = c == '/';
                    if (h.attrs_len < (int)sizeof(h.attrs) - 1) h.attrs[h.attrs_len++] = c;
                }
                break;
            case S_COMMENT:
                if (c == '>' && h.dashes >= 2) h.state = S_TEXT;
                h.dashes = c == '-' ? h.dashes + 1 : 0;
                break;
            case S_ENTITY:
                if (c == ';') {
                    entity_done();
                    h.state = S_TEXT;
                } else if (h.entity_len < (int)sizeof(h.entity) - 1 && (isalnum((unsigned char)c) || c == '#')) {
                    h.entity[h.entity_len++] = c;
                } else {
                    // Không phải ký tự thực thể: giữ nguyên chữ đã đọc.
                    text_byte('&');
                    for (int k = 0; k < h.entity_len; ++k) text_byte(h.entity[k]);
                    h.state = S_TEXT;
                    --i;  // xét lại byte này như chữ thường
                }
                break;
        }
    }
    return !h.failed;
}

// ---------- Mục lục ----------

// Các file chương theo thứ tự đọc và vị trí byte của chúng trong file chữ.
#define MAX_SPINE 2000
static struct {
    char *path;
    long offset;
} *spine;
static int spine_count;

// Nhãn mục lục: bỏ thẻ, gộp khoảng trắng, đổi &amp;.
static void clean_label(const char *p, const char *end, char *out, size_t out_size) {
    size_t n = 0;
    bool space = false, in_tag = false;
    for (; p < end && n + 2 < out_size; ++p) {
        if (*p == '<') in_tag = true;
        if (in_tag) {
            if (*p == '>') in_tag = false;
            continue;
        }
        if (isspace((unsigned char)*p)) {
            space = n > 0;
            continue;
        }
        if (space) out[n++] = ' ';
        space = false;
        out[n++] = *p;
        if (*p == '&' && end - p >= 5 && strncmp(p, "&amp;", 5) == 0) p += 4;
    }
    out[n] = 0;
}

// Ghi một dòng "vị trí<TAB>nhãn" nếu src trỏ tới một chương đã chuyển. Các mục liền nhau cùng chương chỉ lấy mục đầu.
static void toc_entry(FILE *out, const char *doc_path, const char *src, const char *label, long *last, int *count) {
    char path[512];
    resolve(doc_path, src, path, sizeof(path));
    for (int i = 0; i < spine_count; ++i) {
        if (strcmp(spine[i].path, path) != 0) continue;
        if (spine[i].offset != *last && label[0]) {
            fprintf(out, "%ld\t%s\n", spine[i].offset, label);
            *last = spine[i].offset;
            ++*count;
        }
        return;
    }
}

// Mục lục từ NCX (EPUB 2) hoặc tài liệu nav (EPUB 3); không có thì đánh số các phần.
static void write_toc(const char *opf, const char *opf_path, const char *toc_path) {
    FILE *out = fopen(toc_path, "w");
    if (out == NULL) return;
    char ncx[256] = "", nav[256] = "", value[256], src[256], label[200], doc_path[512];
    const char *end;
    for (const char *item = opf; (item = next_tag(item, "item", &end)) != NULL; item = end) {
        if (attr(item, end, "media-type", value, sizeof(value)) && strcmp(value, "application/x-dtbncx+xml") == 0) {
            attr(item, end, "href", ncx, sizeof(ncx));
        } else if (attr(item, end, "properties", value, sizeof(value)) && strstr(value, "nav") != NULL) {
            attr(item, end, "href", nav, sizeof(nav));
        }
    }
    int count = 0;
    long last = -1;
    resolve(opf_path, ncx[0] ? ncx : nav, doc_path, sizeof(doc_path));
    char *doc = ncx[0] || nav[0] ? zip_read_all(doc_path, 2 * 1024 * 1024) : NULL;
    if (doc != NULL && ncx[0]) {
        for (const char *p = doc; (p = next_tag(p, "navPoint", &end)) != NULL; p = end) {
            const char *text_end, *content_end;
            const char *text = next_tag(end, "text", &text_end);
            const char *content = text ? next_tag(text_end, "content", &content_end) : NULL;
            const char *close = text ? strstr(text_end, "</") : NULL;
            if (content == NULL || close == NULL || !attr(content, content_end, "src", src, sizeof(src))) continue;
            clean_label(text_end + 1, close, label, sizeof(label));
            toc_entry(out, doc_path, src, label, &last, &count);
        }
    } else if (doc != NULL) {
        for (const char *p = doc; (p = next_tag(p, "a", &end)) != NULL; p = end) {
            const char *close = strstr(end, "</a");
            if (close == NULL || !attr(p, end, "href", src, sizeof(src))) continue;
            clean_label(end + 1, close, label, sizeof(label));
            toc_entry(out, doc_path, src, label, &last, &count);
        }
    }
    free(doc);
    if (count == 0) {
        for (int i = 0; i < spine_count; ++i) fprintf(out, "%ld\tPhần %d\n", spine[i].offset, i + 1);
    }
    fclose(out);
    ESP_LOGI(TAG, "table of contents: %d entries from %s", count ? count : spine_count, count == 0 ? "the reading order" : ncx[0] ? "NCX" : "nav");
}

// Tên sách và tác giả từ OPF (dc:title, dc:creator), mỗi thứ một dòng.
static void write_meta(const char *opf, const char *meta_path) {
    static const char *const tags[] = {"title", "creator"};
    FILE *out = fopen(meta_path, "w");
    if (out == NULL) return;
    for (int i = 0; i < 2; ++i) {
        char label[200] = "";
        const char *end, *tag = next_tag(opf, tags[i], &end);
        const char *close = tag ? strstr(end, "</") : NULL;
        if (close != NULL) clean_label(end + 1, close, label, sizeof(label));
        fprintf(out, "%s\n", label);
    }
    fclose(out);
}

// ---------- Cả cuốn ----------

bool epub_to_text(const char *epub_path, const char *out_path, const char *toc_path, const char *meta_path) {
    if (!zip_open(epub_path)) return false;
    bool ok = false;
    int chapters = 0, missing = 0;
    spine = calloc(MAX_SPINE, sizeof(*spine));
    spine_count = 0;
    char opf_path[256] = "", id[128], href[256], path[512];
    const char *end;

    char *container = zip_read_all("META-INF/container.xml", 64 * 1024);
    const char *tag = container ? next_tag(container, "rootfile", &end) : NULL;
    if (tag) attr(tag, end, "full-path", opf_path, sizeof(opf_path));
    free(container);

    char *opf = opf_path[0] ? zip_read_all(opf_path, 2 * 1024 * 1024) : NULL;
    memset(&h, 0, sizeof(h));
    h.out = opf ? fopen(out_path, "wb") : NULL;
    if (h.out == NULL) {
        ESP_LOGW(TAG, "%s: %s", epub_path, opf ? "cannot create the text file" : "no readable OPF");
        goto done;
    }
    // Kiểu dáng: mọi file CSS của sách.
    rules = calloc(MAX_RULES, sizeof(*rules));
    n_rules = 0;
    for (const char *item = opf; (item = next_tag(item, "item", &end)) != NULL; item = end) {
        if (!attr(item, end, "media-type", id, sizeof(id)) || strcmp(id, "text/css") != 0 ||
            !attr(item, end, "href", href, sizeof(href))) {
            continue;
        }
        resolve(opf_path, href, path, sizeof(path));
        char *css = zip_read_all(path, 512 * 1024);
        if (css != NULL) css_parse(css);
        free(css);
    }
    // Thứ tự đọc: từng itemref trong spine trỏ tới một item trong manifest qua id.
    for (const char *ref = opf; (ref = next_tag(ref, "itemref", &end)) != NULL; ref = end) {
        if (!attr(ref, end, "idref", id, sizeof(id))) continue;
        bool found = false;
        const char *item_end;
        for (const char *item = opf; !found && (item = next_tag(item, "item", &item_end)) != NULL; item = item_end) {
            char item_id[128];
            found = attr(item, item_end, "id", item_id, sizeof(item_id)) && strcmp(item_id, id) == 0 &&
                    attr(item, item_end, "href", href, sizeof(href));
        }
        zip_entry_t entry;
        if (found) resolve(opf_path, href, path, sizeof(path));
        if (!found || !zip_find(path, &entry)) {
            ++missing;
            continue;
        }
        h.state = S_TEXT;
        h.skip[0] = 0;
        h.line_start = true;
        h.pending_space = false;
        h.bold = h.italic = h.depth = 0;
        h.chapter_path = path;
        if (spine != NULL && spine_count < MAX_SPINE && (spine[spine_count].path = strdup(path)) != NULL) {
            spine[spine_count++].offset = h.total;
        }
        if (!zip_extract(&entry, html_sink, NULL)) {
            ESP_LOGW(TAG, "chapter %s failed to extract", path);
            if (h.failed) break;
        }
        newline();
        out_byte('\f');
        ++chapters;
    }
    if (h.buf_len > 0 && fwrite(h.buf, 1, h.buf_len, h.out) != h.buf_len) h.failed = true;
    const long written = ftell(h.out);
    if (fclose(h.out) != 0) h.failed = true;
    ok = chapters > 0 && !h.failed;
    ESP_LOGI(TAG, "%s: %d chapters, %d missing, %ld bytes of text, %d style rules, %d headings, %d bold, %d italic, %d centred, %d images, %d images skipped%s",
             epub_path, chapters, missing, written, n_rules, h.n_head, h.n_bold, h.n_italic, h.n_center, h.n_image,
             h.n_image_skipped,
             h.failed ? ", WRITE FAILED" : "");
    if (ok) write_toc(opf, opf_path, toc_path);
    if (ok) write_meta(opf, meta_path);
done:
    for (int i = 0; i < spine_count; ++i) free(spine[i].path);
    free(spine);
    spine = NULL;
    free(rules);
    rules = NULL;
    free(opf);
    zip_close();
    return ok;
}
