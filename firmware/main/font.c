#include "font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ft2build.h"
#include FT_FREETYPE_H

extern const uint8_t regular_start[] asm("_binary_Roboto_Regular_ttf_start");
extern const uint8_t regular_end[] asm("_binary_Roboto_Regular_ttf_end");
extern const uint8_t bold_start[] asm("_binary_Roboto_Bold_ttf_start");
extern const uint8_t bold_end[] asm("_binary_Roboto_Bold_ttf_end");
extern const uint8_t italic_start[] asm("_binary_Roboto_Italic_ttf_start");
extern const uint8_t italic_end[] asm("_binary_Roboto_Italic_ttf_end");
extern const uint8_t bold_italic_start[] asm("_binary_Roboto_BoldItalic_ttf_start");
extern const uint8_t bold_italic_end[] asm("_binary_Roboto_BoldItalic_ttf_end");

static const char *TAG = "font";
static FT_Library lib;
static FT_Face faces[5];  // theo FONT_BOLD | FONT_ITALIC; ô 4 là phông giao diện (NULL = chưa chọn)
static int face_px[5];
static uint8_t *ui_file;  // nội dung file của phông giao diện, FreeType đọc thẳng từ đây

// Bảng băm địa chỉ mở, khoá là (cỡ chữ, mã ký tự) + 1 (0 = ô trống). Một cuốn sách tiếng Việt dùng vài trăm
// ký tự; giao diện thêm hai cỡ chữ nhỏ.
// Bảng (164 KB) nằm ở PSRAM: RAM trong chỉ có khoảng 130 KB, phải để dành cho Wi-Fi và USB.
#define SLOTS 8192
static struct slot {
    uint32_t key;
    glyph_t glyph;
} *cache;
static int cached;

// Kiểu chữ ở cỡ px, hoặc NULL nếu font không nạp được.
static FT_Face face_at(int px, int style) {
    static const struct {
        const uint8_t *start, *end;
    } files[4] = {
        {regular_start, regular_end}, {bold_start, bold_end}, {italic_start, italic_end}, {bold_italic_start, bold_italic_end},
    };
    if (style & FONT_UI) style = faces[4] ? 4 : 0;
    if (lib == NULL && FT_Init_FreeType(&lib) != 0) {
        lib = NULL;
        return NULL;
    }
    if (style < 4 && faces[style] == NULL &&
        FT_New_Memory_Face(lib, files[style].start, (FT_Long)(files[style].end - files[style].start), 0, &faces[style]) != 0) {
        ESP_LOGE(TAG, "embedded font style %d failed to load", style);
        faces[style] = NULL;
        return NULL;
    }
    if (px != face_px[style]) {
        if (FT_Set_Pixel_Sizes(faces[style], 0, (FT_UInt)px) != 0) return NULL;
        face_px[style] = px;
    }
    return faces[style];
}

int font_ascent(int px, int style) {
    const FT_Face face = face_at(px, style);
    return face ? (int)(face->size->metrics.ascender >> 6) : px;
}

// Độ phủ 0..255 của FreeType sang mức xám của panel. Thang xám GC16 của panel này không đều: CrossPoint đo
// mức 3 ở 22% và mức 5 ở 40% quãng từ đen tới trắng, và dùng đúng hai mức đó cho chữ khử răng cưa.
static uint8_t coverage_to_gray(uint8_t c) { return c >= 192 ? 0 : c >= 128 ? 3 : c >= 64 ? 5 : 15; }

const glyph_t *font_glyph(int px, int style, uint32_t cp) {
    const uint32_t key = ((uint32_t)px << 24 | (uint32_t)(style & 7) << 21 | cp) + 1;  // mã Unicode dài nhất 21 bit
    if (cache == NULL) cache = heap_caps_calloc(SLOTS, sizeof(*cache), MALLOC_CAP_SPIRAM);
    if (cache == NULL) return NULL;
    uint32_t i = (key * 2654435761u) % SLOTS;
    for (; cache[i].key != 0; i = (i + 1) % SLOTS) {
        if (cache[i].key == key) return &cache[i].glyph;
    }
    FT_Face face = cached < SLOTS * 3 / 4 ? face_at(px, style) : NULL;
    // Phông giao diện không có ký tự này (thường là chữ tiếng Việt): lấy của Roboto.
    if (face != NULL && face == faces[4] && FT_Get_Char_Index(face, cp) == 0) face = face_at(px, 0);
    if (face == NULL) return NULL;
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
    cache[i].key = key;
    cache[i].glyph = g;
    ++cached;
    return &cache[i].glyph;
}

bool font_ui_load(const char *path) {
    // Nét chữ đã dựng thuộc phông cũ: bỏ hết bảng nhớ đệm.
    for (int i = 0; cache != NULL && i < SLOTS; ++i) free(cache[i].glyph.gray);
    if (cache != NULL) memset(cache, 0, SLOTS * sizeof(*cache));
    cached = 0;
    if (faces[4] != NULL) FT_Done_Face(faces[4]);
    faces[4] = NULL;
    face_px[4] = 0;
    free(ui_file);
    ui_file = NULL;
    if (path == NULL) return true;

    FILE *f = fopen(path, "rb");
    long size = 0;
    if (f != NULL && fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size > 0 && size <= 8 * 1024 * 1024) ui_file = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM);
    bool ok = ui_file != NULL && fseek(f, 0, SEEK_SET) == 0 && fread(ui_file, 1, (size_t)size, f) == (size_t)size;
    if (f != NULL) fclose(f);
    ok = ok && (lib != NULL || FT_Init_FreeType(&lib) == 0) && FT_New_Memory_Face(lib, ui_file, size, 0, &faces[4]) == 0;
    if (!ok) {
        ESP_LOGW(TAG, "interface font %s not usable (%ld bytes)", path, size);
        faces[4] = NULL;
        free(ui_file);
        ui_file = NULL;
    }
    return ok;
}
