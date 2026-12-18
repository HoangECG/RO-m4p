#include "image.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "miniz.h"      // tinfl nằm trong ROM của chip
#include "rom/tjpgd.h"  // TJpgDec nằm trong ROM của chip: chỉ JPEG baseline 3 thành phần màu

#include "gfx.h"
#include "zip.h"

static const char *TAG = "image";

#define MAX_FILE (8 * 1024 * 1024)
#define MAX_SIDE 16384

static const uint8_t PNG_SIG[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

static uint32_t be16(const uint8_t *p) { return (uint32_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint8_t luma(const uint8_t *rgb, int step) {
    return (uint8_t)((rgb[0] * 77 + rgb[step] * 150 + rgb[2 * step] * 29) >> 8);
}

// ---------- Kích thước, đọc từ phần đầu file ----------

static bool header_size(const uint8_t *d, size_t n, int *w, int *h) {
    if (n >= 29 && memcmp(d, PNG_SIG, 8) == 0) {
        *w = (int)be32(d + 16);
        *h = (int)be32(d + 20);
        return d[28] == 0;  // PNG xen kẽ (interlaced) chưa đọc được
    }
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    for (size_t i = 2; i + 10 < n;) {
        if (d[i] != 0xFF) return false;
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) {
            ++i;
            continue;
        }
        if (marker == 0xC0) {
            *h = (int)be16(d + i + 5);
            *w = (int)be16(d + i + 7);
            return d[i + 9] == 3;  // bộ giải mã trong ROM không đọc JPEG xám
        }
        // Các kiểu nén khác (luỹ tiến...) hoặc đã tới dữ liệu ảnh mà chưa thấy kích thước.
        if ((marker >= 0xC1 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) || marker == 0xDA) {
            return false;
        }
        i += 2 + be16(d + i + 2);
    }
    return false;
}

typedef struct {
    uint8_t *data;
    size_t len, cap;
} head_t;

static bool head_sink(const uint8_t *data, size_t len, void *ctx) {
    head_t *m = ctx;
    if (len > m->cap - m->len) len = m->cap - m->len;
    memcpy(m->data + m->len, data, len);
    m->len += len;
    return m->len < m->cap;
}

bool image_size(const char *path, int *w, int *h) {
    zip_entry_t e;
    if (!zip_find(path, &e) || e.size > MAX_FILE) return false;
    // Kích thước của JPEG nằm sau phần EXIF, có khi dài vài chục KB.
    head_t m = {.data = malloc(128 * 1024), .cap = 128 * 1024};
    if (m.data == NULL) return false;
    zip_extract(&e, head_sink, &m);
    const bool ok = header_size(m.data, m.len, w, h) && *w > 0 && *h > 0 && *w <= MAX_SIDE && *h <= MAX_SIDE;
    free(m.data);
    return ok;
}

// ---------- Thu nhỏ: nhận từng hàng xám của ảnh gốc, lấy trung bình vào ảnh đích ----------

typedef struct {
    int w, h, tw, th;  // ảnh gốc và ảnh đích
    uint8_t *out;      // tw x th, 8 bit xám
    uint32_t *sum;
    uint16_t *count;
    int sy, ty;
} scaler_t;

static bool scaler_init(scaler_t *s, int w, int h) {
    s->w = w;
    s->h = h;
    if (s->tw > w) s->tw = w;
    if (s->th > h) s->th = h;
    s->out = malloc((size_t)s->tw * s->th);
    s->sum = calloc((size_t)s->tw, sizeof(uint32_t));
    s->count = calloc((size_t)s->tw, sizeof(uint16_t));
    s->sy = s->ty = 0;
    if (s->out == NULL || s->sum == NULL || s->count == NULL) return false;
    memset(s->out, 255, (size_t)s->tw * s->th);
    return true;
}

static void scaler_free(scaler_t *s) {
    free(s->out);
    free(s->sum);
    free(s->count);
}

static void scaler_row(scaler_t *s, const uint8_t *gray) {
    if (s->sy >= s->h) return;
    for (int x = 0; x < s->w; ++x) {
        const int tx = (int)((int64_t)x * s->tw / s->w);
        s->sum[tx] += gray[x];
        ++s->count[tx];
    }
    ++s->sy;
    const int next_ty = (int)((int64_t)s->sy * s->th / s->h);
    if (next_ty == s->ty) return;
    for (int tx = 0; tx < s->tw; ++tx) {
        if (s->count[tx]) s->out[s->ty * s->tw + tx] = (uint8_t)(s->sum[tx] / s->count[tx]);
        s->sum[tx] = 0;
        s->count[tx] = 0;
    }
    s->ty = next_ty;
}

// ---------- JPEG ----------

typedef struct {
    const uint8_t *data;
    size_t len, pos;
    uint8_t *gray;
    int w, h;
} jpeg_io_t;

static UINT jpeg_in(JDEC *jd, BYTE *out, UINT len) {
    jpeg_io_t *io = jd->device;
    if (len > io->len - io->pos) len = (UINT)(io->len - io->pos);
    if (out != NULL) memcpy(out, io->data + io->pos, len);
    io->pos += len;
    return len;
}

static UINT jpeg_out(JDEC *jd, void *bitmap, JRECT *rect) {
    jpeg_io_t *io = jd->device;
    const uint8_t *rgb = bitmap;
    for (int y = rect->top; y <= rect->bottom; ++y) {
        for (int x = rect->left; x <= rect->right; ++x, rgb += 3) {
            if (x < io->w && y < io->h) io->gray[y * io->w + x] = luma(rgb, 1);
        }
    }
    return 1;
}

static bool jpeg_decode(const uint8_t *data, size_t len, scaler_t *s) {
    jpeg_io_t io = {.data = data, .len = len};
    JDEC jd;
    void *pool = malloc(8192);
    bool ok = pool != NULL && jd_prepare(&jd, jpeg_in, pool, 8192, &io) == JDR_OK;
    if (ok) {
        // Bộ giải mã tự thu nhỏ 2, 4, 8 lần; phần còn lại do scaler làm.
        int shift = 0;
        while (shift < 3 && (int)(jd.width >> (shift + 1)) >= s->tw && (int)(jd.height >> (shift + 1)) >= s->th) ++shift;
        io.w = (int)(jd.width >> shift);
        io.h = (int)(jd.height >> shift);
        io.gray = io.w > 0 && io.h > 0 ? malloc((size_t)io.w * io.h) : NULL;
        ok = io.gray != NULL && scaler_init(s, io.w, io.h) && jd_decomp(&jd, jpeg_out, (BYTE)shift) == JDR_OK;
        for (int y = 0; ok && y < io.h; ++y) scaler_row(s, io.gray + (size_t)y * io.w);
    }
    free(io.gray);
    free(pool);
    return ok;
}

// ---------- PNG ----------

typedef struct {
    scaler_t *s;
    int depth, type, pixel_bytes, row_bytes, fill;
    uint8_t *cur, *prev, *gray;  // hàng đang nhận (byte đầu là kiểu lọc), hàng trước, hàng xám
    uint8_t palette[256];
} png_t;

static int png_sample(const uint8_t *row, int x, int depth) {
    return (row[x * depth / 8] >> (8 - depth - x * depth % 8)) & ((1 << depth) - 1);
}

static uint8_t over_white(int gray, int alpha) { return (uint8_t)((gray * alpha + 255 * (255 - alpha)) / 255); }

// Một hàng đã đủ byte: gỡ lọc, đổi sang xám, đưa cho scaler.
static void png_row(png_t *p) {
    uint8_t *c = p->cur + 1;
    const uint8_t *u = p->prev + 1;
    const int n = p->row_bytes, b = p->pixel_bytes;
    for (int i = 0; i < n; ++i) {
        const int left = i >= b ? c[i - b] : 0, up = u[i], corner = i >= b ? u[i - b] : 0;
        int predicted = 0;
        switch (p->cur[0]) {
            case 1: predicted = left; break;
            case 2: predicted = up; break;
            case 3: predicted = (left + up) >> 1; break;
            case 4: {
                const int pa = abs(up - corner), pb = abs(left - corner), pc = abs(left + up - 2 * corner);
                predicted = pa <= pb && pa <= pc ? left : pb <= pc ? up : corner;
                break;
            }
        }
        c[i] = (uint8_t)(c[i] + predicted);
    }
    const int step = p->depth == 16 ? 2 : 1;  // mẫu 16 bit: lấy byte cao
    for (int x = 0; x < p->s->w; ++x) {
        switch (p->type) {
            case 0:
                p->gray[x] = p->depth < 8 ? (uint8_t)(png_sample(c, x, p->depth) * 255 / ((1 << p->depth) - 1)) : c[x * step];
                break;
            case 2: p->gray[x] = luma(c + x * 3 * step, step); break;
            case 3: p->gray[x] = p->palette[p->depth < 8 ? png_sample(c, x, p->depth) : c[x]]; break;
            case 4: p->gray[x] = over_white(c[x * 2 * step], c[x * 2 * step + step]); break;
            default: p->gray[x] = over_white(luma(c + x * 4 * step, step), c[x * 4 * step + 3 * step]); break;
        }
    }
    scaler_row(p->s, p->gray);
    uint8_t *swap = p->cur;
    p->cur = p->prev;
    p->prev = swap;
}

static bool png_decode(const uint8_t *data, size_t len, scaler_t *s) {
    static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
    png_t p = {.s = s};
    tinfl_decompressor *inflator = malloc(sizeof(tinfl_decompressor));
    uint8_t *dict = malloc(TINFL_LZ_DICT_SIZE);
    size_t dict_ofs = 0;
    bool ready = false, done = inflator == NULL || dict == NULL;
    memset(p.palette, 0, sizeof(p.palette));
    for (size_t pos = 8; !done && pos + 12 <= len;) {
        const uint32_t size = be32(data + pos);
        const uint8_t *type = data + pos + 4, *chunk = data + pos + 8;
        if (size > len - pos - 12) break;
        if (memcmp(type, "IHDR", 4) == 0 && size >= 13 && !ready) {
            const int w = (int)be32(chunk), h = (int)be32(chunk + 4);
            p.depth = chunk[8];
            p.type = chunk[9];
            const int ch = p.type <= 6 ? channels[p.type] : 0;
            const bool depth_ok = p.depth == 8 || (p.depth == 16 && p.type != 3) ||
                                  ((p.depth == 1 || p.depth == 2 || p.depth == 4) && (p.type == 0 || p.type == 3));
            if (ch == 0 || !depth_ok || chunk[12] != 0 || w <= 0 || h <= 0 || w > MAX_SIDE || h > MAX_SIDE) break;
            p.pixel_bytes = ch * p.depth >= 8 ? ch * p.depth / 8 : 1;
            p.row_bytes = (w * ch * p.depth + 7) / 8;
            p.cur = calloc(1, (size_t)p.row_bytes + 1);
            p.prev = calloc(1, (size_t)p.row_bytes + 1);
            p.gray = malloc((size_t)w);
            if (p.cur == NULL || p.prev == NULL || p.gray == NULL || !scaler_init(s, w, h)) break;
            tinfl_init(inflator);
            ready = true;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            for (uint32_t i = 0; i < size / 3 && i < 256; ++i) p.palette[i] = luma(chunk + i * 3, 1);
        } else if (memcmp(type, "tRNS", 4) == 0 && p.type == 3) {
            // Màu trong suốt của bảng màu: coi như nền trắng.
            for (uint32_t i = 0; i < size && i < 256; ++i) {
                if (chunk[i] < 128) p.palette[i] = 255;
            }
        } else if (memcmp(type, "IDAT", 4) == 0 && ready) {
            const uint8_t *in = chunk;
            size_t avail = size;
            while (avail > 0 && !done) {
                size_t in_n = avail, out_n = TINFL_LZ_DICT_SIZE - dict_ofs;
                const tinfl_status status = tinfl_decompress(inflator, in, &in_n, dict, dict + dict_ofs, &out_n,
                                                             TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
                in += in_n;
                avail -= in_n;
                for (size_t k = 0; k < out_n; ++k) {
                    p.cur[p.fill++] = dict[dict_ofs + k];
                    if (p.fill == p.row_bytes + 1) {
                        png_row(&p);
                        p.fill = 0;
                    }
                }
                dict_ofs = (dict_ofs + out_n) & (TINFL_LZ_DICT_SIZE - 1);
                done = status <= TINFL_STATUS_DONE || (in_n == 0 && out_n == 0);
            }
        } else if (memcmp(type, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + size;
    }
    free(inflator);
    free(dict);
    free(p.cur);
    free(p.prev);
    free(p.gray);
    return ready && s->sy > 0;  // ảnh cụt vẫn vẽ phần đã đọc được
}

// ---------- Vẽ ----------

// 16 mức xám, lan sai số kiểu Floyd-Steinberg.
static void blit(const scaler_t *s, uint8_t *fb, int x0, int y0) {
    const int tw = s->tw;
    int16_t *error = calloc(2 * ((size_t)tw + 2), sizeof(int16_t));
    if (error == NULL) return;
    int16_t *cur = error, *next = error + tw + 2;
    for (int y = 0; y < s->th; ++y) {
        memset(next, 0, ((size_t)tw + 2) * sizeof(int16_t));
        for (int x = 0; x < tw; ++x) {
            int v = s->out[y * tw + x] + cur[x + 1] / 16;
            v = v < 0 ? 0 : v > 255 ? 255 : v;
            const int level = (v + 8) / 17, e = v - level * 17;
            gfx_pixel(fb, x0 + x, y0 + y, (uint8_t)level);
            cur[x + 2] += (int16_t)(e * 7);
            next[x] += (int16_t)(e * 3);
            next[x + 1] += (int16_t)(e * 5);
            next[x + 2] += (int16_t)e;
        }
        int16_t *swap = cur;
        cur = next;
        next = swap;
    }
    free(error);
}

// Giải mã ảnh ở path vào s->out, thu nhỏ còn s->tw x s->th.
static bool decode(const char *path, scaler_t *s) {
    const int64_t t0 = esp_timer_get_time();
    zip_entry_t e;
    if (s->tw <= 0 || s->th <= 0 || !zip_find(path, &e)) {
        ESP_LOGW(TAG, "%s: not found", path);
        return false;
    }
    uint8_t *data = (uint8_t *)zip_read_all(path, MAX_FILE);
    const bool png = data != NULL && e.size >= 8 && memcmp(data, PNG_SIG, 8) == 0;
    const bool ok = data != NULL && (png ? png_decode(data, e.size, s) : jpeg_decode(data, e.size, s));
    ESP_LOGI(TAG, "%s: %s %dx%d -> %dx%d, %s in %d ms", path, png ? "PNG" : "JPEG", s->w, s->h, s->tw, s->th,
             ok ? "decoded" : "FAILED", (int)((esp_timer_get_time() - t0) / 1000));
    free(data);
    return ok;
}

void image_draw(const char *path, uint8_t *fb, int x, int y, int w, int h) {
    scaler_t s = {.tw = w, .th = h};
    if (decode(path, &s)) blit(&s, fb, x, y);
    scaler_free(&s);
}

static void fit(int w, int h, int max_w, int max_h, int *out_w, int *out_h) {
    *out_w = w;
    *out_h = h;
    if (*out_w > max_w) {
        *out_h = (int)((int64_t)*out_h * max_w / *out_w);
        *out_w = max_w;
    }
    if (*out_h > max_h) {
        *out_w = (int)((int64_t)*out_w * max_h / *out_h);
        *out_h = max_h;
    }
    if (*out_w < 1) *out_w = 1;
    if (*out_h < 1) *out_h = 1;
}

// Lấy ảnh đích ra khỏi scaler (người gọi free), giải phóng phần còn lại.
static uint8_t *scaler_take(scaler_t *s, bool ok, int *w, int *h) {
    uint8_t *out = ok ? s->out : NULL;
    if (ok) s->out = NULL;
    *w = s->tw;
    *h = s->th;
    scaler_free(s);
    return out;
}

uint8_t *image_thumbnail(const char *path, int max_w, int max_h, int *w, int *h) {
    int iw, ih;
    if (!image_size(path, &iw, &ih)) return NULL;
    scaler_t s = {0};
    fit(iw, ih, max_w, max_h, &s.tw, &s.th);
    return scaler_take(&s, decode(path, &s), w, h);
}

uint8_t *image_shrink(const uint8_t *gray, int w, int h, int max_w, int max_h, int *out_w, int *out_h) {
    scaler_t s = {0};
    fit(w, h, max_w, max_h, &s.tw, &s.th);
    const bool ok = scaler_init(&s, w, h);
    for (int y = 0; ok && y < h; ++y) scaler_row(&s, gray + (size_t)y * w);
    return scaler_take(&s, ok, out_w, out_h);
}

void image_blit(const uint8_t *gray, int w, int h, uint8_t *fb, int x, int y) {
    const scaler_t s = {.out = (uint8_t *)gray, .tw = w, .th = h};
    blit(&s, fb, x, y);
}

uint8_t *image_file_thumbnail(const char *file, int max_w, int max_h, int *w, int *h) {
    const int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(file, "rb");
    long size = 0;
    if (f != NULL && fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    uint8_t *data = size >= 8 && size <= MAX_FILE ? malloc((size_t)size) : NULL;
    bool ok = data != NULL && fseek(f, 0, SEEK_SET) == 0 && fread(data, 1, (size_t)size, f) == (size_t)size;
    if (f != NULL) fclose(f);
    int iw = 0, ih = 0;
    ok = ok && header_size(data, (size_t)size, &iw, &ih) && iw > 0 && ih > 0 && iw <= MAX_SIDE && ih <= MAX_SIDE;
    scaler_t s = {0};
    if (ok) {
        fit(iw, ih, max_w, max_h, &s.tw, &s.th);
        ok = memcmp(data, PNG_SIG, 8) == 0 ? png_decode(data, (size_t)size, &s) : jpeg_decode(data, (size_t)size, &s);
    }
    ESP_LOGI(TAG, "%s: %dx%d -> %dx%d, %s in %d ms", file, iw, ih, s.tw, s.th, ok ? "decoded" : "FAILED",
             (int)((esp_timer_get_time() - t0) / 1000));
    free(data);
    return scaler_take(&s, ok, w, h);
}

uint8_t *image_cover(const uint8_t *gray, int w, int h, int out_w, int out_h, bool whole) {
    uint8_t *out = malloc((size_t)out_w * out_h);
    if (out == NULL) return NULL;
    // Bước đi trên ảnh gốc cho mỗi điểm ảnh đích (16.16): lấy theo chiều cần phóng nhiều hơn để phủ kín,
    // hoặc chiều cần phóng ít hơn để hiện cả ảnh (khi đó toạ độ ra ngoài ảnh gốc, để trắng).
    const int64_t sx = ((int64_t)w << 16) / out_w, sy = ((int64_t)h << 16) / out_h, step = (sx < sy) != whole ? sx : sy;
    const int64_t x0 = (((int64_t)w << 16) - step * out_w) / 2, y0 = (((int64_t)h << 16) - step * out_h) / 2;
    for (int y = 0; y < out_h; ++y) {
        const int64_t py = y0 + y * step;
        if (py < 0 || (py >> 16) >= h) {
            memset(out + (size_t)y * out_w, 255, (size_t)out_w);
            continue;
        }
        const int iy = (int)(py >> 16), fy = (int)((py >> 8) & 255), iy1 = iy + 1 < h ? iy + 1 : h - 1;
        const uint8_t *r0 = gray + (size_t)iy * w, *r1 = gray + (size_t)iy1 * w;
        for (int x = 0; x < out_w; ++x) {
            const int64_t px = x0 + x * step;
            if (px < 0 || (px >> 16) >= w) {
                out[(size_t)y * out_w + x] = 255;
                continue;
            }
            const int ix = (int)(px >> 16), fx = (int)((px >> 8) & 255), ix1 = ix + 1 < w ? ix + 1 : w - 1;
            const int top = r0[ix] * (256 - fx) + r0[ix1] * fx, bottom = r1[ix] * (256 - fx) + r1[ix1] * fx;
            out[(size_t)y * out_w + x] = (uint8_t)((top * (256 - fy) + bottom * fy) >> 16);
        }
    }
    return out;
}
