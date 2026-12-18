#include "dict.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"  // tinfl nằm trong ROM của chip

static const char *TAG = "dict";

#define IDX_MAX (12u * 1024 * 1024)
#define DEF_MAX (32u * 1024)  // nghĩa dài hơn thì cắt

static char *idx;           // cả file .idx: các mục "từ\0" + vị trí (4 byte) + độ dài (4 byte), số lớn trước
static uint32_t *entry;     // vị trí của từng mục trong idx
static uint32_t n_entries;
static FILE *data;          // file .dict hoặc .dict.dz
static char seq[8];         // sametypesequence của file .ifo
// File .dict.dz (dictzip): gzip chia thành các khối giải nén độc lập, mỗi khối chunk_len byte dữ liệu gốc.
static uint16_t *chunk_size;  // kích thước nén của từng khối; NULL = file .dict không nén
static uint32_t n_chunks, chunk_len, chunks_at;

void dict_close(void) {
    free(idx);
    free(entry);
    free(chunk_size);
    if (data != NULL) fclose(data);
    idx = NULL;
    entry = NULL;
    chunk_size = NULL;
    data = NULL;
    n_entries = 0;
}

bool dict_is_open(void) { return data != NULL; }

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// Đọc phần đầu gzip của file .dict.dz và bảng kích thước các khối (trường phụ "RA").
static bool dz_open(void) {
    uint8_t h[12], sub[4], ra[6];
    if (fread(h, 1, 12, data) != 12 || h[0] != 0x1F || h[1] != 0x8B || h[2] != 8 || !(h[3] & 4)) return false;
    const int xlen = h[10] | (h[11] << 8);
    long extra_end = 12 + xlen;
    bool found = false;
    while (!found && ftell(data) + 4 <= extra_end && fread(sub, 1, 4, data) == 4) {
        const int len = sub[2] | (sub[3] << 8);
        if (sub[0] != 'R' || sub[1] != 'A') {
            fseek(data, len, SEEK_CUR);
            continue;
        }
        if (fread(ra, 1, 6, data) != 6) return false;
        chunk_len = (uint32_t)(ra[2] | (ra[3] << 8));
        n_chunks = (uint32_t)(ra[4] | (ra[5] << 8));
        chunk_size = heap_caps_malloc(n_chunks * 2 + 2, MALLOC_CAP_SPIRAM);
        if (chunk_len == 0 || chunk_size == NULL || fread(chunk_size, 2, n_chunks, data) != n_chunks) return false;
        found = true;
    }
    if (!found) return false;
    fseek(data, extra_end, SEEK_SET);
    // Tên file gốc, chú thích, CRC của phần đầu.
    for (int flag = 8; flag <= 16; flag <<= 1) {
        if (!(h[3] & flag)) continue;
        for (int c; (c = fgetc(data)) > 0;) {
        }
    }
    if (h[3] & 2) fseek(data, 2, SEEK_CUR);
    chunks_at = (uint32_t)ftell(data);
    return true;
}

bool dict_open(const char *ifo_path) {
    char path[320], line[200];
    dict_close();
    const size_t base = strlen(ifo_path) - 4;  // bỏ ".ifo"
    if (base + 12 > sizeof(path)) return false;
    FILE *f = fopen(ifo_path, "r");
    if (f == NULL) return false;
    bool wide = false;
    seq[0] = 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "sametypesequence=", 17) == 0) snprintf(seq, sizeof(seq), "%.7s", line + 17);
        if (strcmp(line, "idxoffsetbits=64") == 0) wide = true;
    }
    fclose(f);
    if (wide) {
        ESP_LOGW(TAG, "%s: 64-bit offsets are not supported", ifo_path);
        return false;
    }

    snprintf(path, sizeof(path), "%.*s.idx", (int)base, ifo_path);
    f = fopen(path, "rb");
    long size = 0;
    if (f != NULL && fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size > 9 && (unsigned long)size <= IDX_MAX) idx = heap_caps_malloc((size_t)size + 1, MALLOC_CAP_SPIRAM);
    bool ok = idx != NULL && fseek(f, 0, SEEK_SET) == 0 && fread(idx, 1, (size_t)size, f) == (size_t)size;
    if (f != NULL) fclose(f);
    if (ok) {
        idx[size] = 0;
        // Đếm các mục rồi ghi vị trí của từng mục.
        for (int pass = 0; pass < 2 && ok; ++pass) {
            uint32_t n = 0;
            for (long at = 0; at < size; ++n) {
                if (pass) entry[n] = (uint32_t)at;
                at += (long)strlen(idx + at) + 9;
            }
            n_entries = n;
            if (!pass) ok = (entry = heap_caps_malloc(n * sizeof(uint32_t) + 4, MALLOC_CAP_SPIRAM)) != NULL;
        }
    }
    if (ok) {
        snprintf(path, sizeof(path), "%.*s.dict", (int)base, ifo_path);
        data = fopen(path, "rb");
        if (data == NULL) {
            strcat(path, ".dz");
            data = fopen(path, "rb");
            ok = data != NULL && dz_open();
        }
    }
    ESP_LOGI(TAG, "%s: %s, %u words, index %ld bytes, %s", ifo_path, ok ? "opened" : "NOT usable", (unsigned)n_entries, size,
             chunk_size ? "compressed" : "plain");
    if (!ok) dict_close();
    return ok;
}

// Đọc size byte dữ liệu gốc từ vị trí at vào out.
static bool data_read(uint32_t at, uint32_t size, char *out) {
    if (chunk_size == NULL) return fseek(data, (long)at, SEEK_SET) == 0 && fread(out, 1, size, data) == size;
    tinfl_decompressor *inflator = malloc(sizeof(tinfl_decompressor));
    uint8_t *packed = malloc(65536), *plain = heap_caps_malloc(chunk_len, MALLOC_CAP_SPIRAM);
    bool ok = inflator != NULL && packed != NULL && plain != NULL;
    for (uint32_t c = at / chunk_len; ok && size > 0; ++c) {
        uint32_t offset = chunks_at;
        for (uint32_t i = 0; i < c && i < n_chunks; ++i) offset += chunk_size[i];
        size_t in_n = c < n_chunks ? chunk_size[c] : 0, out_n = chunk_len;
        ok = in_n > 0 && fseek(data, (long)offset, SEEK_SET) == 0 && fread(packed, 1, in_n, data) == in_n;
        if (!ok) break;
        // Mỗi khối kết thúc bằng một lần xả, không phải khối cuối của dòng nén: tinfl dừng lại đòi thêm dữ liệu.
        tinfl_init(inflator);
        const tinfl_status status = tinfl_decompress(inflator, packed, &in_n, plain, plain, &out_n,
                                                     TINFL_FLAG_HAS_MORE_INPUT | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        const uint32_t skip = at % chunk_len, take = out_n > skip ? (uint32_t)out_n - skip : 0;
        const uint32_t n = take < size ? take : size;
        ok = status >= TINFL_STATUS_DONE && n > 0;
        if (ok) memcpy(out, plain + skip, n);
        out += n;
        at += n;
        size -= n;
    }
    free(inflator);
    free(packed);
    free(plain);
    return ok;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// Thứ tự của StarDict: không phân biệt hoa thường với chữ ASCII.
static int compare(const char *a, const char *b) {
    for (;; ++a, ++b) {
        const int d = lower((uint8_t)*a) - lower((uint8_t)*b);
        if (d != 0 || *a == 0) return d;
    }
}

static int find(const char *word) {
    uint32_t lo = 0, hi = n_entries;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (compare(idx + entry[mid], word) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < n_entries && compare(idx + entry[lo], word) == 0 ? (int)lo : -1;
}

// Ký tự UTF-8 kế tiếp; byte sai trả về chính nó.
static uint32_t next_cp(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t cp = *p++;
    int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
    if (more) cp &= 0x3Fu >> more;
    for (; more > 0 && (*p & 0xC0) == 0x80; --more) cp = (cp << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return cp;
}

static void put_cp(char **p, uint32_t cp) {
    const int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (n == 1) {
        *(*p)++ = (char)cp;
        return;
    }
    *(*p)++ = (char)((0xF00 >> n) | (cp >> (6 * (n - 1))));
    for (int i = n - 2; i >= 0; --i) *(*p)++ = (char)(0x80 | ((cp >> (6 * i)) & 0x3F));
}

// Chữ thường của các chữ Latin có dấu (đủ cho tiếng Việt và các tiếng Tây Âu).
static uint32_t lower_cp(uint32_t c) {
    if (c < 0x80) return (uint32_t)lower((int)c);
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x1EA0 && c <= 0x1EFF)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c + 1 : c;
    if (c == 0x1A0 || c == 0x1AF) return c + 1;
    return c;
}

static bool is_letter(uint32_t c) {
    return (c >= '0' && c <= '9') || lower((int)c) != (int)c || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c < 0x2000 && c != 0xD7 && c != 0xF7);
}

// Bỏ thẻ HTML / XDXF / Pango và đổi vài thực thể; thẻ xuống dòng thành ký tự xuống dòng.
static void strip_tags(char *s) {
    char *out = s;
    for (const char *p = s; *p;) {
        if (*p == '<') {
            const char *end = strchr(p, '>');
            if (end == NULL) break;
            const char *name = p[1] == '/' ? p + 2 : p + 1;
            if (strncasecmp(name, "br", 2) == 0 || strncasecmp(p, "</p", 3) == 0 || strncasecmp(p, "</div", 5) == 0 ||
                strncasecmp(p, "<li", 3) == 0 || strncasecmp(p, "</tr", 4) == 0) {
                *out++ = '\n';
            }
            p = end + 1;
        } else if (*p == '&') {
            static const struct {
                const char *name, *text;
            } entities[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&nbsp;", " "}};
            size_t i = 0;
            for (; i < sizeof(entities) / sizeof(entities[0]); ++i) {
                if (strncmp(p, entities[i].name, strlen(entities[i].name)) == 0) break;
            }
            if (i < sizeof(entities) / sizeof(entities[0])) {
                *out++ = entities[i].text[0];
                p += strlen(entities[i].name);
            } else {
                *out++ = *p++;
            }
        } else {
            *out++ = *p++;
        }
    }
    *out = 0;
}

static char *definition(int i, char *head, int head_size) {
    const char *word = idx + entry[i];
    const uint8_t *where = (const uint8_t *)word + strlen(word) + 1;
    uint32_t at = be32(where), size = be32(where + 4);
    if (size > DEF_MAX) size = DEF_MAX;
    char *text = malloc(size + 1);
    if (text == NULL || !data_read(at, size, text)) {
        free(text);
        return NULL;
    }
    text[size] = 0;  // chỉ lấy trường đầu tiên của mục (các trường cách nhau bằng byte 0)
    // Không có sametypesequence thì byte đầu của mỗi trường là kiểu của nó.
    char type = seq[0];
    if (type == 0 && size > 0) {
        type = text[0];
        memmove(text, text + 1, size);
    }
    if (type == 'h' || type == 'x' || type == 'g') strip_tags(text);
    snprintf(head, (size_t)head_size, "%s", word);
    return text;
}

char *dict_lookup(const char *raw, char *head, int head_size) {
    static const struct {
        const char *end, *put;
    } rules[] = {{"'s", ""}, {"ies", "y"}, {"es", ""}, {"s", ""}, {"ied", "y"}, {"ed", ""}, {"ed", "e"},
                 {"ing", ""}, {"ing", "e"}, {"er", ""}, {"est", ""}, {"ly", ""}};
    char word[128], low[128], form[136];
    if (data == NULL) return NULL;
    // Bỏ dấu câu ở hai đầu.
    const char *from = NULL, *to = NULL;
    for (const char *p = raw; *p;) {
        const char *start = p;
        if (!is_letter(next_cp(&p))) continue;
        if (from == NULL) from = start;
        to = p;
    }
    if (from == NULL || (size_t)(to - from) >= sizeof(word) - 4) return NULL;
    snprintf(word, sizeof(word), "%.*s", (int)(to - from), from);
    char *out = low;
    for (const char *p = word; *p;) {
        uint32_t c = next_cp(&p);
        if (c == 0x2019) c = '\'';
        put_cp(&out, lower_cp(c));
    }
    *out = 0;

    int i = find(word);
    if (i < 0) i = find(low);
    const size_t n = strlen(low);
    for (size_t r = 0; i < 0 && r < sizeof(rules) / sizeof(rules[0]); ++r) {
        const size_t e = strlen(rules[r].end);
        if (n <= e + 1 || strcmp(low + n - e, rules[r].end) != 0) continue;
        snprintf(form, sizeof(form), "%.*s%s", (int)(n - e), low, rules[r].put);
        i = find(form);
        // "running" -> "run": bỏ phụ âm lặp lại.
        const size_t m = strlen(form);
        if (i < 0 && rules[r].put[0] == 0 && m > 3 && form[m - 1] == form[m - 2]) {
            form[m - 1] = 0;
            i = find(form);
        }
    }
    ESP_LOGI(TAG, "lookup: %s", i >= 0 ? "found" : "not found");
    return i >= 0 ? definition(i, head, head_size) : NULL;
}
