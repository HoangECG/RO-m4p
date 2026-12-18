#include "font.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "ft2build.h"
#include FT_FREETYPE_H

extern const uint8_t roboto_start[] asm("_binary_Roboto_Regular_ttf_start");
extern const uint8_t roboto_end[] asm("_binary_Roboto_Regular_ttf_end");

static const char *TAG = "font";
static FT_Library lib;
static FT_Face face;

// Bảng băm địa chỉ mở, khoá là mã ký tự + 1 (0 = ô trống). Một cuốn sách tiếng Việt dùng vài trăm ký tự.
#define SLOTS 2048
static struct {
    uint32_t key;
    glyph_t glyph;
} cache[SLOTS];
static int cached;

bool font_init(int px) {
    if (lib == NULL) {
        if (FT_Init_FreeType(&lib) != 0 ||
            FT_New_Memory_Face(lib, roboto_start, (FT_Long)(roboto_end - roboto_start), 0, &face) != 0) {
            ESP_LOGE(TAG, "FreeType or the embedded font failed to load");
            return false;
        }
    }
    for (int i = 0; i < SLOTS; ++i) free(cache[i].glyph.gray);
    memset(cache, 0, sizeof(cache));
    cached = 0;
    return FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px) == 0;
}

int font_ascent(void) { return (int)(face->size->metrics.ascender >> 6); }

// Độ phủ 0..255 của FreeType sang mức xám của panel. Thang xám GC16 của panel này không đều: CrossPoint đo
// mức 3 ở 22% và mức 5 ở 40% quãng từ đen tới trắng, và dùng đúng hai mức đó cho chữ khử răng cưa.
static uint8_t coverage_to_gray(uint8_t c) { return c >= 192 ? 0 : c >= 128 ? 3 : c >= 64 ? 5 : 15; }

const glyph_t *font_glyph(uint32_t cp) {
    uint32_t i = (cp * 2654435761u) % SLOTS;
    for (; cache[i].key != 0; i = (i + 1) % SLOTS) {
        if (cache[i].key == cp + 1) return &cache[i].glyph;
    }
    if (cached >= SLOTS * 3 / 4) return NULL;
    // Mã 0 của font là ô vuông "thiếu ký tự".
    if (FT_Load_Glyph(face, FT_Get_Char_Index(face, cp), FT_LOAD_RENDER) != 0) return NULL;
    const FT_GlyphSlot slot = face->glyph;
    const FT_Bitmap *bm = &slot->bitmap;
    glyph_t g = {
        .w = (int16_t)bm->width,
        .h = (int16_t)bm->rows,
        .left = (int16_t)slot->bitmap_left,
        .top = (int16_t)slot->bitmap_top,
        .advance = (int16_t)(slot->advance.x >> 6),
    };
    if (g.w > 0 && g.h > 0) {
        g.gray = malloc((size_t)g.w * g.h);
        if (g.gray == NULL) return NULL;
        for (int y = 0; y < g.h; ++y) {
            for (int x = 0; x < g.w; ++x) g.gray[y * g.w + x] = coverage_to_gray(bm->buffer[y * bm->pitch + x]);
        }
    }
    cache[i].key = cp + 1;
    cache[i].glyph = g;
    ++cached;
    return &cache[i].glyph;
}
