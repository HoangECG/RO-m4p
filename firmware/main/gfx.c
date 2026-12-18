#include "gfx.h"

#include <stddef.h>

#include "font.h"
#include "lang.h"

static int rotation;

void gfx_rotate(int r) { rotation = r; }

// Dọc (x, y) -> ngang gốc: cột = y, hàng = W-1-x; hướng ngang thì (x, y) là cột, hàng (hoặc đếm ngược lại).
// Điểm ảnh cột chẵn nằm ở nửa thấp của byte. Chỉ làm tối đi, để hai nét chữ chồng mép không xoá nhau.
static void put(uint8_t *fb, int x, int y, uint8_t gray) {
    int col = y, row = GFX_W - 1 - x;
    if (rotation == GFX_LANDSCAPE) col = x, row = y;
    if (rotation == GFX_LANDSCAPE_FLIP) col = GFX_H - 1 - x, row = GFX_W - 1 - y;
    if (col < 0 || col >= GFX_H || row < 0 || row >= GFX_W) return;
    uint8_t *b = fb + row * (GFX_H / 2) + col / 2;
    if (col & 1) {
        if (gray < (*b >> 4)) *b = (uint8_t)((*b & 0x0F) | (gray << 4));
    } else {
        if (gray < (*b & 0x0F)) *b = (uint8_t)((*b & 0xF0) | gray);
    }
}

void gfx_pixel(uint8_t *fb, int x, int y, uint8_t gray) { put(fb, x, y, gray); }

void gfx_fill(uint8_t *fb, int x, int y, int w, int h, uint8_t gray) {
    for (int j = y; j < y + h; ++j) {
        for (int i = x; i < x + w; ++i) {
            int col = j, row = GFX_W - 1 - i;
            if (rotation == GFX_LANDSCAPE) col = i, row = j;
            if (rotation == GFX_LANDSCAPE_FLIP) col = GFX_H - 1 - i, row = GFX_W - 1 - j;
            if (col < 0 || col >= GFX_H || row < 0 || row >= GFX_W) continue;
            uint8_t *b = fb + row * (GFX_H / 2) + col / 2;
            *b = col & 1 ? (uint8_t)((*b & 0x0F) | (gray << 4)) : (uint8_t)((*b & 0xF0) | gray);
        }
    }
}

int gfx_char(uint8_t *fb, int x, int baseline, int px, int style, uint32_t cp) {
    const glyph_t *g = font_glyph(px, style, cp);
    if (g == NULL) return 0;
    for (int gy = 0; gy < g->h; ++gy) {
        for (int gx = 0; gx < g->w; ++gx) {
            const uint8_t gray = g->gray[gy * g->w + gx];
            if (gray != 15) put(fb, x + g->left + gx, baseline - g->top + gy, gray);
        }
    }
    return g->advance;
}

int gfx_advance(int px, int style, uint32_t cp) {
    const glyph_t *g = font_glyph(px, style, cp);
    return g ? g->advance : 0;
}

// Ký tự UTF-8 kế tiếp của chuỗi; 0 ở cuối chuỗi. Byte sai cho U+FFFD.
static uint32_t next_cp(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    if (*p == 0) return 0;
    uint32_t cp = *p++;
    int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
    if (cp >= 0x80) cp = more ? cp & (0x3Fu >> more) : 0xFFFD;
    for (; more > 0 && (*p & 0xC0) == 0x80; --more) cp = (cp << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return more ? 0xFFFD : cp;
}

static int ui_percent = 100, ui_style;

void gfx_ui(int percent, int style) {
    ui_percent = percent;
    ui_style = style;
}

int gfx_width(int px, const char *utf8) {
    int w = 0;
    utf8 = tr(utf8);
    px = px * ui_percent / 100;
    for (uint32_t cp; (cp = next_cp(&utf8)) != 0;) w += gfx_advance(px, ui_style, cp);
    return w;
}

int gfx_text(uint8_t *fb, int x, int y, int px, const char *utf8, int max_w) {
    utf8 = tr(utf8);
    px = px * ui_percent / 100;
    const int style = ui_style;
    const int baseline = y + font_ascent(px, style);
    const int dots = gfx_advance(px, style, 0x2026);
    // Bề rộng cả chuỗi quyết định có cần dấu ba chấm không.
    int total = 0;
    for (const char *s = utf8; total <= max_w;) {
        const uint32_t cp = next_cp(&s);
        if (cp == 0) break;
        total += gfx_advance(px, style, cp);
    }
    const int limit = total > max_w ? max_w - dots : max_w;
    int w = 0;
    for (uint32_t cp; (cp = next_cp(&utf8)) != 0;) {
        if (w + gfx_advance(px, style, cp) > limit) {
            w += gfx_char(fb, x + w, baseline, px, style, 0x2026);
            break;
        }
        w += gfx_char(fb, x + w, baseline, px, style, cp);
    }
    return w;
}
