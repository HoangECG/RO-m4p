// M1: bản thử panel và cảm ứng cho Metalio E-Ink 4 Plus.
// Panel, bus I2C và bộ mở rộng IO do mã của hãng (components/vendor_epd) điều khiển;
// file này chỉ gọi vào đó theo đúng trình tự hãng dùng trong epd_refresh.cc.
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "boards/common/bus/i2c/shared_i2c_bus.h"
#include "config.h"
#include "epd_board_adapter.h"
#include "epub.h"
#include "epd_highlevel.h"
#include "epd_panel.h"
#include "epdiy.h"
#include "font8x8_basic.h"
#include "font.h"
#include "gfx.h"
#include "icons.h"
#include <limits.h>
#include <math.h>

#include "image.h"
#include "lang.h"
#include "update.h"
#include "esp_app_desc.h"
#include "my_waveform.h"
#include "qrcode.h"
#include "reader.h"
#include "sdcard.h"
#include "transfer.h"
#include "usbdrive.h"
#include "zip.h"

#define W DISPLAY_WIDTH   // 684, màn hình dọc
#define H DISPLAY_HEIGHT  // 1216
#define WHITE 0xF0
#define BLACK 0x00

#define P1_VOL_UP 0x01
#define P1_VOL_DOWN 0x02
#define P1_POWER 0x80

#define FL_DUTY_MAX (1023 * BOARD_FRONTLIGHT_MAX_OUTPUT_PERCENT / 100)
#define POLL_MS 20
#define PATTERN_COUNT 4
// Không đọc được bản ghi hiệu chỉnh thì dùng mức "trung bình" trong ba mức 1200 / 1600 / 2000 mV của hãng.
#define VCOM_DEFAULT_MV 1600

static const char *TAG = "m1";
static EpdiyHighlevelState *hl;
static bool panel_state_unknown = true;  // chưa biết trên kính đang có hình gì

// ---------- Vẽ theo toạ độ màn hình dọc ----------

// Dọc -> ngang gốc của panel, giống epd_logical_to_physical của hãng.
static void fill(int x, int y, int w, int h, uint8_t color) {
    const EpdRect r = {.x = y, .y = W - x - w, .width = h, .height = w};
    epd_fill_rect(r, color, hl->front_fb);
}

static void text(int x, int y, int scale, const char *s) {
    for (; *s; ++s, x += 8 * scale) {
        const char *glyph = font8x8_basic[(unsigned char)*s & 0x7F];
        for (int row = 0; row < 8; ++row) {
            for (int col = 0; col < 8; ++col) {
                if (glyph[row] & (1 << col)) fill(x + col * scale, y + row * scale, scale, scale, BLACK);
            }
        }
    }
}

static void draw_bars(void) {
    for (int g = 0; g < 16; ++g) {
        fill(0, g * (H / 16), W, H / 16, (uint8_t)(g << 4));
        char label[4] = {(char)('0' + g / 10), (char)('0' + g % 10), 0, 0};
        fill(8, g * (H / 16) + 8, 56, 32, WHITE);
        text(12, g * (H / 16) + 12, 3, label);
    }
}

static void draw_text_page(int variant, const char *title) {
    static const char *lines[] = {
        "The quick brown fox jumps",  "over the lazy dog. 0123456789",
        "Sphinx of black quartz,",    "judge my vow. RO-m4p M1 test.",
        "Pack my box with five dozen", "liquor jugs! (iI lL 1 oO 0)",
    };
    text(24, 16, 3, title ? title : variant ? "PAGE B  [top of screen]" : "PAGE A  [top of screen]");
    for (int i = 0; i < 30; ++i) text(24, 64 + i * 30, 3, lines[(i + variant) % 6]);
    for (int i = 0; i < 12; ++i) text(24, 980 + i * 18, 2, lines[(i + variant * 3) % 6]);
}

static void draw_alignment(void) {
    fill(0, 0, W, 2, BLACK);
    fill(0, H - 2, W, 2, BLACK);
    fill(0, 0, 2, H, BLACK);
    fill(W - 2, 0, 2, H, BLACK);
    for (int x = 100; x < W; x += 100) fill(x, 0, 1, H, BLACK);
    for (int y = 100; y < H; y += 100) fill(0, y, W, 1, BLACK);
    // Ô caro 1 px ở bốn góc và giữa: lộ ra sọc hoặc lệch cột.
    static const int spots[5][2] = {{10, 10}, {W - 74, 10}, {10, H - 74}, {W - 74, H - 74}, {W / 2 - 32, H / 2 - 32}};
    for (int s = 0; s < 5; ++s) {
        for (int y = 0; y < 64; ++y) {
            for (int x = y & 1; x < 64; x += 2) fill(spots[s][0] + x, spots[s][1] + y, 1, 1, BLACK);
        }
    }
    fill(110, 30, 330, 40, WHITE);
    text(116, 38, 3, "TOP-LEFT 684x1216");
    fill(110, H - 70, 290, 40, WHITE);
    text(116, H - 62, 3, "BOTTOM-LEFT");
}

static void draw_pattern(int pattern, int variant) {
    epd_hl_set_all_white(hl);
    if (pattern == 1) draw_bars();
    if (pattern == 2) draw_text_page(variant, NULL);
    if (pattern == 3) draw_alignment();
}

// ---------- Làm mới màn hình ----------

static int phases_of(const EpdWaveform *wf, int mode) {
    for (int i = 0; i < wf->num_modes; ++i) {
        if (wf->mode_data[i]->type == mode) return wf->mode_data[i]->range_data[0]->phases;
    }
    return -1;
}

// Sóng lật trang của CrossPoint: bảng GC16 rút gọn 36 pha của hãng, sửa theo gc16_reinforce_same_color và
// gc16_adjust_endpoint_transitions trong Free-Ink/epdiy (nhánh esp32s31, commit 76d3793, LGPL-3.0).
// Điểm ảnh đổi màu đi theo bảng rút gọn; điểm ảnh giữ nguyên không chớp, riêng trắng và đen được ấn thêm
// hai pha cùng màu để theo kịp phần vừa vẽ lại.
static EpdWaveformPhases page_phases;
static const EpdWaveformPhases *page_ranges[] = {&page_phases};
static const EpdWaveformMode page_mode = {.type = 2, .temp_ranges = 1, .range_data = page_ranges};
static const EpdWaveformMode *page_modes[] = {&page_mode};
static EpdWaveform page_wf = {.num_modes = 1, .num_temp_ranges = 1, .mode_data = page_modes};

// Bảng: [pha][màu đích][màu nguồn / 4], hai bit mỗi màu nguồn, nguồn chia hết cho 4 nằm ở hai bit cao.
// 1 = đẩy về đen, 2 = đẩy về trắng. Màu 0 = đen, 15 = trắng.
static void page_wf_build(void) {
    const EpdWaveform *fast = my_waveform_fast();
    if (fast == NULL) return;
    const EpdWaveformPhases *src = fast->mode_data[1]->range_data[0];
    const int n = src->phases;
    uint8_t (*d)[16][4] = heap_caps_malloc((size_t)n * 64, MALLOC_CAP_SPIRAM);
    if (d == NULL) return;
    memcpy(d, src->luts, (size_t)n * 64);
    for (int f = 0; f < n; ++f) {
        for (int gray = 0; gray < 16; ++gray) d[f][gray][gray / 4] &= (uint8_t)~(3u << (6 - 2 * (gray % 4)));
    }
    for (int f = n - 3; f <= n - 2; ++f) {
        d[f][0][0] |= 1 << 6;  // đen giữ đen
        d[f][15][3] |= 2;      // trắng giữ trắng
    }
    // Trắng sang đen bớt một pha đẩy đen, đen sang trắng thêm một pha đẩy trắng.
    for (int f = n - 2; f >= 0; --f) {
        if ((d[f][0][3] & 3) == 1) {
            d[f][0][3] &= (uint8_t)~3u;
            break;
        }
    }
    for (int f = n - 3; f >= 0; --f) {
        if ((d[f][15][0] >> 6) == 2 && (d[f + 1][15][0] >> 6) == 0) {
            d[f + 1][15][0] |= 2 << 6;
            break;
        }
    }
    page_phases.phases = n;
    page_phases.luts = (const uint8_t *)d;
    page_wf.temp_intervals = fast->temp_intervals;
}

static const EpdWaveform *page_waveform(void) { return page_phases.luts ? &page_wf : &MY_WAVEFORM; }

static bool clear_next;  // chỉ bản thử lưu ảnh dùng: chạy 3 chu kỳ đen/trắng của hãng trước lần vẽ kế tiếp

// Vẽ front_fb ra kính và ghi thời gian. full = vẽ mọi điểm ảnh; ngược lại chỉ điểm ảnh thay đổi.
static void refresh(const char *name, const EpdWaveform *wf, enum EpdDrawMode mode, bool full) {
    // Như CrossPoint: khung đầu tiên sau khi bật máy, và khung sau một lần vẽ lỗi, kéo mọi điểm ảnh bằng GC16
    // đầy đủ. Bảng này đưa cả điểm ảnh giữ nguyên qua màu đối diện rồi về lại, nên không cần pha xoá riêng.
    const bool resync = panel_state_unknown;
    if (resync) {
        wf = &MY_WAVEFORM;
        mode = MODE_GC16;
        full = true;
    }
    const bool clear = clear_next;
    clear_next = false;
    epd_hl_waveform(hl, wf);
    const int64_t t0 = esp_timer_get_time();
    epd_poweron();
    const int64_t t1 = esp_timer_get_time();
    enum EpdDrawError err = EPD_DRAW_EMPTY_LINE_QUEUE;
    if (epd_board_adapter_tps_ok()) {
        if (clear) {
            err = epd_clear_checked();
            if (err == EPD_DRAW_SUCCESS) err = epd_hl_update_screen_from_white(hl, mode, 25);
        } else if (full) {
            err = epd_hl_update_screen_full(hl, mode, 25);
        } else {
            err = epd_hl_update_screen(hl, (enum EpdDrawMode)(mode | MODE_EQUALIZE_BLACK), 25);
        }
    }
    const int64_t t2 = esp_timer_get_time();
    epd_poweroff();
    panel_state_unknown = err != EPD_DRAW_SUCCESS;
    const int phases = phases_of(wf, mode);
    const int draw_ms = (int)((t2 - t1) / 1000);
    ESP_LOGI(TAG, "refresh %s: phases=%d %s%s%s poweron=%d ms draw=%d ms (%d ms/phase) err=0x%x", name, phases,
             full ? "full" : "changed-only", resync ? " resync" : "", clear ? " after-clear" : "",
             (int)((t1 - t0) / 1000), draw_ms, phases > 0 && !clear ? draw_ms / phases : 0, (unsigned)err);
}

// ---------- Lật trang và làm sạch định kỳ ----------

// Số trang giữa hai lần làm sạch; 0 = tắt. Lưu trong NVS.
static const int clean_choices[] = {0, 1, 5, 10, 15, 20, 30, 40};
static int clean_every = 15;
static int pages_until_clean;

static void clean_every_load(void) {
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READONLY, &nvs) != ESP_OK) return;
    int32_t v;
    if (nvs_get_i32(nvs, "clean_every", &v) == ESP_OK && v >= 0 && v <= 40) clean_every = (int)v;
    nvs_close(nvs);
}

static void clean_every_cycle(void) {
    size_t i = 0;
    const size_t count = sizeof(clean_choices) / sizeof(clean_choices[0]);
    while (i < count && clean_choices[i] != clean_every) ++i;
    clean_every = clean_choices[(i + 1) % count];
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("ro", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_i32(nvs, "clean_every", clean_every);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "clean every %d pages (0 = off), saved: %s", clean_every, esp_err_to_name(err));
}

// ---------- Cài đặt (PLAN mục 7.3), lưu trong NVS ----------

static int set_font = 36, set_line = 13, set_margin = 32, set_justify = 1, set_images = 1, set_status = 1, set_bright = 60,
           set_warm = 50, set_swap_vol = 0, set_ui_size = 115, set_ui_font = 0, set_sleep_after = 10, set_sleep_img = 0, set_sleep_off = 30,
           set_sleep_fit = 0, set_sleep_order = 0, set_sleep_wake = 0, set_lang = LANG_VI, set_orient = GFX_PORTRAIT, set_read_font = 0, set_st_page = 1, set_st_pct = 1,
           set_st_title = 2, set_st_bar = 0, set_st_batt = 1, set_batt_pct = 1;
static const int three_choices[] = {0, 1, 2};
static const int sleep_off_choices[] = {0, 10, 30, 60, 180};  // phút ngủ rồi mới tắt nguồn hẳn; 0 = tắt ngay
static const int sleep_after_choices[] = {0, 5, 10, 15, 30, 60};  // phút không thao tác; 0 = không tự ngủ
static const int sleep_img_choices[] = {0, 1, 2};  // ảnh trong thư mục waiting_screen, bìa sách đang đọc, giữ trang đang đọc
// Cỡ giao diện: chữ và chiều cao các dòng nhân với set_ui_size / 100 (Nhỏ 100, Vừa 115, Lớn 130).
#define S(v) ((v) * set_ui_size / 100)
static const int ui_size_choices[] = {100, 115, 130};
// Phông chữ giao diện và phông chữ đọc sách: 0 = Roboto có sẵn, k = file thứ k trong thư mục fonts của thẻ nhớ.
// Tên file đang chọn ("" = Roboto) được lưu trong NVS, vì thứ tự file trên thẻ có thể đổi.
#define UI_FONT_MAX 9
static const int ui_font_choices[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
static char ui_fonts[UI_FONT_MAX][64];
static char ui_font_name[64], read_font_name[64];
static int ui_font_count;
static const int font_choices[] = {28, 30, 32, 34, 36, 38, 40, 44, 48, 52};
static const int line_choices[] = {11, 12, 13, 14, 15, 16};
static const int margin_choices[] = {16, 32, 48};
static const int orient_choices[] = {GFX_PORTRAIT, GFX_LANDSCAPE, GFX_LANDSCAPE_FLIP};  // chỉ áp dụng cho trang sách
static const int onoff_choices[] = {0, 1};
static const int bright_choices[] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
static const int warm_choices[] = {0, 25, 50, 75, 100};

// Kiểu dòng như màn Cài đặt của CrossPoint: mục có nhiều lựa chọn (mũi tên, mở pop-up), mục bật/tắt (nút gạt),
// mục chỉ để xem, mục làm một việc khi chạm (hỏi lại trước khi làm).
typedef enum { ROW_CHOICE, ROW_TOGGLE, ROW_INFO, ROW_ACTION } row_type_t;
enum { CAT_SYSTEM, CAT_READ, CAT_STATUS, CAT_DISPLAY, CAT_SLEEP, CAT_COUNT };  // các nhóm của màn Cài đặt
enum {
    SET_FONT, SET_READ_FONT, SET_LINE, SET_MARGIN, SET_JUSTIFY, SET_IMAGES, SET_ORIENT,
    SET_STATUS, SET_ST_PAGE, SET_ST_PCT, SET_ST_TITLE, SET_ST_BAR, SET_ST_BATT,
    SET_UI_SIZE, SET_UI_FONT, SET_CLEAN, SET_BRIGHT, SET_WARM, SET_BATT_PCT,
    SET_SLEEP_AFTER, SET_SLEEP_OFF, SET_SLEEP_WAKE, SET_SLEEP_IMG, SET_SLEEP_FIT, SET_SLEEP_ORDER,
    SET_LANG, SET_SWAP_VOL, SET_CLEAR_CACHE, SET_UPDATE, SET_INFO, SET_COUNT
};
static struct {
    int cat;
    const char *label, *key;
    row_type_t type;
    int *value;
    const int *choices;
    int count;
} settings[SET_COUNT] = {
    {CAT_READ, "Cỡ chữ", "font", ROW_CHOICE, &set_font, font_choices, 10},
    {CAT_READ, "Phông chữ đọc sách", NULL, ROW_CHOICE, &set_read_font, ui_font_choices, 1},  // lưu bằng tên file, khoá "read_font"
    {CAT_READ, "Giãn dòng", "line", ROW_CHOICE, &set_line, line_choices, 6},
    {CAT_READ, "Lề", "margin", ROW_CHOICE, &set_margin, margin_choices, 3},
    {CAT_READ, "Căn đều hai bên", "justify", ROW_TOGGLE, &set_justify, onoff_choices, 2},
    {CAT_READ, "Hiện ảnh trong sách", "images", ROW_TOGGLE, &set_images, onoff_choices, 2},
    {CAT_READ, "Hướng đọc sách", "orient", ROW_CHOICE, &set_orient, orient_choices, 3},
    {CAT_STATUS, "Hiện dòng trạng thái", "status", ROW_TOGGLE, &set_status, onoff_choices, 2},
    {CAT_STATUS, "Số trang", "st_page", ROW_TOGGLE, &set_st_page, onoff_choices, 2},
    {CAT_STATUS, "Phần trăm đã đọc", "st_pct", ROW_TOGGLE, &set_st_pct, onoff_choices, 2},
    {CAT_STATUS, "Tên ở giữa", "st_title", ROW_CHOICE, &set_st_title, three_choices, 3},
    {CAT_STATUS, "Thanh tiến trình", "st_bar", ROW_CHOICE, &set_st_bar, three_choices, 3},
    {CAT_STATUS, "Pin", "st_batt", ROW_TOGGLE, &set_st_batt, onoff_choices, 2},
    {CAT_DISPLAY, "Cỡ chữ giao diện", "ui_size", ROW_CHOICE, &set_ui_size, ui_size_choices, 3},
    {CAT_DISPLAY, "Phông chữ giao diện", NULL, ROW_CHOICE, &set_ui_font, ui_font_choices, 1},  // lưu bằng tên file, khoá "ui_font"
    {CAT_DISPLAY, "Làm sạch màn hình sau", "clean_every", ROW_CHOICE, &clean_every, clean_choices, 8},
    {CAT_DISPLAY, "Độ sáng đèn", "bright", ROW_CHOICE, &set_bright, bright_choices, 10},
    {CAT_DISPLAY, "Độ ấm đèn", "warm", ROW_CHOICE, &set_warm, warm_choices, 5},
    {CAT_DISPLAY, "Hiện phần trăm pin", "batt_pct", ROW_TOGGLE, &set_batt_pct, onoff_choices, 2},
    {CAT_SLEEP, "Tự ngủ sau", "sleep_after", ROW_CHOICE, &set_sleep_after, sleep_after_choices, 6},
    {CAT_SLEEP, "Tắt nguồn sau khi ngủ", "sleep_off", ROW_CHOICE, &set_sleep_off, sleep_off_choices, 5},
    {CAT_SLEEP, "Thức dậy bằng", "sleep_wake", ROW_CHOICE, &set_sleep_wake, onoff_choices, 2},
    {CAT_SLEEP, "Hình khi ngủ", "sleep_img", ROW_CHOICE, &set_sleep_img, sleep_img_choices, 3},
    {CAT_SLEEP, "Cách hiện ảnh", "sleep_fit", ROW_CHOICE, &set_sleep_fit, onoff_choices, 2},
    {CAT_SLEEP, "Thứ tự ảnh", "sleep_order", ROW_CHOICE, &set_sleep_order, onoff_choices, 2},
    {CAT_SYSTEM, "Ngôn ngữ (Language)", "lang", ROW_CHOICE, &set_lang, onoff_choices, 2},
    {CAT_SYSTEM, "Đảo Vol+ / Vol−", "swap_vol", ROW_TOGGLE, &set_swap_vol, onoff_choices, 2},
    {CAT_SYSTEM, "Xoá bộ đệm sách", NULL, ROW_ACTION, NULL, NULL, 0},
    {CAT_SYSTEM, "Cập nhật firmware từ thẻ nhớ", NULL, ROW_ACTION, NULL, NULL, 0},
    {CAT_SYSTEM, "Thông tin máy", NULL, ROW_INFO, NULL, NULL, 0},
};

// Chữ hiển thị cho giá trị v của mục i.
static void setting_text(int i, int v, char *out, size_t size) {
    switch (i) {
        case SET_FONT: snprintf(out, size, "%d px", v); break;
        case SET_LINE: snprintf(out, size, "%d,%d", v / 10, v % 10); break;
        case SET_MARGIN: snprintf(out, size, "%s", v <= 16 ? "Hẹp" : v <= 32 ? "Vừa" : "Rộng"); break;
        case SET_UI_SIZE: snprintf(out, size, "%s", v <= 100 ? "Nhỏ" : v <= 115 ? "Vừa" : "Lớn"); break;
        case SET_ST_TITLE: snprintf(out, size, "%s", v == 0 ? "Không hiện" : v == 1 ? "Tên sách" : "Tên chương"); break;
        case SET_ST_BAR: snprintf(out, size, "%s", v == 0 ? "Không hiện" : v == 1 ? "Cả cuốn" : "Chương đang đọc"); break;
        case SET_UI_FONT:
        case SET_READ_FONT:
            // Tên file bỏ phần đuôi.
            if (v == 0) {
                snprintf(out, size, "Roboto");
            } else {
                snprintf(out, size, "%.*s", (int)(strrchr(ui_fonts[v - 1], '.') - ui_fonts[v - 1]), ui_fonts[v - 1]);
            }
            break;
        case SET_SLEEP_AFTER: v ? snprintf(out, size, T("%d phút"), v) : snprintf(out, size, "Không bao giờ"); break;
        case SET_SLEEP_OFF:
            if (v == 0) {
                snprintf(out, size, "Ngay");
            } else if (v < 60) {
                snprintf(out, size, T("%d phút"), v);
            } else {
                snprintf(out, size, T("%d giờ"), v / 60);
            }
            break;
        case SET_SLEEP_IMG: snprintf(out, size, "%s", v == 0 ? "Ảnh trong thẻ nhớ" : v == 1 ? "Bìa sách đang đọc" : "Giữ trang đang đọc"); break;
        case SET_ORIENT: snprintf(out, size, "%s", v == GFX_PORTRAIT ? "Dọc" : v == GFX_LANDSCAPE ? "Ngang" : "Ngang đảo chiều"); break;
        case SET_SLEEP_FIT: snprintf(out, size, "%s", v ? "Hiện cả ảnh" : "Cắt kín màn hình"); break;
        case SET_SLEEP_ORDER: snprintf(out, size, "%s", v ? "Lần lượt" : "Ngẫu nhiên"); break;
        case SET_SLEEP_WAKE: snprintf(out, size, "%s", v ? "Phím bất kỳ" : "Phím nguồn"); break;
        case SET_LANG: snprintf(out, size, "%s", v == LANG_EN ? "English" : "Tiếng Việt"); break;
        case SET_CLEAN: v ? snprintf(out, size, T(v == 1 ? "1 trang" : "%d trang"), v) : snprintf(out, size, "Tắt"); break;
        default: snprintf(out, size, "%d%%", v); break;
    }
}

static void settings_load(void) {
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READONLY, &nvs) != ESP_OK) return;
    for (int i = 0; i < SET_COUNT; ++i) {
        int32_t v;
        if (settings[i].key == NULL || nvs_get_i32(nvs, settings[i].key, &v) != ESP_OK) continue;
        for (int k = 0; k < settings[i].count; ++k) {
            if (settings[i].choices[k] == v) *settings[i].value = (int)v;
        }
    }
    nvs_close(nvs);
}

static void setting_set(int i, int v) {
    *settings[i].value = v;
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READWRITE, &nvs) == ESP_OK) {
        if (i == SET_UI_FONT || i == SET_READ_FONT) {
            char *name = i == SET_UI_FONT ? ui_font_name : read_font_name;
            strcpy(name, v ? ui_fonts[v - 1] : "");
            nvs_set_str(nvs, i == SET_UI_FONT ? "ui_font" : "read_font", name);
        } else {
            nvs_set_i32(nvs, settings[i].key, v);
        }
        nvs_commit(nvs);
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "setting %s = %d", settings[i].key ? settings[i].key : i == SET_UI_FONT ? "ui_font" : "read_font", v);
}

// Những cài đặt làm đổi cách dàn trang, gộp thành một số; book_layout là số lúc mở cuốn đang đọc.
// Số nhận ra phông đọc sách: băm của tên file, 0 = Roboto.
static uint32_t read_font_id(void) {
    uint32_t hash = 0;
    for (const char *c = read_font_name; *c; ++c) hash = (hash ^ (uint8_t)*c) * 16777619u + 1;
    return hash;
}

static int layout_sig(void) {
    return (int)((unsigned)(set_orient * 100000000 + set_font * 1000000 + set_line * 10000 + set_margin * 10 + set_images) + read_font_id());
}
static int book_layout;

static void recent_add(const char *path);
static void book_meta(const char *path, char *title, char *author, int size);
static int text_wrap(int x, int y, int px, const char *s, int max_w, int max_lines);

// ---------- Sách đang đọc ----------

#define BOOKS_DIR SD_MOUNT_POINT "/books"
#define DATA_DIR SD_MOUNT_POINT "/.ro-m4p"
#define SAMPLE "(sample)"
#define BOOK_TEXT "text-v6.txt"  // bản chữ của một cuốn EPUB trong thư mục dữ liệu của nó

static char book_path[300];  // rỗng = không có sách, lật trang hiện trang chữ thử
static char book_dir[64];    // thư mục dữ liệu của sách trên thẻ (PLAN mục 7.5); rỗng với văn bản mẫu
extern const uint8_t sample_start[] asm("_binary_sample_vi_txt_start");
extern const uint8_t sample_end[] asm("_binary_sample_vi_txt_end");

static bool has_ext(const char *name, const char *ext) {
    const size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool is_book(const struct dirent *e) {
    return e->d_type != DT_DIR && e->d_name[0] != '.' && (has_ext(e->d_name, ".epub") || has_ext(e->d_name, ".txt"));
}

// Thư mục dữ liệu của một cuốn: mã sách = băm FNV-1a của đường dẫn và kích thước file.
static bool book_data_dir(const char *path, char *out, size_t out_size) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    uint32_t hash = 2166136261u;
    for (const char *c = path; *c; ++c) hash = (hash ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < 4; ++i) hash = (hash ^ (uint8_t)(st.st_size >> (8 * i))) * 16777619u;
    snprintf(out, out_size, DATA_DIR "/books/%08x", (unsigned)hash);
    return true;
}

#define FONTS_DIR SD_MOUNT_POINT "/fonts"

// Các thư mục máy cần trên thẻ nhớ; thẻ mới thì tạo ra lúc bật máy lần đầu.
static void card_prepare(void) {
    // waiting_screen: ảnh PNG/JPEG để làm màn hình ngủ.
    static const char *const dirs[] = {BOOKS_DIR, FONTS_DIR, SD_MOUNT_POINT "/waiting_screen", DATA_DIR, DATA_DIR "/books"};
    struct stat st;
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        if (stat(dirs[i], &st) == 0) continue;
        ESP_LOGI(TAG, "card: creating %s: %s", dirs[i], mkdir(dirs[i], 0775) == 0 ? "ok" : "FAILED");
    }
}

// Tìm các file TTF/OTF trong thư mục fonts. File đang chọn không còn thì về Roboto.
static void fonts_scan(void) {
    ui_font_count = 0;
    DIR *d = opendir(FONTS_DIR);
    for (struct dirent *e; d != NULL && ui_font_count < UI_FONT_MAX && (e = readdir(d)) != NULL;) {
        if (e->d_type == DT_DIR || e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(ui_fonts[0])) continue;
        if (!has_ext(e->d_name, ".ttf") && !has_ext(e->d_name, ".otf")) continue;
        strcpy(ui_fonts[ui_font_count++], e->d_name);
    }
    if (d != NULL) closedir(d);
    settings[SET_UI_FONT].count = settings[SET_READ_FONT].count = 1 + ui_font_count;
    set_ui_font = set_read_font = 0;
    for (int i = 0; i < ui_font_count; ++i) {
        if (strcmp(ui_fonts[i], ui_font_name) == 0) set_ui_font = i + 1;
        if (strcmp(ui_fonts[i], read_font_name) == 0) set_read_font = i + 1;
    }
    if (set_ui_font == 0) ui_font_name[0] = 0;
    if (set_read_font == 0) read_font_name[0] = 0;
    ESP_LOGI(TAG, "fonts on card: %d, interface %d, reading %d", ui_font_count, set_ui_font, set_read_font);
}

// Nạp phông chữ giao diện (hoặc phông đọc sách) đang chọn; file hỏng thì về Roboto.
static void font_apply(bool reading) {
    char path[sizeof(FONTS_DIR) + sizeof(ui_fonts[0]) + 1];
    int *chosen = reading ? &set_read_font : &set_ui_font;
    bool (*const load)(const char *) = reading ? font_read_load : font_ui_load;
    if (*chosen > 0) snprintf(path, sizeof(path), FONTS_DIR "/%s", ui_fonts[*chosen - 1]);
    if (!load(*chosen > 0 ? path : NULL)) {
        *chosen = 0;
        (reading ? read_font_name : ui_font_name)[0] = 0;
        load(NULL);
    }
}

// Mục lục của cuốn đang mở: vị trí byte trong file chữ và tên mục.
#define TOC_MAX 3000
static struct toc_entry {
    long offset;
    char *title;
} *toc;  // TOC_MAX mục, nằm ở PSRAM: RAM trong để dành cho Wi-Fi và USB
static int toc_count;

// Tên mục i của mục lục. Sách không có mục lục thì bộ chuyển EPUB tự ghi "Phần N" vào bộ đệm: dịch khi hiện.
static const char *toc_title(int i) {
    static char s[32];
    int n = 0;
    if (sscanf(toc[i].title, "Phần %d", &n) != 1) return toc[i].title;
    snprintf(s, sizeof(s), "Phần %d", n);
    if (strcmp(s, toc[i].title) != 0) return toc[i].title;
    snprintf(s, sizeof(s), T("Phần %d"), n);
    return s;
}

static void toc_load(void) {
    while (toc_count > 0) free(toc[--toc_count].title);
    if (toc == NULL) toc = heap_caps_calloc(TOC_MAX, sizeof(*toc), MALLOC_CAP_SPIRAM);
    if (toc == NULL) return;
    char path[96], line[320];
    snprintf(path, sizeof(path), "%s/toc", book_dir);
    FILE *f = book_dir[0] ? fopen(path, "r") : NULL;
    if (f == NULL) return;
    while (toc_count < TOC_MAX && fgets(line, sizeof(line), f) != NULL) {
        char *tab = strchr(line, '\t');
        if (tab == NULL) continue;
        tab[1 + strcspn(tab + 1, "\r\n")] = 0;
        toc[toc_count].offset = atol(line);
        if ((toc[toc_count].title = strdup(tab + 1)) != NULL) ++toc_count;
    }
    fclose(f);
}

// Mở file chữ của một cuốn trên thẻ. EPUB được chuyển thành văn bản một lần, lưu trong thư mục dữ liệu của sách.
static FILE *open_book_file(const char *path) {
    struct stat st;
    if (!book_data_dir(path, book_dir, sizeof(book_dir))) return NULL;
    mkdir(DATA_DIR, 0775);
    mkdir(DATA_DIR "/books", 0775);
    mkdir(book_dir, 0775);
    if (!has_ext(path, ".epub")) return fopen(path, "rb");

    char text_path[96], tmp_path[96], toc_path[96], meta_path[96], old_path[96];
    snprintf(text_path, sizeof(text_path), "%s/" BOOK_TEXT, book_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/text.tmp", book_dir);
    snprintf(toc_path, sizeof(toc_path), "%s/toc", book_dir);
    snprintf(meta_path, sizeof(meta_path), "%s/meta", book_dir);
    if (stat(text_path, &st) != 0) {
        const int64_t t0 = esp_timer_get_time();
        if (!epub_to_text(path, tmp_path, toc_path, meta_path) || rename(tmp_path, text_path) != 0) return NULL;
        // Bản chữ của các phiên bản trước.
        for (int v = 1; v <= 5; ++v) {
            snprintf(old_path, sizeof(old_path), "%s/text-v%d.txt", book_dir, v);
            remove(old_path);
        }
        ESP_LOGI(TAG, "book: converted to text in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    }
    return fopen(text_path, "rb");
}

// Vị trí đọc = vị trí byte đầu trang trong file chữ, để đổi cỡ chữ không làm lạc chỗ. Lưu theo từng cuốn trên thẻ.
static long position_load(void) {
    char path[96];
    long offset = 0;
    snprintf(path, sizeof(path), "%s/pos", book_dir);
    FILE *f = book_dir[0] ? fopen(path, "r") : NULL;
    if (f != NULL) {
        if (fscanf(f, "%ld", &offset) != 1) offset = 0;
        fclose(f);
    }
    return offset;
}

static void position_save(long offset) {
    char path[96];
    snprintf(path, sizeof(path), "%s/pos", book_dir);
    FILE *f = book_dir[0] ? fopen(path, "w") : NULL;
    if (f == NULL) return;
    fprintf(f, "%ld\n", offset);
    fclose(f);
}

// ---------- Pin: BQ27220 trên bus I2C chung ----------

static int battery_pct = -1;  // -1 = chưa đọc được
static bool battery_charging;

static int gauge_read(uint8_t reg) {
    uint8_t v[2];
    if (!shared_i2c_bus_lock(100)) return -1;
    const esp_err_t err = shared_i2c_bus_transmit_receive_locked(I2C_NUM_1, 0x55, &reg, 1, v, 2, 50);
    shared_i2c_bus_unlock();
    return err == ESP_OK ? v[0] | (v[1] << 8) : -1;
}

// Đọc phần trăm pin và chiều dòng điện (dương = đang sạc). Vòng lặp chính gọi vài giây một lần.
// true = phần trăm hoặc trạng thái sạc vừa đổi.
static bool battery_read(void) {
    const int soc = gauge_read(0x2C), ma = gauge_read(0x0C);
    if (soc < 0 || soc > 100 || ma < 0) {
        ESP_LOGW(TAG, "battery: gauge read failed");
        return false;
    }
    // Bắt đầu tính là sạc khi dòng vào trên 20 mA, thôi khi dòng về 0: số đo dao động quanh 0 không làm hình pin
    // (và cả màn hình chính) nhấp nháy.
    const bool charging = (int16_t)ma > (battery_charging ? 0 : 20);
    const bool changed = soc != battery_pct || charging != battery_charging;
    if (changed) ESP_LOGI(TAG, "battery: %d %%, %d mA", soc, (int16_t)ma);
    battery_pct = soc;
    battery_charging = charging;
    return changed;
}

// Hình cục pin nằm ngang cao h, mép phải (đầu núm) ở x_right, mép trên ở y: ruột tô đen theo phần trăm pin; đang sạc
// thì có tia sét ở giữa, trắng trên phần đã tô và đen trên phần còn trống. Vẽ từng điểm đen bằng gfx_pixel nên xoay
// theo trang sách; nền phải trắng sẵn. Trả về bề rộng kể cả núm.
static int battery_icon(int x_right, int y, int h) {
    static const float bolt[6][2] = {{0.72f, 0}, {0, 0.60f}, {0.40f, 0.60f}, {0.28f, 1}, {1, 0.40f}, {0.60f, 0.40f}};
    const int w = h * 27 / 14, t = 2, in = t + 1;  // thân, viền; ruột cách viền một điểm ảnh, núm rộng in
    const int x = x_right - w - in, filled = (w - 2 * in) * battery_pct / 100;
    const int bh = h - 2 * in, bw = (bh * 7 + 4) / 9, bx = (w - bw) / 2, by = in;  // khung của tia sét: cao hết ruột
    for (int j = 0; j < h; ++j) {
        for (int i = 0; i < w + in; ++i) {
            bool black = i >= w ? j >= h / 4 && j < h - h / 4 : i < t || i >= w - t || j < t || j >= h - t;  // núm, viền
            if (i >= in && i < w - in && j >= in && j < h - in) {
                black = i < in + filled;
                bool inside = false;
                const float u = ((float)(i - bx) + 0.5f) / (float)bw, v = ((float)(j - by) + 0.5f) / (float)bh;
                for (int a = 0, b = 5; battery_charging && a < 6; b = a++) {
                    if ((bolt[a][1] > v) != (bolt[b][1] > v) &&
                        u < (bolt[b][0] - bolt[a][0]) * (v - bolt[a][1]) / (bolt[b][1] - bolt[a][1]) + bolt[a][0]) {
                        inside = !inside;
                    }
                }
                if (inside) black = !black;
            }
            if (black) gfx_pixel(hl->front_fb, x + i, y + j, 0);
        }
    }
    return w + in;
}

// Pin, mép phải ở x_right: hình cục pin, bên trái nó là phần trăm (cỡ chữ px, mép trên của dòng chữ ở y) nếu Cài đặt
// bật. Trả về bề rộng đã vẽ; 0 nếu chưa đọc được pin.
static int battery_draw(int x_right, int y, int px) {
    char s[16];
    if (battery_pct < 0) return 0;
    // Hình cao bằng các chữ số (0,71 cỡ chữ với Roboto) và đứng trên chân chữ, nên mép trên và mép dưới của nó
    // ngang với chữ số.
    const int h = (S(px) * 71 + 50) / 100;
    int w = battery_icon(x_right, y + font_ascent(S(px), FONT_UI) - h, h);
    if (set_batt_pct) {
        snprintf(s, sizeof(s), "%d%%", battery_pct);
        const int tw = gfx_width(px, s);
        gfx_text(hl->front_fb, x_right - w - S(8) - tw, y, px, s, tw + 8);
        w += S(8) + tw;
    }
    return w;
}

// Pin ở góc phải của dòng tiêu đề (chữ cỡ 30, mép trên ở S(22)): chân chữ của số phần trăm ngang chân chữ của tiêu đề.
// Xoá hình cũ trước, nên gọi lại được khi pin đổi. Trả về mép phải của phần còn lại cho chữ tiêu đề.
static int title_battery(void) {
    static int w;  // bề rộng lần vẽ trước
    fill(W - 32 - w, S(20), w, S(40), WHITE);
    w = battery_draw(W - 32, S(22) + font_ascent(S(30), FONT_UI) - font_ascent(S(24), FONT_UI), 24);
    return W - 32 - (w ? w + S(16) : 0);
}

// Đọc pin mỗi 5 giây. title = màn hình đang hiện có dòng tiêu đề: mức pin đổi, hoặc vừa cắm hay rút sạc, thì vẽ lại
// hình pin ở đó.
static void battery_poll(bool title) {
    static int64_t at;
    if (esp_timer_get_time() < at) return;
    at = esp_timer_get_time() + 5 * 1000000;
    if (battery_read() && title) {
        title_battery();
        refresh("battery", page_waveform(), MODE_GC16, true);
    }
}

// ---------- Dấu trang của cuốn đang mở: các vị trí byte, lưu trong thư mục dữ liệu của sách ----------

#define MARKS_MAX 64
static long marks[MARKS_MAX];
static int mark_count;

static void marks_load(void) {
    char path[96];
    mark_count = 0;
    snprintf(path, sizeof(path), "%s/bookmarks", book_dir);
    FILE *f = book_dir[0] ? fopen(path, "r") : NULL;
    if (f == NULL) return;
    while (mark_count < MARKS_MAX && fscanf(f, "%ld", &marks[mark_count]) == 1) ++mark_count;
    fclose(f);
}

// Dấu trang nằm trong trang này (đếm từ 1), hoặc -1.
static int mark_on_page(int page) {
    const long from = reader_page_offset(page - 1), to = reader_has_page(page) ? reader_page_offset(page) : LONG_MAX;
    for (int i = 0; i < mark_count; ++i) {
        if (marks[i] >= from && marks[i] < to) return i;
    }
    return -1;
}

// Đặt hoặc bỏ dấu ở trang này; danh sách giữ theo thứ tự trong sách.
static void mark_toggle(int page) {
    char path[96];
    int i = mark_on_page(page);
    if (i >= 0) {
        for (--mark_count; i < mark_count; ++i) marks[i] = marks[i + 1];
    } else if (mark_count < MARKS_MAX) {
        const long at = reader_page_offset(page - 1);
        for (i = mark_count++; i > 0 && marks[i - 1] > at; --i) marks[i] = marks[i - 1];
        marks[i] = at;
    }
    snprintf(path, sizeof(path), "%s/bookmarks", book_dir);
    FILE *f = book_dir[0] ? fopen(path, "w") : NULL;
    if (f == NULL) return;
    for (i = 0; i < mark_count; ++i) fprintf(f, "%ld\n", marks[i]);
    fclose(f);
    ESP_LOGI(TAG, "bookmarks: %d", mark_count);
}

// ---------- Bộ đệm của sách: những file máy tự tạo lại được. Vị trí đọc và dấu trang không bị xoá. ----------

static void cache_clear_dir(const char *dir) {
    static const char *const names[] = {BOOK_TEXT, "text.tmp", "toc", "meta", "pages.idx", "cover-big.g8", "cover-small.g8"};
    char path[400];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        remove(path);
    }
}

static int cache_clear_all(void) {
    char dir[400];
    int n = 0;
    DIR *d = opendir(DATA_DIR "/books");
    for (struct dirent *e; d != NULL && (e = readdir(d)) != NULL;) {
        if (e->d_type != DT_DIR || e->d_name[0] == '.') continue;
        snprintf(dir, sizeof(dir), DATA_DIR "/books/%s", e->d_name);
        cache_clear_dir(dir);
        ++n;
    }
    if (d != NULL) closedir(d);
    ESP_LOGI(TAG, "cache: cleared for %d books", n);
    return n;
}

static char book_title[200];  // tên cuốn đang mở, cho dòng trạng thái

// Mở một cuốn (đường dẫn trên thẻ, hoặc SAMPLE) và trả về trang đang đọc dở (đếm từ 1). 0 nếu không mở được.
static int open_book(const char *path) {
    book_dir[0] = 0;
    reader_set_layout(set_font, set_line, set_margin, set_justify, set_images, set_orient != GFX_PORTRAIT, read_font_id());
    book_layout = layout_sig();
    FILE *f = strcmp(path, SAMPLE) == 0 ? fmemopen((void *)sample_start, (size_t)(sample_end - sample_start), "rb")
                                        : open_book_file(path);
    char index_path[96];
    snprintf(index_path, sizeof(index_path), "%s/pages.idx", book_dir);
    if (!reader_open(f, path, book_dir[0] ? index_path : NULL)) {
        book_path[0] = 0;
        return 0;
    }
    snprintf(book_path, sizeof(book_path), "%s", path);
    // Ảnh của sách được đọc từ file EPUB lúc vẽ trang.
    if (has_ext(path, ".epub")) {
        zip_open(path);
    } else {
        zip_close();
    }
    if (book_dir[0]) recent_add(book_path);
    toc_load();
    marks_load();
    char author[8];
    book_meta(path, book_title, author, sizeof(author));
    if (book_title[0] == 0) {
        const char *name = strrchr(path, '/');
        name = name ? name + 1 : path;
        const char *dot = strrchr(name, '.');
        snprintf(book_title, sizeof(book_title), "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
    }
    const int page = reader_page_of_offset(position_load()) + 1;
    ESP_LOGI(TAG, "book: %s, page %d, %d pages known%s, %d contents entries", book_path, page, reader_page_count(),
             reader_complete() ? " (all)" : "", toc_count);
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_str(nvs, "book", book_path);  // cuốn mở lại lúc bật máy; NVS không ghi khi giá trị không đổi
        nvs_commit(nvs);
        nvs_close(nvs);
    }
    return page;
}

// Hình chữ nhật đen theo toạ độ của trang sách (xoay theo hướng đọc).
static void page_rect(int x, int y, int w, int h) {
    for (int j = 0; j < h; ++j) {
        for (int i = 0; i < w; ++i) gfx_pixel(hl->front_fb, x + i, y + j, 0);
    }
}

// Dòng trạng thái ở đáy trang sách, rộng pw và cao ph: số trang và phần trăm bên trái, tên sách hoặc chương ở giữa,
// pin bên phải, thanh tiến trình sát đáy. Từng phần bật tắt trong Cài đặt.
static void status_line(int page, int pw, int ph) {
    char left[48] = "";
    const long off = reader_page_offset(page - 1), size = reader_text_size() > 0 ? reader_text_size() : 1;
    // Chưa dàn xong cả cuốn: chưa biết tổng số trang, phần trăm tính theo vị trí trong file chữ.
    const int percent = reader_complete() ? page * 100 / reader_page_count() : (int)((int64_t)off * 100 / size);
    int n = 0;
    if (set_st_page && reader_complete()) n = snprintf(left, sizeof(left), "%d / %d", page, reader_page_count());
    if (set_st_page && !reader_complete()) n = snprintf(left, sizeof(left), "%d", page);
    if (set_st_pct) snprintf(left + n, sizeof(left) - (size_t)n, "%s%d%%", n ? "  ·  " : "", percent);
    const int y = ph - 44, lw = gfx_width(22, left), rw = set_st_batt ? battery_draw(pw - 32, y, 22) : 0;
    gfx_text(hl->front_fb, 32, y, 22, left, pw - 64);
    int chapter = -1;
    while (chapter + 1 < toc_count && toc[chapter + 1].offset <= off) ++chapter;
    const char *name = set_st_title == 1 ? book_title : set_st_title == 2 && chapter >= 0 ? toc_title(chapter) : "";
    const int room = pw - 64 - lw - rw - 64;
    if (name[0] && room > 100) {
        int w = gfx_width(22, name);
        if (w > room) w = room;
        gfx_text(hl->front_fb, 32 + lw + 32 + (room - w) / 2, y, 22, name, room);
    }
    if (set_st_bar) {
        long from = 0, to = size;
        if (set_st_bar == 2 && chapter >= 0) {
            from = toc[chapter].offset;
            if (chapter + 1 < toc_count) to = toc[chapter + 1].offset;
        }
        const int done = (int)((int64_t)(off - from) * (pw - 64) / (to > from ? to - from : 1));
        page_rect(32, ph - 8, pw - 64, 1);
        // Thanh cao 5 điểm ảnh, bốn góc bo: dòng trên cùng và dưới cùng ngắn hơn một điểm ảnh ở mỗi đầu.
        page_rect(33, ph - 10, done - 2, 5);
        page_rect(32, ph - 9, done, 3);
    }
}

static int shown_page;  // trang sách vẽ gần nhất, cho menu khi đọc

// Lật trang như CrossPoint: sóng lật trang không chớp, cứ clean_every trang thì một lần GC16 đầy đủ.
// Trang đếm từ 1.
static void show_page(int page, bool force_clean) {
    const bool clean = force_clean || (clean_every > 0 && pages_until_clean <= 1);
    char title[40];
    epd_hl_set_all_white(hl);
    if (book_path[0]) {
        // Trang sách vẽ theo hướng đọc đã chọn; mọi màn hình khác luôn dọc.
        const int pw = set_orient != GFX_PORTRAIT ? H : W, ph = set_orient != GFX_PORTRAIT ? W : H;
        gfx_rotate(set_orient);
        reader_draw(page - 1, hl->front_fb);
        if (set_status) status_line(page, pw, ph);
        // Trang có dấu: một dải đen ở góc trên bên phải.
        if (mark_on_page(page) >= 0) page_rect(pw - 60, 0, 18, 30);
        shown_page = page;
        gfx_rotate(GFX_PORTRAIT);
        position_save(reader_page_offset(page - 1));
    } else {
        if (clean_every > 0) {
            snprintf(title, sizeof(title), "PAGE %d  CLEAN EVERY %d", page, clean_every);
        } else {
            snprintf(title, sizeof(title), "PAGE %d  CLEAN OFF", page);
        }
        draw_text_page(page % 6, title);
    }
    if (clean) {
        refresh("page clean GC16-48", &MY_WAVEFORM, MODE_GC16, true);
        pages_until_clean = clean_every;
    } else {
        refresh("page turn GC16-36", page_waveform(), MODE_GC16, true);
        if (pages_until_clean > 1) --pages_until_clean;
    }
    ESP_LOGI(TAG, "page %d shown, %s, clean in %d", page, clean ? "clean" : "turn", pages_until_clean);
}

// ---------- Thư viện và mục lục ----------

typedef enum { SCR_READ, SCR_HOME, SCR_LIBRARY, SCR_FILES, SCR_TOC, SCR_MENU, SCR_SETTINGS, SCR_POPUP } screen_t;
static screen_t screen = SCR_READ;
static screen_t settings_from;  // màn hình đã mở Cài đặt, để quay lại
static bool light_on;

// Chiều cao các dòng theo cỡ giao diện; số dòng mỗi trang là số dòng vừa giữa tiêu đề và dòng chú thích ở đáy.
#define LIST_TOP S(84)
// Mọi màn hình con có nút quay lại "‹" ở góc trên bên trái; chạm vùng đó (BACK_ZONE) là lùi một cấp.
#define TITLE_X (32 + S(36))
#define BACK_ZONE(x, y) ((y) < LIST_TOP && (x) < W / 3)
#define LIST_BOTTOM (H - S(56))
#define ROWS_FIT(row_h) ((LIST_BOTTOM - LIST_TOP) / (row_h))
#define LIB_ROW_H S(104)
#define LIB_ROWS ROWS_FIT(LIB_ROW_H)
#define LIB_STAR_W 80  // vùng ngôi sao ở mép phải mỗi dòng của Thư viện
#define TOC_ROW_H S(65)
#define TOC_ROWS ROWS_FIT(TOC_ROW_H)
#define LIB_MAX 1000
#define MENU_ROW_H S(84)  // dòng của menu khi đọc

static char *lib_name[LIB_MAX];  // tên file trong /sd/books, xếp theo tên
static int lib_count, lib_page, toc_page;

static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void library_scan(void) {
    while (lib_count > 0) free(lib_name[--lib_count]);
    DIR *d = opendir(BOOKS_DIR);
    if (d == NULL) return;
    for (struct dirent *e; lib_count < LIB_MAX && (e = readdir(d)) != NULL;) {
        if (is_book(e) && (lib_name[lib_count] = strdup(e->d_name)) != NULL) ++lib_count;
    }
    closedir(d);
    qsort(lib_name, (size_t)lib_count, sizeof(lib_name[0]), by_name);
}

// Phần trăm đã đọc của một cuốn, hoặc -1 nếu chưa mở lần nào.
static int book_percent(const char *path) {
    char dir[64], file[96];
    struct stat st;
    long offset = 0;
    if (!book_data_dir(path, dir, sizeof(dir))) return -1;
    snprintf(file, sizeof(file), "%s/pos", dir);
    FILE *f = fopen(file, "r");
    if (f == NULL) return -1;
    const bool ok = fscanf(f, "%ld", &offset) == 1;
    fclose(f);
    if (has_ext(path, ".epub")) {
        snprintf(file, sizeof(file), "%s/" BOOK_TEXT, dir);
        path = file;
    }
    if (!ok || stat(path, &st) != 0 || st.st_size <= 0) return -1;
    return (int)((int64_t)offset * 100 / st.st_size);
}

// Tên sách và tác giả mà bộ chuyển EPUB đã ghi lại; chuỗi rỗng nếu chưa có.
static void book_meta(const char *path, char *title, char *author, int size) {
    char dir[64], file[96];
    title[0] = author[0] = 0;
    if (!book_data_dir(path, dir, sizeof(dir))) return;
    snprintf(file, sizeof(file), "%s/meta", dir);
    FILE *f = fopen(file, "r");
    if (f == NULL) return;
    if (fgets(title, size, f) != NULL) title[strcspn(title, "\r\n")] = 0;
    if (fgets(author, size, f) != NULL) author[strcspn(author, "\r\n")] = 0;
    fclose(f);
}

// Trả về mép phải của phần dành cho chữ ở dòng tiêu đề (bên phải nó là pin).
static int list_frame(const char *title, int page, int count, int rows) {
    char s[32];
    const int pages = count > 0 ? (count + rows - 1) / rows : 1;
    epd_hl_set_all_white(hl);
    const int right = title_battery();
    gfx_text(hl->front_fb, 32, S(16), 36, "‹", 30);
    gfx_text(hl->front_fb, TITLE_X, S(22), 30, title, right - TITLE_X);
    fill(32, S(70), W - 64, 2, BLACK);
    snprintf(s, sizeof(s), T("Trang %d / %d"), page + 1, pages);
    gfx_text(hl->front_fb, 32, H - S(44), 22, s, W - 64);
    return right;
}

// ---------- Sách ưa thích: danh sách đường dẫn, lưu trên thẻ; gắn sao trong Thư viện hoặc trong menu khi đọc ----------

#define FAV_MAX 24
static char (*fav)[300];  // FAV_MAX đường dẫn, nằm ở PSRAM
static int fav_count, fav_page;

static void fav_load(void) {
    struct stat st;
    fav_count = 0;
    if (fav == NULL) fav = heap_caps_calloc(FAV_MAX, sizeof(*fav), MALLOC_CAP_SPIRAM);
    FILE *f = fav != NULL ? fopen(DATA_DIR "/favorites.txt", "r") : NULL;
    if (f == NULL) return;
    while (fav_count < FAV_MAX && fgets(fav[fav_count], sizeof(fav[0]), f) != NULL) {
        fav[fav_count][strcspn(fav[fav_count], "\r\n")] = 0;
        if (fav[fav_count][0] && stat(fav[fav_count], &st) == 0) ++fav_count;
    }
    fclose(f);
}

static int fav_find(const char *path) {
    for (int i = 0; i < fav_count; ++i) {
        if (strcmp(fav[i], path) == 0) return i;
    }
    return -1;
}

// Gắn hoặc gỡ sao của một cuốn; cuốn mới gắn nằm đầu danh sách.
static void fav_toggle(const char *path) {
    fav_load();
    int i = fav_find(path);
    if (fav == NULL || strlen(path) >= sizeof(fav[0])) return;
    if (i >= 0) {
        for (--fav_count; i < fav_count; ++i) strcpy(fav[i], fav[i + 1]);
    } else {
        if (fav_count == FAV_MAX) --fav_count;
        for (i = fav_count++; i > 0; --i) strcpy(fav[i], fav[i - 1]);
        strcpy(fav[0], path);
    }
    FILE *f = fopen(DATA_DIR "/favorites.txt", "w");
    if (f == NULL) return;
    for (i = 0; i < fav_count; ++i) fprintf(f, "%s\n", fav[i]);
    fclose(f);
    ESP_LOGI(TAG, "favorites: %d", fav_count);
}

// Ngôi sao năm cánh tâm (cx, cy), bán kính r: tô đen (đã gắn sao) hoặc chỉ viền.
static void star(int cx, int cy, int r, bool filled) {
    // Cánh mềm: ngôi sao nhỏ hơn được nới đều ra `soft` điểm ảnh nên đầu cánh bo tròn.
    const float soft = (float)r * 0.24f, stroke = 2.5f, size = (float)r - soft;
    float vx[10], vy[10];
    for (int i = 0; i < 10; ++i) {
        const float a = (float)(i * 36 - 90) * 3.14159265f / 180, rad = i & 1 ? size * 0.5f : size;
        vx[i] = (float)cx + rad * cosf(a);
        vy[i] = (float)cy + rad * sinf(a);
    }
    for (int y = cy - r; y <= cy + r; ++y) {
        for (int x = cx - r; x <= cx + r; ++x) {
            bool inside = false;
            float best = 1e9f;   // bình phương khoảng cách tới cạnh gần nhất
            for (int i = 0, j = 9; i < 10; j = i++) {
                if ((vy[i] > (float)y) != (vy[j] > (float)y) &&
                    (float)x < (vx[j] - vx[i]) * ((float)y - vy[i]) / (vy[j] - vy[i]) + vx[i]) {
                    inside = !inside;
                }
                const float ex = vx[j] - vx[i], ey = vy[j] - vy[i], px = (float)x - vx[i], py = (float)y - vy[i];
                float t = (px * ex + py * ey) / (ex * ex + ey * ey);
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                const float dx = px - t * ex, dy = py - t * ey;
                if (dx * dx + dy * dy < best) best = dx * dx + dy * dy;
            }
            const float in = soft - stroke;
            if (!inside && best > soft * soft) continue;
            fill(x, y, 1, 1, filled || (!inside && best > in * in) ? BLACK : WHITE);
        }
    }
}

static void show_library(void) {
    fav_load();
    screen = SCR_LIBRARY;
    list_frame("Thư viện", lib_page, lib_count, LIB_ROWS);
    if (lib_count == 0) text_wrap(32, LIST_TOP + 20, 26, "Chưa có sách trong thư mục books của thẻ nhớ.", W - 64, 3);
    for (int row = 0; row < LIB_ROWS && lib_page * LIB_ROWS + row < lib_count; ++row) {
        const char *name = lib_name[lib_page * LIB_ROWS + row];
        const int y = LIST_TOP + row * LIB_ROW_H;
        char path[300], title[300], author[200], state[48], sub[260];
        snprintf(path, sizeof(path), BOOKS_DIR "/%s", name);
        book_meta(path, title, author, sizeof(author));
        if (title[0] == 0) snprintf(title, sizeof(title), "%.*s", (int)(strrchr(name, '.') - name), name);
        gfx_text(hl->front_fb, 32, y + S(12), 30, title, W - 64 - LIB_STAR_W);
        // Ngôi sao bên phải: chạm để gắn hoặc gỡ khỏi mục Ưa thích.
        star(W - 32 - LIB_STAR_W / 2, y + LIB_ROW_H / 2, 22, fav_find(path) >= 0);
        const int percent = book_percent(path);
        if (strcmp(path, book_path) == 0) {
            snprintf(state, sizeof(state), T("Đang đọc  ·  %d%%"), percent < 0 ? 0 : percent);
        } else if (percent >= 0) {
            snprintf(state, sizeof(state), T("Đã đọc %d%%"), percent);
        } else {
            snprintf(state, sizeof(state), "Chưa đọc");
        }
        snprintf(sub, sizeof(sub), "%s%s%s", state, author[0] ? "  ·  " : "", author);
        gfx_text(hl->front_fb, 32, y + S(58), 22, sub, W - 64 - LIB_STAR_W);
        fill(32, y + LIB_ROW_H - 1, W - 64, 1, BLACK);
    }
    refresh("library", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "library: page %d, %d books", lib_page + 1, lib_count);
}

// Mục lục của cuốn đang mở; mục chứa trang đang đọc có vạch đen bên trái.
static void show_toc(int current_page) {
    screen = SCR_TOC;
    const long here = reader_page_offset(current_page - 1);
    int current = 0;
    while (current + 1 < toc_count && toc[current + 1].offset <= here) ++current;
    if (toc_page < 0) toc_page = current / TOC_ROWS;
    list_frame("Mục lục", toc_page, toc_count, TOC_ROWS);
    for (int row = 0; row < TOC_ROWS && toc_page * TOC_ROWS + row < toc_count; ++row) {
        const int i = toc_page * TOC_ROWS + row, y = LIST_TOP + row * TOC_ROW_H;
        if (i == current) fill(16, y + S(12), 6, S(40), BLACK);
        gfx_text(hl->front_fb, 32, y + S(14), 28, toc_title(i), W - 64);
    }
    refresh("contents", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "contents: page %d, %d entries, current %d", toc_page + 1, toc_count, current);
}

static int base_vcom_mv;  // định nghĩa ở phần VCOM bên dưới; pop-up Thông tin máy cần đọc

// ---------- Vẽ các phần dùng chung ----------

static void frame(int x, int y, int w, int h, int t) {
    fill(x, y, w, t, BLACK);
    fill(x, y + h - t, w, t, BLACK);
    fill(x, y, t, h, BLACK);
    fill(x + w - t, y, t, h, BLACK);
}

#define KEEP (-1)

// Khung bo góc của các ô, nút và pop-up: viền đen dày t, bốn góc bo tròn bán kính r, đường cong khử răng cưa bằng đúng
// các mức xám mà chữ dùng. inner = màu tô phần trong khung, outer = màu tô phần góc nằm ngoài đường cong (WHITE hoặc
// BLACK); KEEP = để nguyên những gì đã vẽ ở đó.
static void round_box(int x, int y, int w, int h, int r, int t, int inner, int outer) {
    if (inner != KEEP) {
        fill(x + r, y + t, w - 2 * r, h - 2 * t, (uint8_t)inner);
        fill(x + t, y + r, r - t, h - 2 * r, (uint8_t)inner);
        fill(x + w - r, y + r, r - t, h - 2 * r, (uint8_t)inner);
    }
    fill(x + r, y, w - 2 * r, t, BLACK);
    fill(x + r, y + h - t, w - 2 * r, t, BLACK);
    fill(x, y + r, t, h - 2 * r, BLACK);
    fill(x + w - t, y + r, t, h - 2 * r, BLACK);
    for (int j = 0; j < r; ++j) {
        for (int i = 0; i < r; ++i) {
            // Điểm ảnh (i, j) của góc trên trái, ba góc kia đối xứng. d = khoảng cách từ tâm điểm ảnh tới tâm cung;
            // a = phần điểm ảnh nằm trong mép ngoài của viền, b = phần nằm ngoài mép trong.
            const float dx = (float)(r - i) - 0.5f, dy = (float)(r - j) - 0.5f, d = sqrtf(dx * dx + dy * dy);
            const float a = d < (float)r - 0.5f ? 1 : d > (float)r + 0.5f ? 0 : (float)r + 0.5f - d;
            const float b = d > (float)(r - t) + 0.5f ? 1 : d < (float)(r - t) - 0.5f ? 0 : d - (float)(r - t) + 0.5f;
            const int base = a < 1 ? outer : inner;  // nền ở phía điểm ảnh này
            const float c = a * b;                   // phần điểm ảnh bị viền đen phủ
            const int gray = base == BLACK || c >= 0.75f ? 0 : c >= 0.5f ? 3 : c >= 0.25f ? 5 : 15;
            for (int k = 0; k < 4; ++k) {
                const int px = k & 1 ? x + w - 1 - i : x + i, py = k & 2 ? y + h - 1 - j : y + j;
                if (base != KEEP) {
                    fill(px, py, 1, 1, (uint8_t)(gray << 4));
                } else if (gray != 15) {
                    gfx_pixel(hl->front_fb, px, py, (uint8_t)gray);
                }
            }
        }
    }
}

// Mép trên của một dòng chữ cỡ px để chữ hoa và chữ số (cao 0,71 cỡ chữ với Roboto) nằm giữa ô cao h có mép trên ở y.
static int text_mid(int y, int h, int px) { return y + h / 2 + S(px) * 71 / 200 - font_ascent(S(px), FONT_UI); }

static void plain_frame(const char *title, const char *hint) {
    epd_hl_set_all_white(hl);
    gfx_text(hl->front_fb, 32, S(16), 36, "‹", 30);
    gfx_text(hl->front_fb, TITLE_X, S(22), 30, title, title_battery() - TITLE_X);
    fill(32, S(70), W - 64, 2, BLACK);
    (void)hint;  // dòng hướng dẫn ở đáy màn hình đã tắt theo yêu cầu của chủ máy (2026-12-18)
}

static void text_center(int cx, int y, int px, const char *s, int max_w) {
    int w = gfx_width(px, s);
    if (w > max_w) w = max_w;
    gfx_text(hl->front_fb, cx - w / 2, y, px, s, max_w);
}

// Vẽ chữ xuống dòng theo từ, tối đa max_lines dòng (dòng cuối bị cắt có dấu ba chấm). Trả về y dưới dòng cuối.
static int text_wrap(int x, int y, int px, const char *s, int max_w, int max_lines) {
    char line[300] = "", trial[620];
    s = T(s);
    for (int lines = 1; *s;) {
        const char *end = s;
        while (*end && *end != ' ') ++end;
        snprintf(trial, sizeof(trial), "%s%s%.*s", line, line[0] ? " " : "", (int)(end - s), s);
        if (line[0] && gfx_width(px, trial) > max_w) {
            if (lines == max_lines) {
                snprintf(trial, sizeof(trial), "%s %s", line, s);
                strlcpy(line, trial, sizeof(line));
                break;
            }
            gfx_text(hl->front_fb, x, y, px, line, max_w);
            y += S(px) * 13 / 10;
            ++lines;
            line[0] = 0;
            continue;
        }
        strlcpy(line, trial, sizeof(line));
        s = end;
        while (*s == ' ') ++s;
    }
    if (line[0]) {
        gfx_text(hl->front_fb, x, y, px, line, max_w);
        y += S(px) * 13 / 10;
    }
    return y;
}

static void progress_bar(int x, int y, int w, int h, int percent) {
    if (percent > 0) fill(x, y, w * (percent > 100 ? 100 : percent) / 100, h, BLACK);
    round_box(x, y, w, h, 5, 2, KEEP, WHITE);  // cắt luôn góc của phần đã tô
}

// Biểu tượng của bốn nút ở màn hình chính (0 thư viện, 1 quản lý file, 2 chuyển file, 3 cài đặt); ảnh trong icons.h.
static void icon(int kind, int x, int y) {
    for (int py = 0; py < ICON_SIZE; ++py) {
        for (int px = 0; px < ICON_SIZE; ++px) {
            const uint8_t gray = icon_data[kind][py * ICON_SIZE + px];
            if (gray != 15) gfx_pixel(hl->front_fb, x + px, y + py, gray);
        }
    }
}

// Nút gạt 76x36: bật = nền đen, núm trắng bên phải; tắt = nền trắng, núm đen bên trái.
static void toggle_draw(int x, int y, bool on) {
    fill(x, y, 76, 36, BLACK);
    if (on) {
        fill(x + 42, y + 4, 30, 28, WHITE);
    } else {
        fill(x + 3, y + 3, 70, 30, WHITE);
        fill(x + 7, y + 7, 24, 22, BLACK);
    }
}

// ---------- Sách đọc gần đây và ảnh bìa thu nhỏ ----------

#define RECENT_MAX 5
static char recent[RECENT_MAX][300];  // đường dẫn, cuốn mới đọc nhất ở đầu
static int recent_count;

static void recent_load(void) {
    struct stat st;
    recent_count = 0;
    FILE *f = fopen(DATA_DIR "/recent.txt", "r");
    if (f == NULL) return;
    while (recent_count < RECENT_MAX && fgets(recent[recent_count], sizeof(recent[0]), f) != NULL) {
        recent[recent_count][strcspn(recent[recent_count], "\r\n")] = 0;
        if (recent[recent_count][0] && stat(recent[recent_count], &st) == 0) ++recent_count;
    }
    fclose(f);
}

// Đưa một cuốn lên đầu danh sách và lưu lại.
static void recent_add(const char *path) {
    static char list[RECENT_MAX][300];
    int n = 0;
    recent_load();
    snprintf(list[n++], sizeof(list[0]), "%s", path);
    for (int i = 0; i < recent_count && n < RECENT_MAX; ++i) {
        if (strcmp(recent[i], list[0]) != 0) strlcpy(list[n++], recent[i], sizeof(list[0]));
    }
    memcpy(recent, list, sizeof(recent));
    recent_count = n;
    FILE *f = fopen(DATA_DIR "/recent.txt", "w");
    if (f == NULL) return;
    for (int i = 0; i < n; ++i) fprintf(f, "%s\n", recent[i]);
    fclose(f);
}

#define COVER_BIG_W 250
#define COVER_BIG_H 366
#define COVER_SMALL_W 140
#define COVER_SMALL_H 200

static void cover_save(const char *dir, const char *name, const uint8_t *px, int w, int h) {
    char file[96];
    const uint16_t size[2] = {(uint16_t)(px ? w : 0), (uint16_t)(px ? h : 0)};
    snprintf(file, sizeof(file), "%s/cover-%s.g8", dir, name);
    FILE *f = fopen(file, "wb");
    if (f == NULL) return;
    fwrite(size, sizeof(size), 1, f);
    if (px != NULL) fwrite(px, 1, (size_t)w * h, f);
    fclose(f);
}

// Tạo ảnh bìa thu nhỏ của một cuốn, hai cỡ (đúng COVER_BIG và COVER_SMALL, ảnh được cắt đều hai phía cho vừa), lưu trong thư mục dữ liệu của nó. Bìa = ảnh đầu tiên trong 64 KB đầu
// của bản chữ. Sách không có ảnh thì lưu file kích thước 0, để khỏi tìm lại mỗi lần.
// Đường dẫn (trong ZIP) của ảnh đầu tiên trong 64 KB đầu bản chữ của một cuốn EPUB: coi là ảnh bìa.
// false nếu sách chưa được chuyển sang bản chữ; image rỗng nếu không có ảnh.
static bool first_image(const char *dir, char *image, size_t size) {
    char file[96], line[400];
    image[0] = 0;
    snprintf(file, sizeof(file), "%s/" BOOK_TEXT, dir);
    FILE *f = fopen(file, "rb");
    if (f == NULL) return false;
    int c, iw, ih, at = 0;
    for (long n = 0; n < 65536 && (c = fgetc(f)) != EOF; ++n) {
        if (c != TEXT_IMAGE) continue;
        if (fgets(line, sizeof(line), f) != NULL && sscanf(line, "%d %d %n", &iw, &ih, &at) >= 2) {
            line[strcspn(line, "\r\n")] = 0;
            strlcpy(image, line + at, size);
        }
        break;
    }
    fclose(f);
    return true;
}

static void cover_make(const char *path, const char *dir) {
    char image[400] = "";
    if (has_ext(path, ".epub") && !first_image(dir, image, sizeof(image))) return;  // sách chưa được chuyển sang bản chữ này
    uint8_t *big = NULL, *small = NULL;
    if (image[0] && zip_open(path)) {
        int w = 0, h = 0;
        uint8_t *whole = image_thumbnail(image, 2 * COVER_BIG_W, 2 * COVER_BIG_H, &w, &h);
        if (whole != NULL) big = image_cover(whole, w, h, COVER_BIG_W, COVER_BIG_H, false);
        if (whole != NULL) small = image_cover(whole, w, h, COVER_SMALL_W, COVER_SMALL_H, false);
        free(whole);
    }
    cover_save(dir, "big", big, COVER_BIG_W, COVER_BIG_H);
    cover_save(dir, "small", small, COVER_SMALL_W, COVER_SMALL_H);
    free(big);
    free(small);
    ESP_LOGI(TAG, "cover: %s: %s", path, big ? image : "none");
    // Trả file ZIP về cuốn đang đọc, vì trang sách có ảnh đọc từ đó.
    if (has_ext(book_path, ".epub")) {
        zip_open(book_path);
    } else {
        zip_close();
    }
}

// Ảnh bìa thu nhỏ 8 bit xám (người gọi free), tạo nếu chưa có. NULL nếu sách không có bìa.
static uint8_t *cover_load(const char *path, bool big, int *w, int *h) {
    char dir[64], file[96];
    if (!book_data_dir(path, dir, sizeof(dir))) return NULL;
    snprintf(file, sizeof(file), "%s/cover-%s.g8", dir, big ? "big" : "small");
    const int want_w = big ? COVER_BIG_W : COVER_SMALL_W, want_h = big ? COVER_BIG_H : COVER_SMALL_H;
    uint16_t size[2] = {0, 0};
    uint8_t *px = NULL;
    FILE *f = fopen(file, "rb");
    // Chưa có, hoặc là bìa của bản trước (chưa cắt về kích thước chung): tạo lại.
    if (f == NULL || fread(size, sizeof(size), 1, f) != 1 || (size[0] != 0 && (size[0] != want_w || size[1] != want_h))) {
        if (f != NULL) fclose(f);
        cover_make(path, dir);
        f = fopen(file, "rb");
        if (f == NULL || fread(size, sizeof(size), 1, f) != 1) size[0] = 0;
    }
    if (f == NULL) return NULL;
    if (size[0] == want_w && size[1] == want_h) {
        const size_t n = (size_t)size[0] * size[1];
        px = malloc(n);
        if (px != NULL && fread(px, 1, n, f) != n) {
            free(px);
            px = NULL;
        }
        *w = size[0];
        *h = size[1];
    }
    fclose(f);
    return px;
}

// ---------- Màn hình chính: sách đọc gần đây ở trên, sách ưa thích ở giữa, bốn nút ở dưới ----------

#define HOME_BIG_Y (LIST_TOP + 12)
#define HOME_SMALL_Y (HOME_BIG_Y + COVER_BIG_H + 24)
#define HOME_TILE_STEP 160
#define HOME_FAV_LABEL_Y (HOME_SMALL_Y + COVER_SMALL_H + 8 + S(30))
#define HOME_FAV_Y (HOME_FAV_LABEL_Y + S(40))
// Hàng nút cao như nhau ở mọi cỡ giao diện (nhãn dưới biểu tượng không to quá cỡ Vừa), nên vạch chia đứng yên một chỗ.
#define HOME_BAR_Y (H - ICON_SIZE - 70)

static void show_home(void) {
    static const char *const tabs[4] = {"Thư viện", "Quản lý file", "Chuyển file", "Cài đặt"};
    screen = SCR_HOME;
    recent_load();
    epd_hl_set_all_white(hl);
    gfx_text(hl->front_fb, 32, S(22), 30, "Đọc gần đây", title_battery() - 32);
    fill(32, S(70), W - 64, 2, BLACK);
    if (recent_count == 0) {
        text_wrap(32, HOME_BIG_Y + 20, 28, "Chưa đọc cuốn nào. Chạm Thư viện ở dưới để chọn sách.", W - 64, 3);
    }
    // Bìa nào cũng đúng một kích thước (ảnh được cắt cho vừa); sách không có bìa hiện mấy chữ đầu của tên sách.
    // Chỉ cuốn đọc gần nhất (to, ở trên) hiện tiến trình đọc.
    fav_load();
    const int fav_pages = (fav_count + 3) / 4;
    if (fav_page >= fav_pages) fav_page = fav_pages > 0 ? fav_pages - 1 : 0;
    for (int i = 0; i < recent_count + 4; ++i) {
        const bool big = i == 0, starred = i >= recent_count;
        const int f = fav_page * 4 + i - recent_count;
        if (starred && f >= fav_count) break;
        const char *path = starred ? fav[f] : recent[i];
        char title[300], author[200], s[32], initials[16] = "";
        book_meta(path, title, author, sizeof(author));
        if (title[0] == 0) {
            const char *name = strrchr(path, '/');
            name = name ? name + 1 : path;
            const char *dot = strrchr(name, '.');
            snprintf(title, sizeof(title), "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
        }
        const int bx = big ? 32 : 32 + (starred ? i - recent_count : i - 1) * HOME_TILE_STEP, by = big ? HOME_BIG_Y : starred ? HOME_FAV_Y : HOME_SMALL_Y;
        const int bw = big ? COVER_BIG_W : COVER_SMALL_W, bh = big ? COVER_BIG_H : COVER_SMALL_H;
        int cw = 0, ch = 0;
        uint8_t *px = cover_load(path, big, &cw, &ch);
        if (px != NULL) {
            image_blit(px, cw, ch, hl->front_fb, bx, by);
            free(px);
        } else {
            // Chữ đầu của ba từ đầu tiên trong tên sách.
            int n = 0, words = 0;
            bool start = true;
            for (const char *p = title; *p && words < 3;) {
                const int len = (uint8_t)*p >= 0xF0 ? 4 : (uint8_t)*p >= 0xE0 ? 3 : (uint8_t)*p >= 0xC0 ? 2 : 1;
                if (strchr(" -_.,:()[]", *p) != NULL) {
                    start = true;
                } else if (start) {
                    memcpy(initials + n, p, (size_t)len);
                    n += len;
                    ++words;
                    start = false;
                }
                p += len;
            }
            initials[n] = 0;
            text_center(bx + bw / 2, by + bh / 2 - S(big ? 80 : 44) * 6 / 10, big ? 80 : 44, initials, bw - 12);
        }
        round_box(bx - 2, by - 2, bw + 4, bh + 4, 8, 2, KEEP, WHITE);  // cắt luôn góc của ảnh bìa
        if (big) {
            int percent = book_percent(path);
            if (percent < 0) percent = 0;
            const int tx = bx + bw + 24, tw = W - 32 - tx;
            const int y = text_wrap(tx, by, 34, title, tw, 4);
            gfx_text(hl->front_fb, tx, y + 6, 24, author, tw);
            snprintf(s, sizeof(s), T("Đã đọc %d%%"), percent);
            gfx_text(hl->front_fb, tx, by + bh - 30 - S(36), 26, s, tw);
            progress_bar(tx, by + bh - 20, tw, 18, percent);
        } else {
            gfx_text(hl->front_fb, bx, by + bh + 8, 20, title, bw);
        }
    }
    // Hàng sách ưa thích: bốn cuốn một trang, vuốt để sang trang khác.
    gfx_text(hl->front_fb, 32, HOME_FAV_LABEL_Y, 26, "Ưa thích", W / 2);
    if (fav_pages > 1) {
        char s[32];
        snprintf(s, sizeof(s), "%d / %d", fav_page + 1, fav_pages);
        gfx_text(hl->front_fb, W - 32 - gfx_width(22, s), HOME_FAV_LABEL_Y + 4, 22, s, 120);
    }
    if (fav_count == 0) text_wrap(32, HOME_FAV_Y + 10, 22, "Chưa có sách ưa thích. Chạm ngôi sao trong Thư viện để thêm.", W - 64, 3);
    fill(0, HOME_BAR_Y, W, 2, BLACK);
    for (int i = 0; i < 4; ++i) {
        const int cx = W / 4 * i + W / 8;
        icon(i, cx - ICON_SIZE / 2, HOME_BAR_Y + 14);
        // Bốn nhãn chia nhau bề ngang màn hình, nên ở cỡ Lớn chúng chỉ to bằng cỡ Vừa.
        gfx_ui(set_ui_size > 115 ? 115 : set_ui_size, FONT_UI);
        text_center(cx, HOME_BAR_Y + 14 + ICON_SIZE + 6, 22, tabs[i], W / 4 - 8);
        gfx_ui(set_ui_size, FONT_UI);
    }
    // Có ảnh bìa nên vẽ bằng GC16 đầy đủ.
    refresh("home", &MY_WAVEFORM, MODE_GC16, true);
    pages_until_clean = clean_every;
    ESP_LOGI(TAG, "home: %d recent books", recent_count);
}

// ---------- Màn hình ngủ: vẽ trước khi tắt nguồn, e-ink giữ hình khi không có điện ----------

#define SLEEP_DIR SD_MOUNT_POINT "/waiting_screen"
#define SLEEP_NOTE "Đang ngủ  ·  bấm POWER để mở lại"

static void show_sleep(void) {
    uint8_t *px = NULL;
    int w = 0, h = 0;
    if (set_sleep_img == 0) {
        // Chọn một ảnh PNG hoặc JPEG trong thư mục waiting_screen: ngẫu nhiên, hoặc lần lượt (ảnh thứ turn,
        // số này lưu trong NVS để lần ngủ sau lấy ảnh kế tiếp).
        char pick[300] = "";
        int seen = 0;
        int32_t turn = 0;
        nvs_handle_t nvs;
        const bool in_turn = set_sleep_order && nvs_open("ro", NVS_READWRITE, &nvs) == ESP_OK;
        if (in_turn) nvs_get_i32(nvs, "sleep_idx", &turn);
        DIR *d = opendir(SLEEP_DIR);
        for (struct dirent *e; d != NULL && (e = readdir(d)) != NULL;) {
            if (e->d_type == DT_DIR || e->d_name[0] == '.') continue;
            if (!has_ext(e->d_name, ".png") && !has_ext(e->d_name, ".jpg") && !has_ext(e->d_name, ".jpeg")) continue;
            ++seen;
            if (in_turn ? seen == 1 || seen - 1 == turn : esp_random() % (uint32_t)seen == 0) snprintf(pick, sizeof(pick), SLEEP_DIR "/%s", e->d_name);
        }
        if (d != NULL) closedir(d);
        if (in_turn) {
            const int shown = turn < seen ? turn : 0;
            nvs_set_i32(nvs, "sleep_idx", shown + 1 < seen ? shown + 1 : 0);
            nvs_commit(nvs);
            nvs_close(nvs);
        }
        ESP_LOGI(TAG, "sleep: %d images in the waiting_screen folder", seen);
        if (pick[0]) px = image_file_thumbnail(pick, 2 * W, 2 * H, &w, &h);
    }
    if (px == NULL && set_sleep_img != 2 && has_ext(book_path, ".epub")) {
        // Bìa của cuốn đang đọc, lấy từ file EPUB đang mở.
        char image[400];
        if (first_image(book_dir, image, sizeof(image)) && image[0]) px = image_thumbnail(image, 2 * W, 2 * H, &w, &h);
    }
    // Ảnh phóng to hoặc thu nhỏ cho vừa màn hình: cắt đều hai phía cho kín, hoặc hiện cả ảnh trên nền trắng.
    uint8_t *full = px != NULL ? image_cover(px, w, h, W, H, set_sleep_fit) : NULL;
    free(px);
    if (full != NULL) {
        epd_hl_set_all_white(hl);
        image_blit(full, W, H, hl->front_fb, 0, 0);
        free(full);
        refresh("sleep image", &MY_WAVEFORM, MODE_GC16, true);
        return;
    }
    // Không có ảnh: giữ hình đang hiện, thêm một nhãn ở đáy.
    const int bw = gfx_width(24, SLEEP_NOTE) + 48, bx = (W - bw) / 2, by = H - S(74);
    round_box(bx - 3, by - 3, bw + 6, S(50) + 6, 12, 2, WHITE, KEEP);
    text_center(W / 2, by + S(10), 24, SLEEP_NOTE, bw);
    refresh("sleep label", my_waveform_fast_du(), MODE_DU, false);
}

// ---------- Quản lý file: duyệt thư mục trên thẻ, mở sách ở bất kỳ đâu ----------

#define FILE_ROW_H S(80)
#define FILE_ROWS ROWS_FIT(FILE_ROW_H)
#define FILES_MAX 500
static char files_dir[300] = SD_MOUNT_POINT;
static struct {
    char *name;
    bool dir;
} files[FILES_MAX];
static int files_count, files_page;

static int files_cmp(const void *a, const void *b) {
    const typeof(files[0]) *x = a, *y = b;
    return x->dir != y->dir ? (int)y->dir - (int)x->dir : strcasecmp(x->name, y->name);
}

// Thư mục con (trừ thư mục ẩn và thư mục hệ thống) và các file sách của files_dir, thư mục xếp trước.
static void files_scan(void) {
    while (files_count > 0) free(files[--files_count].name);
    DIR *d = opendir(files_dir);
    if (d == NULL) return;
    for (struct dirent *e; files_count < FILES_MAX && (e = readdir(d)) != NULL;) {
        const bool dir = e->d_type == DT_DIR;
        if (e->d_name[0] == '.' || strcmp(e->d_name, "System Volume Information") == 0 || (!dir && !is_book(e))) continue;
        if ((files[files_count].name = strdup(e->d_name)) == NULL) break;
        files[files_count++].dir = dir;
    }
    closedir(d);
    qsort(files, (size_t)files_count, sizeof(files[0]), files_cmp);
}

static bool files_in_subdir(void) { return strcmp(files_dir, SD_MOUNT_POINT) != 0; }

static void show_files(void) {
    screen = SCR_FILES;
    const int up = files_in_subdir();  // dòng đầu là "lên thư mục trên"
    const int right = list_frame("Quản lý file", files_page, files_count + up, FILE_ROWS);
    const char *where = files_dir + sizeof(SD_MOUNT_POINT) - 1;
    const int where_x = TITLE_X + gfx_width(30, "Quản lý file") + 24;
    gfx_text(hl->front_fb, where_x, S(30), 22, where[0] ? where : "/", right - where_x);
    if (files_count == 0) {
        text_wrap(32, LIST_TOP + (up ? FILE_ROW_H : 0) + S(24), 26, "Không có thư mục con hay sách (EPUB, TXT) ở đây.", W - 64, 3);
    }
    for (int row = 0; row < FILE_ROWS && files_page * FILE_ROWS + row < files_count + up; ++row) {
        const int item = files_page * FILE_ROWS + row - up, y = LIST_TOP + row * FILE_ROW_H;
        const bool dir = item < 0 || files[item].dir;
        if (dir) {
            const int my = y + (FILE_ROW_H - 32) / 2;
            fill(32, my, 16, 8, BLACK);
            frame(32, my + 6, 36, 26, 3);
            gfx_text(hl->front_fb, W - 50, y + S(20), 30, "›", 20);
        }
        gfx_text(hl->front_fb, 84, y + S(22), 28, item < 0 ? "Lên thư mục trên" : files[item].name, W - 84 - 64);
        fill(32, y + FILE_ROW_H - 1, W - 64, 1, BLACK);
    }
    refresh("files", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "files: %s, page %d, %d entries", files_dir, files_page + 1, files_count);
}

// ---------- Menu khi đọc (chạm giữa trang), theo menu trong sách của CrossPoint ----------

enum { MENU_TOC, MENU_MARKS, MENU_MARK, MENU_FAV, MENU_GOTO, MENU_ORIENT, MENU_LIGHT, MENU_CLEAN, MENU_SETTINGS, MENU_CACHE, MENU_COUNT };

static void show_menu(void) {
    fav_load();
    const char *const labels[MENU_COUNT] = {"Mục lục", "Dấu trang", mark_on_page(shown_page) >= 0 ? "Bỏ dấu trang này" : "Đánh dấu trang này",
                                            fav_find(book_path) >= 0 ? "Bỏ khỏi ưa thích" : "Thêm vào ưa thích", "Đi tới…", "Hướng đọc sách", "Đèn", "Làm sạch màn hình", "Cài đặt", "Xoá bộ đệm cuốn này"};
    screen = SCR_MENU;
    plain_frame("Menu", "Chạm một dòng để chọn  ·  ‹ để quay lại trang sách");
    for (int i = 0; i < MENU_COUNT; ++i) {
        const int y = LIST_TOP + i * MENU_ROW_H;
        gfx_text(hl->front_fb, 32, y + S(24), 32, labels[i], W - (i == MENU_LIGHT ? 250 : i == MENU_ORIENT ? 320 : 110));
        if (i == MENU_LIGHT) {
            toggle_draw(W - 32 - 76, y + (MENU_ROW_H - 36) / 2, light_on);
        } else if (i == MENU_FAV) {
            // Ngôi sao đen = cuốn đang đọc đã ở trong mục Ưa thích, sao viền = chưa.
            star(W - 32 - 22, y + MENU_ROW_H / 2, 22, fav_find(book_path) >= 0);
        } else {
            if (i == MENU_ORIENT) {
                char value[40];
                setting_text(SET_ORIENT, set_orient, value, sizeof(value));
                gfx_text(hl->front_fb, W - 70 - gfx_width(28, value), y + S(26), 28, value, 200);
            }
            gfx_text(hl->front_fb, W - 50, y + S(22), 32, "›", 20);
        }
        fill(32, y + MENU_ROW_H - 1, W - 64, 1, BLACK);
    }
    refresh("menu", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "menu shown");
}

// ---------- Cài đặt: danh sách theo nhóm; mục có lựa chọn mở pop-up ----------

#define SET_ROW_H S(72)
#define POP_W (S(480) > W - 40 ? W - 40 : S(480))
#define POP_ROW_H S(70)
#define POP_HEAD_H S(90)
#define INFO_LINES 6

#define CAT_ROW_H S(130)
static int settings_cat = -1;  // nhóm đang mở; -1 = đang ở danh sách các nhóm

// Mục thứ k (đếm từ 0) của nhóm đang mở, hoặc -1.
static int settings_nth(int k) {
    for (int i = 0; i < SET_COUNT; ++i) {
        if (settings[i].cat == settings_cat && k-- == 0) return i;
    }
    return -1;
}

// Mép trên của dòng i trên màn hình của nhóm chứa nó.
static int settings_row_y(int i) {
    int y = LIST_TOP;
    for (int k = 0; k < i; ++k) {
        if (settings[k].cat == settings[i].cat) y += SET_ROW_H;
    }
    return y;
}

static void show_settings(void) {
    static const char *const names[CAT_COUNT] = {"Hệ thống", "Đọc sách", "Dòng trạng thái", "Hiển thị", "Màn hình ngủ"};
    static const char *const notes[CAT_COUNT] = {"Ngôn ngữ, phím, bộ đệm, cập nhật, thông tin", "Phông chữ, cỡ chữ, dòng, lề, ảnh, hướng đọc",
                                                 "Số trang, phần trăm, tên chương, tiến trình, pin",
                                                 "Chữ giao diện, làm sạch màn hình, đèn, pin", "Tự ngủ, tắt nguồn, phím thức dậy, hình khi ngủ"};
    char title[64];
    screen = SCR_SETTINGS;
    if (settings_cat < 0) {
        plain_frame("Cài đặt", "Chạm một nhóm để mở  ·  ‹ để quay lại");
        for (int c = 0; c < CAT_COUNT; ++c) {
            const int y = LIST_TOP + c * CAT_ROW_H;
            gfx_text(hl->front_fb, 32, y + S(22), 34, names[c], W - 110);
            gfx_text(hl->front_fb, 32, y + S(76), 22, notes[c], W - 110);
            gfx_text(hl->front_fb, W - 50, y + S(42), 32, "›", 20);
            fill(32, y + CAT_ROW_H - 1, W - 64, 1, BLACK);
        }
        refresh("settings", page_waveform(), MODE_GC16, true);
        ESP_LOGI(TAG, "settings shown: categories");
        return;
    }
    snprintf(title, sizeof(title), T("Cài đặt › %s"), T(names[settings_cat]));
    plain_frame(title, "Chạm một dòng để đổi  ·  ‹ để quay lại");
    for (int i = 0; i < SET_COUNT; ++i) {
        if (settings[i].cat != settings_cat) continue;
        const int y = settings_row_y(i);
        // Nhãn bên trái được hết bề ngang còn lại sau phần bên phải (nút gạt, hoặc giá trị và mũi tên).
        int right = W - 70;  // mép phải của giá trị, ngay trước mũi tên
        if (settings[i].type == ROW_TOGGLE) {
            right = W - 32 - 76;
            toggle_draw(right, y + (SET_ROW_H - 36) / 2, *settings[i].value);
        } else {
            if (settings[i].type == ROW_CHOICE) {
                char value[64];
                setting_text(i, *settings[i].value, value, sizeof(value));
                // Giá trị dài chỉ bị cắt khi nhãn cũng dài; nhãn luôn còn ít nhất 200 điểm ảnh.
                const int room = W - 70 - 32 - S(16) - gfx_width(30, settings[i].label), w = gfx_width(28, value);
                const int max = room > W - 70 - 32 - S(16) - 200 ? room : W - 70 - 32 - S(16) - 200;
                right -= w > max ? max : w;
                gfx_text(hl->front_fb, right, y + S(20), 28, value, max);
            }
            gfx_text(hl->front_fb, W - 50, y + S(16), 30, "›", 20);
        }
        gfx_text(hl->front_fb, 32, y + S(18), 30, settings[i].label, right - S(16) - 32);
        fill(32, y + SET_ROW_H - 1, W - 64, 1, BLACK);
    }
    refresh("settings", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "settings shown: %s", names[settings_cat]);
}

// Pop-up của mục đang chỉnh, vẽ đè lên màn Cài đặt (hoặc lên menu khi đọc: popup_menu). popup_y là mép trên của hộp.
static int popup_setting, popup_y;
static bool popup_menu;

static void show_popup(int i) {
    const int n = i == SET_INFO ? INFO_LINES : settings[i].count;
    const int h = POP_HEAD_H + n * POP_ROW_H + 16, x = (W - POP_W) / 2;
    popup_setting = i;
    popup_y = (H - h) / 2;
    screen = SCR_POPUP;
    round_box(x - 4, popup_y - 4, POP_W + 8, h + 8, 16, 2, WHITE, KEEP);
    gfx_text(hl->front_fb, x + 24, popup_y + S(22), 30, settings[i].label, POP_W - 48);
    fill(x + 24, popup_y + S(72), POP_W - 48, 2, BLACK);
    for (int k = 0; k < n; ++k) {
        const int y = popup_y + POP_HEAD_H + k * POP_ROW_H;
        char s[80];
        if (i != SET_INFO) {
            // Ô tròn chọn một: lựa chọn đang dùng được tô đen.
            setting_text(i, settings[i].choices[k], s, sizeof(s));
            const int box = y + (POP_ROW_H - 30) / 2;
            round_box(x + 28, box, 30, 30, 8, 2, KEEP, KEEP);
            if (settings[i].choices[k] == *settings[i].value) round_box(x + 35, box + 7, 16, 16, 4, 2, BLACK, KEEP);
            gfx_text(hl->front_fb, x + 80, y + S(14), 30, s, POP_W - 110);
            continue;
        }
        uint64_t total = 0, unused = 0;
        esp_vfs_fat_info(SD_MOUNT_POINT, &total, &unused);
        switch (k) {
            case 0: snprintf(s, sizeof(s), T("Bản dựng: %s"), __DATE__); break;
            case 1: snprintf(s, sizeof(s), T("Thẻ nhớ: còn %u / %u MB"), (unsigned)(unused >> 20), (unsigned)(total >> 20)); break;
            case 2: snprintf(s, sizeof(s), T("Sách trong thư mục books: %d"), lib_count); break;
            case 3: snprintf(s, sizeof(s), "VCOM: %d mV", base_vcom_mv); break;
            case 4: snprintf(s, sizeof(s), T("Pin: %d%%%s"), battery_pct, battery_charging ? T(", đang sạc") : ""); break;
            default: snprintf(s, sizeof(s), T("Bộ nhớ trống: %u KB"), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024)); break;
        }
        gfx_text(hl->front_fb, x + 28, y + S(16), 26, s, POP_W - 56);
    }
    refresh("popup", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "popup shown: %s", settings[i].label);
}

// ---------- Màn hình trước khi ngủ ----------
// Thức dậy thì máy vẽ lại đúng màn hình đang hiện lúc ngủ. Nếu máy tắt nguồn hẳn trong lúc ngủ, màn hình đó được ghi
// vào NVS ngay trước khi tắt, rồi lấy lại (và xoá) ở lần bật máy sau.

// Vẽ lại màn hình đang hiện. Kính đang hiện hình ngủ, nên lần vẽ đầu kéo mọi điểm ảnh bằng GC16 đầy đủ.
static void screen_redraw(int page) {
    if (!book_path[0] && (screen == SCR_READ || screen == SCR_TOC || screen == SCR_MENU)) screen = SCR_HOME;
    panel_state_unknown = true;
    switch (screen) {
        case SCR_READ: show_page(page, true); break;
        case SCR_HOME: show_home(); break;
        case SCR_LIBRARY: show_library(); break;
        case SCR_FILES: show_files(); break;
        case SCR_TOC: show_toc(page); break;
        case SCR_MENU:
            shown_page = page;
            show_menu();
            break;
        case SCR_SETTINGS: show_settings(); break;
        case SCR_POPUP:
            if (popup_menu) {
                shown_page = page;
                show_menu();
            } else {
                show_settings();
            }
            show_popup(popup_setting);
            break;
    }
}

typedef struct {
    uint8_t screen, from, popup;
    int8_t cat;
    int16_t lib_page, toc_page, files_page, fav_page;
    char files_dir[sizeof(files_dir)];
} resume_t;

static void resume_save(void) {
    resume_t r = {.screen = (uint8_t)screen, .from = (uint8_t)settings_from, .popup = (uint8_t)popup_setting,
                  .cat = (int8_t)settings_cat, .lib_page = (int16_t)lib_page, .toc_page = (int16_t)toc_page,
                  .files_page = (int16_t)files_page, .fav_page = (int16_t)fav_page};
    strcpy(r.files_dir, files_dir);
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READWRITE, &nvs) != ESP_OK) return;
    const esp_err_t err = nvs_set_blob(nvs, "resume", &r, sizeof(r));
    nvs_commit(nvs);
    nvs_close(nvs);
    ESP_LOGI(TAG, "resume: saved screen %d: %s", (int)screen, esp_err_to_name(err));
}

// Lấy lại màn hình đã ghi; bản ghi chỉ dùng một lần. Gọi sau khi đã quét thư viện và mở cuốn đang đọc.
// false = không có bản ghi, hoặc đó là trang sách: máy khởi động như thường.
static bool resume_take(void) {
    resume_t r;
    size_t len = sizeof(r);
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READWRITE, &nvs) != ESP_OK) return false;
    const esp_err_t err = nvs_get_blob(nvs, "resume", &r, &len);
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_erase_key(nvs, "resume");
        nvs_commit(nvs);
    }
    nvs_close(nvs);
    if (err != ESP_OK || len != sizeof(r)) return false;
    r.files_dir[sizeof(r.files_dir) - 1] = 0;
    // Bản ghi có thể do một bản firmware khác để lại: số nào ngoài khoảng thì bỏ cả bản ghi.
    if (r.screen == SCR_READ || r.screen > SCR_POPUP || r.from > SCR_POPUP || r.popup >= SET_COUNT || r.cat < -1 || r.cat >= CAT_COUNT ||
        r.lib_page < 0 || r.toc_page < 0 || r.files_page < 0 || r.fav_page < 0 ||
        strncmp(r.files_dir, SD_MOUNT_POINT, sizeof(SD_MOUNT_POINT) - 1) != 0) {
        return false;
    }
    screen = r.screen;
    settings_from = r.from;
    popup_setting = r.popup;
    settings_cat = r.cat;
    fav_page = r.fav_page;
    // Thẻ nhớ có thể đã đổi trong lúc máy tắt: trang danh sách không còn thì về trang đầu.
    lib_page = r.lib_page * LIB_ROWS < lib_count ? r.lib_page : 0;
    toc_page = r.toc_page * TOC_ROWS < toc_count ? r.toc_page : 0;
    strcpy(files_dir, r.files_dir);
    files_scan();
    files_page = r.files_page * FILE_ROWS < files_count + files_in_subdir() ? r.files_page : 0;
    ESP_LOGI(TAG, "resume: back to screen %d", (int)screen);
    return true;
}

// Hiện hộp "Đang mở sách…" rồi mở sách. Trả về trang đang đọc dở, hoặc 0 nếu không mở được.
static int open_with_notice(const char *path) {
    round_box(40, H / 2 - 50, W - 80, 100, 12, 2, WHITE, KEEP);
    gfx_text(hl->front_fb, 64, text_mid(H / 2 - 50, 100, 30), 30, "Đang mở sách…", W - 128);
    refresh("DU-14 opening", my_waveform_fast_du(), MODE_DU, false);
    return open_book(path);
}

// Mở cuốn ở dòng `row` của trang Thư viện đang hiện. Trả về trang đang đọc dở, hoặc 0 nếu không mở được.
static int library_open(int row) {
    const int i = lib_page * LIB_ROWS + row;
    if (row < 0 || row >= LIB_ROWS || i >= lib_count) return 0;
    char path[300];
    snprintf(path, sizeof(path), BOOKS_DIR "/%s", lib_name[i]);
    return open_with_notice(path);
}

static void show_pattern(int pattern) {
    static const char *names[PATTERN_COUNT] = {"white", "16-gray-bars", "text-page", "alignment"};
    ESP_LOGI(TAG, "pattern %d: %s", pattern, names[pattern]);
    draw_pattern(pattern, 0);
    refresh("GC16", &MY_WAVEFORM, MODE_GC16, true);
    pages_until_clean = clean_every;
}

// Đổi qua lại giữa hai trang chữ bằng từng waveform của hãng để lấy số đo cho M3.
static void benchmark(void) {
    const struct {
        const char *name;
        const EpdWaveform *wf;
        enum EpdDrawMode mode;
        bool full;
    } steps[] = {
        {"GC16-48 full", &MY_WAVEFORM, MODE_GC16, true},
        {"DU-20", &MY_WAVEFORM, MODE_DU, false},
        {"DU-14", my_waveform_fast_du(), MODE_DU, false},
        {"DU-8", my_waveform_short_du(), MODE_DU, false},
        {"GL16-48", &MY_WAVEFORM, MODE_GL16, false},
        {"GL16-37", my_waveform_fast(), MODE_GL16, false},
        {"GL16-gray8-30", my_waveform_gray8(), MODE_GL16, false},
        {"GC16-36 full", my_waveform_fast(), MODE_GC16, true},
    };
    ESP_LOGI(TAG, "benchmark start");
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        if (steps[i].wf == NULL) {
            ESP_LOGW(TAG, "refresh %s: waveform not available", steps[i].name);
            continue;
        }
        draw_pattern(2, (int)(i & 1));
        refresh(steps[i].name, steps[i].wf, steps[i].mode, steps[i].full);
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
    ESP_LOGI(TAG, "benchmark done");
}

// Thử lưu ảnh: với từng cách, vẽ trang chữ rồi xoá về trang trắng và dừng lại để nhìn.
// Trang trắng có số thứ tự của cách ở cuối màn hình; chữ mờ còn sót lại phía trên là ảnh lưu.
static int base_vcom_mv = VCOM_DEFAULT_MV;

static void ghost_test(void) {
    const struct {
        const char *label;
        const EpdWaveform *wf;
        enum EpdDrawMode mode;
        bool full;
        bool clear_first;  // 3 chu kỳ đen/trắng trước khi vẽ, như đường "clean" của hãng
        int vcom_mv;       // 0 = giữ VCOM đang dùng
    } steps[] = {
        {"1 GC16-48", &MY_WAVEFORM, MODE_GC16, true, false, 0},
        {"2 PAGE-36", page_waveform(), MODE_GC16, true, false, 0},
        {"3 CLEAR+GC16", &MY_WAVEFORM, MODE_GC16, true, true, 0},
        {"4 GL16-48", &MY_WAVEFORM, MODE_GL16, false, false, 0},
        {"5 DU-20", &MY_WAVEFORM, MODE_DU, false, false, 0},
        {"6 DU-14", my_waveform_fast_du(), MODE_DU, false, false, 0},
        {"7 GC16 VCOM1200", &MY_WAVEFORM, MODE_GC16, true, false, 1200},
        {"8 GC16 VCOM2000", &MY_WAVEFORM, MODE_GC16, true, false, 2000},
    };
    ESP_LOGI(TAG, "ghost test start");
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        if (steps[i].wf == NULL) continue;
        epd_set_vcom(steps[i].vcom_mv ? steps[i].vcom_mv : base_vcom_mv);
        // Trang chữ luôn được vẽ bằng đường sạch nhất, để mỗi cách bắt đầu từ cùng một trạng thái.
        draw_pattern(2, 0);
        clear_next = true;
        refresh("ghost: text page", &MY_WAVEFORM, MODE_GC16, true);
        vTaskDelay(pdMS_TO_TICKS(2000));
        epd_hl_set_all_white(hl);
        text(40, H - 120, 5, steps[i].label);
        clear_next = steps[i].clear_first;
        refresh(steps[i].label, steps[i].wf, steps[i].mode, steps[i].full);
        vTaskDelay(pdMS_TO_TICKS(7000));
    }
    epd_set_vcom(base_vcom_mv);
    pages_until_clean = 1;  // màn hình vừa qua nhiều cách vẽ: trang kế tiếp làm sạch
    ESP_LOGI(TAG, "ghost test done");
}

// ---------- VCOM từ chip Bluetooth audio ----------

// Trả về VCOM (mV, số dương) đọc từ bản ghi "V1|-mV|panel" ở slot 470, hoặc 0 nếu không đọc được.
static int read_vcom_mv(void) {
    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    };
    if (uart_driver_install(UART_NUM_1, 1024, 0, 0, NULL, 0) != ESP_OK) return 0;
    uart_param_config(UART_NUM_1, &cfg);
    uart_set_pin(UART_NUM_1, BT_AUDIO_TX_PIN, BT_AUDIO_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    int result = 0;
    static char buf[512];
    for (int attempt = 1; attempt <= 6 && result == 0; ++attempt) {
        static const char cmd[] = "AT+RDATA=470\r\n";
        uart_flush_input(UART_NUM_1);
        uart_write_bytes(UART_NUM_1, cmd, sizeof(cmd) - 1);
        int len = 0;
        const int64_t deadline = esp_timer_get_time() + 1800000;
        const char *record = NULL;
        while (esp_timer_get_time() < deadline && record == NULL) {
            const int n = uart_read_bytes(UART_NUM_1, buf + len, sizeof(buf) - 1 - len, pdMS_TO_TICKS(50));
            if (n > 0) len += n;
            buf[len] = 0;
            record = strstr(buf, "AT+RDATA=470,V1|");
            if (record && !strchr(record, '\n')) record = NULL;  // chờ đủ dòng
            if (len >= (int)sizeof(buf) - 1) break;
        }
        for (int i = 0; i < len; ++i) {
            if (buf[i] == '\r' || buf[i] == '\n') buf[i] = ' ';
        }
        ESP_LOGI(TAG, "vcom attempt %d: %d bytes: %s", attempt, len, buf);
        if (strstr(buf, "ERROR")) break;  // chip đã trả lời: không có bản ghi, thử lại cũng vậy
        if (record) {
            const int mv = -atoi(record + 16);
            if (mv >= EPD_VCOM_MIN_MV && mv <= EPD_VCOM_MAX_MV && mv % 10 == 0) result = mv;
        }
    }
    if (result == 0) {
        // Phân biệt "chip không trả lời" với "chưa có bản ghi hiệu chỉnh": hỏi phiên bản chip.
        static const char ver[] = "AT+GVER=1\r\n";
        uart_flush_input(UART_NUM_1);
        uart_write_bytes(UART_NUM_1, ver, sizeof(ver) - 1);
        const int n = uart_read_bytes(UART_NUM_1, buf, sizeof(buf) - 1, pdMS_TO_TICKS(1000));
        buf[n > 0 ? n : 0] = 0;
        for (int i = 0; i < n; ++i) {
            if (buf[i] == '\r' || buf[i] == '\n') buf[i] = ' ';
        }
        ESP_LOGI(TAG, "vcom: chip version reply: %d bytes: %s", n, buf);
    }
    uart_driver_delete(UART_NUM_1);
    return result;
}

// ---------- Cảm ứng FT6336U ----------

static bool touch_read(uint8_t reg, uint8_t *out, size_t n) {
    if (!shared_i2c_bus_lock(100)) return false;
    const esp_err_t err = shared_i2c_bus_transmit_receive_locked(I2C_NUM_1, TOUCH_I2C_ADDR, &reg, 1, out, n, 50);
    shared_i2c_bus_unlock();
    return err == ESP_OK;
}

static void touch_init(void) {
    epd_board_adapter_tp_reset();
    gpio_set_direction(TOUCH_INT_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(TOUCH_INT_PIN, GPIO_PULLUP_ONLY);
    uint8_t chip = 0, fw = 0;
    const bool ok = touch_read(0xA3, &chip, 1) && touch_read(0xA6, &fw, 1);
    // Như hãng: chân INT giữ mức thấp suốt lúc ngón tay còn chạm. Mặc định của chip chỉ phát xung ngắn,
    // vòng lặp 20 ms bắt hụt và phải giữ lâu mới nhận.
    const uint8_t int_mode = 0x00;
    if (shared_i2c_bus_lock(100)) {
        shared_i2c_bus_write_reg_locked(I2C_NUM_1, TOUCH_I2C_ADDR, 0xA4, &int_mode, 1, 50);
        shared_i2c_bus_unlock();
    }
    ESP_LOGI(TAG, "touch: %s chip=0x%02X fw=0x%02X%s", ok ? "ok" : "FAILED", chip, fw,
             ok && fw != 0x04 ? " (vendor expects fw 0x04)" : "");
}

// Gọi mỗi vòng lặp. Trả về 'H', 'P', 'N' khi vừa chạm phím viền HOME, PREV, NEXT. Trên màn hình, báo lúc nhả tay:
// 'T' = chạm (toạ độ lúc đặt tay trong tap_x, tap_y); 'L', 'R', 'U', 'D' = vuốt sang trái, phải, lên, xuống
// (tay đi từ SWIPE_MIN điểm ảnh trở lên). Ngược lại 0.
#define SWIPE_MIN 70
#define DOUBLE_TAP_MS 400
static int tap_x, tap_y;

static char touch_poll(void) {
    static bool down, on_screen;
    static int last_x, last_y;
    uint8_t b[5];
    if (!down && gpio_get_level(TOUCH_INT_PIN) != 0) return 0;
    if (!touch_read(0x02, b, sizeof(b))) return 0;
    const int count = b[0] & 0x0F;
    const int event = b[1] >> 6;  // 0 = chạm, 1 = nhả, 2 = đang giữ
    if (count == 0 || count > 2 || event == 1) {
        if (!down) return 0;
        down = false;
        ESP_LOGI(TAG, "touch up at raw x=%d y=%d", last_x, last_y);
        if (!on_screen) return 0;
        const int dx = last_x - tap_x, dy = last_y - tap_y;
        if (abs(dx) >= SWIPE_MIN && abs(dx) >= abs(dy)) return dx < 0 ? 'L' : 'R';
        if (abs(dy) >= SWIPE_MIN) return dy < 0 ? 'U' : 'D';
        return 'T';
    }
    last_x = ((b[1] & 0x0F) << 8) | b[2];
    last_y = ((b[3] & 0x0F) << 8) | b[4];
    if (down) return 0;
    down = true;
    on_screen = last_y <= H;
    if (!on_screen) {
        const char *key = abs(last_x - TOUCH_VK_HOME_X) <= TOUCH_VK_TOL   ? "HOME"
                          : abs(last_x - TOUCH_VK_PREV_X) <= TOUCH_VK_TOL ? "PREV"
                          : abs(last_x - TOUCH_VK_NEXT_X) <= TOUCH_VK_TOL ? "NEXT"
                                                                          : "?";
        ESP_LOGI(TAG, "touch down bezel %s raw x=%d y=%d", key, last_x, last_y);
        return key[0] == '?' ? 0 : key[0];
    }
    ESP_LOGI(TAG, "touch down raw x=%d y=%d points=%d", last_x, last_y, count);
    tap_x = last_x;
    tap_y = last_y;
    return 0;
}

// ---------- Đèn nền ----------

static void light_init(void) {
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    const int pins[2] = {FL_COOL_PIN, FL_WARM_PIN};
    for (int ch = 0; ch < 2; ++ch) {
        const ledc_channel_config_t channel = {
            .gpio_num = pins[ch],
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = (ledc_channel_t)ch,
            .timer_sel = LEDC_TIMER_0,
            .duty = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&channel));
    }
}

// Kênh 0 là đèn lạnh, kênh 1 là đèn ấm. Độ ấm 50% = hai kênh cùng ở độ sáng đã đặt; lệch về một phía thì kênh kia giảm dần.
static void light_set(bool on) {
    const int share[2] = {2 * (100 - set_warm), 2 * set_warm};
    for (int ch = 0; ch < 2; ++ch) {
        const uint32_t duty = on ? (uint32_t)(FL_DUTY_MAX * set_bright / 100 * (share[ch] > 100 ? 100 : share[ch]) / 100) : 0;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
    }
    ESP_LOGI(TAG, "light %s, brightness %d%%, warmth %d%%", on ? "on" : "off", set_bright, set_warm);
}

// ---------- Phím ----------

typedef struct {
    const char *name;
    int long_ms;
    int held_ms;
    bool armed;       // đã thấy phím nhả ít nhất một lần kể từ khi bật máy
    bool long_fired;
} btn_t;

typedef enum { KEY_NONE, KEY_SHORT, KEY_LONG } key_event_t;

// Bấm ngắn báo lúc nhả; giữ báo ngay khi đủ thời gian.
static key_event_t key_update(btn_t *k, bool pressed) {
    if (!pressed) {
        const bool was_short = k->armed && k->held_ms >= 30 && !k->long_fired;
        k->armed = true;
        k->held_ms = 0;
        k->long_fired = false;
        if (was_short) ESP_LOGI(TAG, "key %s short", k->name);
        return was_short ? KEY_SHORT : KEY_NONE;
    }
    if (!k->armed) return KEY_NONE;
    k->held_ms += POLL_MS;
    if (k->long_ms > 0 && !k->long_fired && k->held_ms >= k->long_ms) {
        k->long_fired = true;
        ESP_LOGI(TAG, "key %s long", k->name);
        return KEY_LONG;
    }
    return KEY_NONE;
}

// Nút AI: giữ = bật / tắt đèn ở mọi nơi. Bấm ngắn thì trả về true và người gọi quyết định: mở menu khi đang đọc sách,
// lùi một cấp ở các màn hình khác.
static btn_t k_ai = {.name = "AI", .long_ms = BOARD_BOOT_LONG_PRESS_MS};

static bool ai_poll(void) {
    const key_event_t e = key_update(&k_ai, gpio_get_level(BOOT_BUTTON_GPIO) == 0);
    if (e == KEY_LONG) {
        light_on = !light_on;
        light_set(light_on);
    }
    return e == KEY_SHORT;
}

// ---------- Chuyển file qua Wi-Fi (theo File Transfer của CrossPoint) ----------
// Chạy như một chuỗi màn hình riêng, có vòng chờ thao tác riêng, cho tới khi người dùng thoát về màn hình chính.

enum { IN_TAP = 256, IN_HOME, IN_BACK, IN_NEXT, IN_PREV };

// Phím HOME đã được bấm trong một màn hình có vòng chờ riêng: các màn hình đó lùi ra hết, về màn hình chính.
static bool go_home;

// Chờ một thao tác: ký tự từ cổng log (1..255), hoặc IN_TAP (toạ độ trong tap_x, tap_y), IN_HOME, IN_NEXT, IN_PREV,
// IN_BACK (vuốt sang phải như iOS, chạm nút quay lại ở góc trên bên trái, hoặc bấm nút AI) = lùi một cấp.
static int modal_input(void) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        battery_poll(true);  // màn hình nào chờ ở đây cũng có dòng tiêu đề
        const int ch = fgetc(stdin);
        if (ch > 0 && ch < 256) return ch;
        if (ai_poll()) return IN_BACK;
        const char touch = touch_poll();
        if (touch == 'T') return BACK_ZONE(tap_x, tap_y) ? IN_BACK : IN_TAP;
        if (touch == 'H') {
            go_home = true;
            return IN_HOME;
        }
        if (touch == 'R') return IN_BACK;
        if (touch == 'N' || touch == 'L' || touch == 'U') return IN_NEXT;
        if (touch == 'P' || touch == 'D') return IN_PREV;
    }
}

// Như modal_input, cho màn hình gồm các dòng cao row_h bắt đầu từ top. Từ cổng log: h = HOME, B = lùi, n / p = trang sau / trước,
// chữ số k = chạm dòng k.
static int list_input(int top, int row_h) {
    for (;;) {
        const int in = modal_input();
        if (in >= IN_TAP) return in;
        if (in == 'h') {
            go_home = true;
            return IN_HOME;
        }
        if (in == 'B' || in == 'a') return IN_BACK;
        if (in == 'n') return IN_NEXT;
        if (in == 'p') return IN_PREV;
        if (in >= '0' && in <= '9') {
            tap_x = W / 2;
            tap_y = top + (in - '0') * row_h + 10;
            return IN_TAP;
        }
    }
}

static void transfer_notice(const char *title, const char *big, const char *small, const char *hint) {
    plain_frame(title, hint);
    const int y = text_wrap(32, LIST_TOP + 60, 32, big, W - 64, 3);
    text_wrap(32, y + 16, 26, small, W - 64, 8);
    refresh("notice", page_waveform(), MODE_GC16, true);
}

// ---------- Dấu trang và "Đi tới" của menu khi đọc: màn hình riêng, có vòng chờ thao tác riêng ----------

// Danh sách dấu trang. Chọn một dấu thì đặt *page (đếm từ 1) và trả về true; HOME thì trả về false.
static bool bookmarks_modal(int *page) {
    for (int first = 0;;) {
        list_frame("Dấu trang", first / TOC_ROWS, mark_count, TOC_ROWS);
        if (mark_count == 0) text_wrap(32, LIST_TOP + 20, 26, "Chưa có dấu trang. Mở menu khi đọc rồi chọn Đánh dấu trang này.", W - 64, 3);
        for (int row = 0; row < TOC_ROWS && first + row < mark_count; ++row) {
            char line[160];
            const int n = snprintf(line, sizeof(line), "%d  ·  ", reader_page_of_offset(marks[first + row]) + 1);
            reader_snippet(marks[first + row], line + n, (int)sizeof(line) - n);
            gfx_text(hl->front_fb, 32, LIST_TOP + row * TOC_ROW_H + S(14), 28, line, W - 64);
        }
        refresh("bookmarks", page_waveform(), MODE_GC16, true);
        const int in = list_input(LIST_TOP, TOC_ROW_H);
        const int i = first + (tap_y - LIST_TOP) / TOC_ROW_H;
        if (in == IN_HOME || in == IN_BACK) return false;
        if (in == IN_NEXT && first + TOC_ROWS < mark_count) first += TOC_ROWS;
        if (in == IN_PREV && first > 0) first -= TOC_ROWS;
        if (in == IN_TAP && tap_y >= LIST_TOP && i < mark_count) {
            *page = reader_page_of_offset(marks[i]) + 1;
            return true;
        }
    }
}

#define GOTO_BAR_Y (LIST_TOP + S(170))
#define GOTO_BTN_Y (GOTO_BAR_Y + 60 + S(60))
#define GOTO_BTN_H S(90)
#define GOTO_OK_Y (GOTO_BTN_Y + GOTO_BTN_H + S(40))

// Chọn một vị trí theo phần trăm của cuốn sách: chạm thanh, hoặc các nút cộng trừ, rồi "Đi tới". Từ cổng log:
// chữ số k = k0 %, Enter = đi. Đặt *page và trả về true; HOME thì trả về false.
static bool goto_modal(int *page) {
    static const int steps[4] = {-10, -1, 1, 10};
    static const char *const labels[4] = {"−10", "−1", "+1", "+10"};
    const long size = reader_text_size() > 0 ? reader_text_size() : 1;
    const int bw = (W - 64) / 4;
    for (int percent = (int)((int64_t)reader_page_offset(*page - 1) * 100 / size);;) {
        char s[16];
        plain_frame("Đi tới…", "Chạm thanh hoặc các nút để chọn  ·  HOME để huỷ");
        snprintf(s, sizeof(s), "%d%%", percent);
        text_center(W / 2, LIST_TOP + S(50), 56, s, W - 64);
        fill(32, GOTO_BAR_Y, (W - 64) * percent / 100, 60, BLACK);
        round_box(32, GOTO_BAR_Y, W - 64, 60, 12, 2, KEEP, WHITE);  // cắt luôn góc của phần đã tô
        for (int i = 0; i < 4; ++i) {
            round_box(32 + i * bw + 4, GOTO_BTN_Y, bw - 8, GOTO_BTN_H, 12, 2, KEEP, KEEP);
            text_center(32 + i * bw + bw / 2, text_mid(GOTO_BTN_Y, GOTO_BTN_H, 34), 34, labels[i], bw - 16);
        }
        round_box(32, GOTO_OK_Y, W - 64, GOTO_BTN_H, 12, 3, KEEP, KEEP);
        text_center(W / 2, text_mid(GOTO_OK_Y, GOTO_BTN_H, 34), 34, "Đi tới", W - 96);
        refresh("goto", page_waveform(), MODE_GC16, true);
        const int in = modal_input();
        bool go = in == '\r' || in == '\n';
        if (in == 'h') go_home = true;
        if (in == IN_HOME || in == IN_BACK || in == 'h') return false;
        if (in >= '0' && in <= '9') percent = (in - '0') * 10;
        if (in == IN_TAP && tap_y >= GOTO_BAR_Y - 30 && tap_y < GOTO_BAR_Y + 90) percent = (tap_x - 32) * 100 / (W - 64);
        if (in == IN_TAP && tap_y >= GOTO_BTN_Y && tap_y < GOTO_BTN_Y + GOTO_BTN_H && tap_x >= 32 && tap_x < 32 + 4 * bw) {
            percent += steps[(tap_x - 32) / bw];
        }
        if (in == IN_TAP && tap_y >= GOTO_OK_Y && tap_y < GOTO_OK_Y + GOTO_BTN_H) go = true;
        percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        if (go) {
            const long at = (long)((int64_t)size * percent / 100);
            *page = reader_page_of_offset(at < size ? at : size - 1) + 1;
            return true;
        }
    }
}

#define UPDATE_MAX 6
#define UPDATE_ROW_H S(96)

static void update_progress(int percent) {
    char s[40];
    snprintf(s, sizeof(s), T("Đang ghi… %d%%"), percent);
    transfer_notice("Cập nhật firmware", s, "Đừng tắt máy trong lúc này.", "");
}

// Thông báo cần người dùng đọc: chờ chạm hoặc HOME.
static void transfer_alert(const char *title, const char *big, const char *small) {
    transfer_notice(title, big, small, "Chạm màn hình để tiếp tục");
    for (int in = 0; in != IN_TAP && in != IN_HOME && in != IN_BACK;) in = list_input(0, 1);
}

#define ASK_TOP S(470)

// Câu hỏi có / không. HOME = không.
static bool transfer_ask(const char *title, const char *big, const char *small, const char *question) {
    plain_frame(title, "Chạm một dòng để chọn");
    int y = text_wrap(32, LIST_TOP + 60, 32, big, W - 64, 2);
    y = text_wrap(32, y + 16, 26, small, W - 64, 3);
    text_wrap(32, y + 30, 30, question, W - 64, 2);
    fill(32, ASK_TOP - 1, W - 64, 1, BLACK);
    for (int i = 0; i < 2; ++i) {
        gfx_text(hl->front_fb, 32, ASK_TOP + i * MENU_ROW_H + S(30), 32, i == 0 ? "Có" : "Không", W - 64);
        fill(32, ASK_TOP + (i + 1) * MENU_ROW_H - 1, W - 64, 1, BLACK);
    }
    refresh("ask", page_waveform(), MODE_GC16, true);
    for (;;) {
        const int in = list_input(ASK_TOP, MENU_ROW_H);
        if (in == IN_HOME || in == IN_BACK) return false;
        if (in != IN_TAP || tap_y < ASK_TOP) continue;
        const int row = (tap_y - ASK_TOP) / MENU_ROW_H;
        if (row <= 1) return row == 0;
    }
}

// Pop-up chọn bản firmware để cài, vẽ đè lên màn Cài đặt: mọi file .bin ở thư mục gốc của thẻ nhớ là firmware của
// RO-m4p (tối đa UPDATE_MAX), mỗi dòng có tên file và phiên bản. Có một bản cũng hiện để chọn. Trả về số bản tìm thấy;
// chọn một bản thì path và version được ghi, không chọn (chạm ra ngoài, lùi, HOME) thì path rỗng.
static int update_pick(char *path, size_t path_size, char *version, size_t version_size) {
    static char names[UPDATE_MAX][160], versions[UPDATE_MAX][80];
    int n = 0;
    path[0] = 0;
    DIR *d = opendir(SD_MOUNT_POINT);
    for (struct dirent *e; d != NULL && n < UPDATE_MAX && (e = readdir(d)) != NULL;) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot == NULL || strcasecmp(dot, ".bin") != 0 || e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(names[0])) continue;
        snprintf(path, path_size, SD_MOUNT_POINT "/%.159s", e->d_name);
        if (update_check(path, versions[n], sizeof(versions[n]))) strcpy(names[n++], e->d_name);
    }
    if (d != NULL) closedir(d);
    path[0] = 0;
    if (n == 0) return 0;
    const int h = POP_HEAD_H + n * UPDATE_ROW_H + 16, w = W - 40, x = 20, top = (H - h) / 2;
    round_box(x - 4, top - 4, w + 8, h + 8, 16, 2, WHITE, KEEP);
    gfx_text(hl->front_fb, x + 24, top + S(22), 30, "Chọn bản firmware", w - 48);
    fill(x + 24, top + S(72), w - 48, 2, BLACK);
    for (int k = 0; k < n; ++k) {
        const int y = top + POP_HEAD_H + k * UPDATE_ROW_H;
        gfx_text(hl->front_fb, x + 28, y + S(8), 30, names[k], w - 56);
        gfx_text(hl->front_fb, x + 28, y + S(52), 22, versions[k], w - 56);
        if (k + 1 < n) fill(x + 24, y + UPDATE_ROW_H - 1, w - 48, 1, BLACK);
    }
    refresh("update pick", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "update: %d firmware files on the card", n);
    for (;;) {
        const int in = list_input(top + POP_HEAD_H, UPDATE_ROW_H);
        if (in == IN_HOME || in == IN_BACK) return n;
        if (in != IN_TAP) continue;
        const int k = tap_y >= top + POP_HEAD_H ? (tap_y - top - POP_HEAD_H) / UPDATE_ROW_H : -1;
        if (tap_x >= x && tap_x < x + w && k >= 0 && k < n) {
            snprintf(path, path_size, SD_MOUNT_POINT "/%s", names[k]);
            snprintf(version, version_size, "%s", versions[k]);
            ESP_LOGI(TAG, "update: picked %s", names[k]);
        }
        return n;  // chạm ra ngoài hộp = đóng
    }
}

// --- Bàn phím trên màn hình: 5 hàng như CrossPoint (số, ba hàng chữ, hàng chức năng); "?123" đổi sang bảng ký hiệu.

#define KEY_W 68
#define KEY_H 84
#define KB_TOP (H - 60 - 5 * KEY_H)
#define KB_SIDE 102  // bề rộng phím Aa; phím Xoá chiếm phần còn lại bên phải
#define KB_FIELD_Y 300
enum { KB_SHIFT = 1, KB_SYM = 2, KB_DEL = 8, KB_OK = '\n' };

static const char *const kb_rows[2][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"},
    {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "~`"},
};

static int kb_row_x(int sym, int row) { return row == 3 ? KB_SIDE : (W - (int)strlen(kb_rows[sym][row]) * KEY_W) / 2; }

static void kb_key(int x, int y, int w, const char *label, bool heavy) {
    round_box(x + 2, y + 2, w - 4, KEY_H - 4, 10, heavy ? 4 : 2, KEEP, KEEP);
    text_center(x + w / 2, text_mid(y, KEY_H, 34), 34, label, w - 8);
}

static void kb_draw(const char *title, const char *value, int max, int sym, bool shift) {
    char line[NET_PASSWORD_MAX + 8];
    plain_frame(title, "OK để xác nhận  ·  HOME để huỷ");
    // Ô nhập: chữ dài quá thì hiện phần cuối.
    round_box(32, KB_FIELD_Y, W - 64, 80, 12, 2, KEEP, KEEP);
    const char *shown = value;
    do {
        snprintf(line, sizeof(line), "%s_", shown);
    } while (gfx_width(34, line) > W - 100 && *shown++);
    gfx_text(hl->front_fb, 48, text_mid(KB_FIELD_Y, 80, 34), 34, line, W - 96);
    snprintf(line, sizeof(line), "%d/%d", (int)strlen(value), max);
    gfx_text(hl->front_fb, 32, KB_FIELD_Y + 92, 22, line, 200);
    for (int row = 0; row < 4; ++row) {
        const char *keys = kb_rows[sym][row];
        for (int i = 0; keys[i]; ++i) {
            const char label[2] = {shift && !sym && keys[i] >= 'a' && keys[i] <= 'z' ? (char)(keys[i] - 32) : keys[i], 0};
            kb_key(kb_row_x(sym, row) + i * KEY_W, KB_TOP + row * KEY_H, KEY_W, label, false);
        }
    }
    if (!sym) kb_key(0, KB_TOP + 3 * KEY_H, KB_SIDE, "Aa", shift);
    kb_key(KB_SIDE + 7 * KEY_W, KB_TOP + 3 * KEY_H, W - KB_SIDE - 7 * KEY_W, "Xoá", false);
    kb_key(0, KB_TOP + 4 * KEY_H, 170, sym ? "abc" : "?123", false);
    kb_key(170, KB_TOP + 4 * KEY_H, 344, "dấu cách", false);
    kb_key(514, KB_TOP + 4 * KEY_H, W - 514, "OK", false);
}

// Phím tại chỗ vừa chạm: ký tự, hoặc KB_SHIFT, KB_SYM, KB_DEL, KB_OK; 0 = không trúng phím nào.
static int kb_hit(int sym, bool shift) {
    if (tap_y < KB_TOP || tap_y >= KB_TOP + 5 * KEY_H) return 0;
    const int row = (tap_y - KB_TOP) / KEY_H;
    if (row == 4) return tap_x < 170 ? KB_SYM : tap_x < 514 ? ' ' : KB_OK;
    if (row == 3 && tap_x < KB_SIDE) return sym ? 0 : KB_SHIFT;
    if (row == 3 && tap_x >= KB_SIDE + 7 * KEY_W) return KB_DEL;
    const char *keys = kb_rows[sym][row];
    const int x0 = kb_row_x(sym, row), i = (tap_x - x0) / KEY_W;
    if (tap_x < x0 || i >= (int)strlen(keys)) return 0;
    return shift && !sym && keys[i] >= 'a' && keys[i] <= 'z' ? keys[i] - 32 : keys[i];
}

// Nhập một dòng chữ (tối đa max ký tự, out phải chứa được max + 1). true = bấm OK, false = huỷ.
// Từ cổng log: gõ thẳng ký tự, Enter = OK, ESC = huỷ. Không ghi nội dung vào log (mật khẩu).
static bool keyboard(const char *title, char *out, int max) {
    int sym = 0, len = 0;
    bool shift = false;
    out[0] = 0;
    kb_draw(title, out, max, sym, shift);
    refresh("keyboard", page_waveform(), MODE_GC16, true);
    for (;;) {
        const int in = modal_input();
        int key = 0;
        if (in == IN_HOME || in == IN_BACK || in == 27) return false;
        if (in == IN_TAP) {
            key = kb_hit(sym, shift);
        } else if (in == '\r' || in == '\n') {
            key = KB_OK;
        } else if (in == 127) {
            key = KB_DEL;
        } else if (in >= 32 && in < 127) {
            key = in;
        }
        if (key == 0) continue;
        if (key == KB_OK) {
            ESP_LOGI(TAG, "keyboard: %d characters entered", len);
            return true;
        }
        if (key == KB_SHIFT) {
            shift = !shift;
        } else if (key == KB_SYM) {
            sym = !sym;
        } else if (key == KB_DEL) {
            if (len > 0) out[--len] = 0;
        } else if (len < max) {
            out[len++] = (char)key;
            out[len] = 0;
        }
        kb_draw(title, out, max, sym, shift);
        refresh("key", my_waveform_fast_du(), MODE_DU, false);
    }
}

// --- Danh sách mạng Wi-Fi

#define WIFI_ROW_H S(96)
#define WIFI_ROWS ((H - S(100) - LIST_TOP) / WIFI_ROW_H)
#define WIFI_MAX 30
static net_ap_t wifi_list[WIFI_MAX];
static int wifi_count;

static bool wifi_saved(const char *ssid) {
    char password[NET_PASSWORD_MAX + 1];
    return net_saved_get(ssid, password, sizeof(password));
}

static void wifi_scan(void) {
    transfer_notice("Mạng Wi-Fi", "Đang quét mạng…", "", "");
    wifi_count = net_scan(wifi_list, WIFI_MAX);
    // Mạng đã lưu lên đầu; trong mỗi nhóm giữ thứ tự sóng mạnh trước.
    for (int i = 0, n = 0; i < wifi_count; ++i) {
        if (!wifi_saved(wifi_list[i].ssid)) continue;
        const net_ap_t ap = wifi_list[i];
        memmove(&wifi_list[n + 1], &wifi_list[n], (size_t)(i - n) * sizeof(ap));
        wifi_list[n++] = ap;
    }
}

// Bốn vạch sóng: >= -50 dBm đủ bốn vạch, >= -60 ba, >= -70 hai, yếu hơn một.
static void signal_bars(int x, int y, int rssi) {
    const int level = rssi >= -50 ? 4 : rssi >= -60 ? 3 : rssi >= -70 ? 2 : 1;
    for (int i = 0; i < 4; ++i) {
        const int h = 10 + i * 8;
        if (i < level) {
            fill(x + i * 12, y + 34 - h, 8, h, BLACK);
        } else {
            frame(x + i * 12, y + 34 - h, 8, h, 1);
        }
    }
}

static void show_wifi_list(int page) {
    char line[80], mac[20];
    const int total = wifi_count + 2;  // thêm hai dòng "Quét lại" và "Thêm mạng ẩn…"
    snprintf(line, sizeof(line), T("Mạng Wi-Fi  (%d/%d)"), page + 1, (total + WIFI_ROWS - 1) / WIFI_ROWS);
    plain_frame(line, "+ đã lưu  ·  * có mật khẩu  ·  ‹ để quay lại");
    for (int r = 0; r < WIFI_ROWS && page * WIFI_ROWS + r < total; ++r) {
        const int i = page * WIFI_ROWS + r, y = LIST_TOP + r * WIFI_ROW_H;
        if (i < wifi_count) {
            gfx_text(hl->front_fb, 32, y + S(30), 32, wifi_list[i].ssid, W - 64 - 150);
            snprintf(line, sizeof(line), "%s%s", wifi_saved(wifi_list[i].ssid) ? "+" : "", wifi_list[i].secure ? "*" : "");
            gfx_text(hl->front_fb, W - 150, y + S(30), 32, line, 60);
            signal_bars(W - 32 - 44, y + (WIFI_ROW_H - 34) / 2, wifi_list[i].rssi);
        } else {
            gfx_text(hl->front_fb, 32, y + S(30), 32, i == wifi_count ? "Quét lại" : "Thêm mạng ẩn…", W - 64);
        }
        fill(32, y + WIFI_ROW_H - 1, W - 64, 1, BLACK);
    }
    net_mac(mac, sizeof(mac));
    snprintf(line, sizeof(line), T("Địa chỉ MAC của máy: %s"), mac);
    gfx_text(hl->front_fb, 32, H - S(84), 22, line, W - 64);
    refresh("wifi list", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "transfer: wifi list page %d, %d networks", page + 1, wifi_count);
}

// Nối vào một mạng, có màn hình chờ. quiet = không báo lỗi (lúc tự nối mạng đã lưu).
static bool transfer_join(const char *ssid, const char *password, int timeout_ms, bool quiet) {
    transfer_notice("Mạng Wi-Fi", "Đang kết nối…", ssid, "");
    const net_result_t result = net_join(ssid, password, timeout_ms);
    if (result == NET_OK || quiet) return result == NET_OK;
    transfer_alert("Mạng Wi-Fi", "Không kết nối được",
                   result == NET_NOT_FOUND ? "Không tìm thấy mạng." : result == NET_TIMEOUT ? "Hết thời gian chờ." : "Mạng từ chối, thường do sai mật khẩu.");
    return false;
}

// Chọn và vào một mạng Wi-Fi. true = đã vào mạng (tên trong ssid); false = người dùng quay lại.
static bool transfer_wifi(char *ssid) {
    char password[NET_PASSWORD_MAX + 1];
    if (!net_start()) {
        transfer_alert("Mạng Wi-Fi", "Không bật được Wi-Fi", "");
        return false;
    }
    wifi_scan();
    // Như CrossPoint: thấy mạng đã lưu thì tự vào, chờ tối đa 7 giây mỗi mạng.
    for (int s = 0; s < net_saved_count(); ++s) {
        for (int i = 0; i < wifi_count; ++i) {
            if (strcmp(net_saved_ssid(s), wifi_list[i].ssid) != 0) continue;
            strcpy(ssid, wifi_list[i].ssid);
            net_saved_get(ssid, password, sizeof(password));
            if (transfer_join(ssid, password, 7000, true)) return true;
        }
    }
    for (int page = 0;;) {
        if (go_home) return false;
        show_wifi_list(page);
        const int total = wifi_count + 2, pages = (total + WIFI_ROWS - 1) / WIFI_ROWS;
        int item = -1;
        while (item < 0) {
            const int in = list_input(LIST_TOP, WIFI_ROW_H);
            if (in == IN_HOME || in == IN_BACK) return false;
            if ((in == IN_NEXT && page + 1 < pages) || (in == IN_PREV && page > 0)) {
                page += in == IN_NEXT ? 1 : -1;
                break;
            }
            if (in == IN_TAP && tap_y >= LIST_TOP && page * WIFI_ROWS + (tap_y - LIST_TOP) / WIFI_ROW_H < total) {
                item = page * WIFI_ROWS + (tap_y - LIST_TOP) / WIFI_ROW_H;
            }
        }
        if (item < 0) continue;
        if (item == wifi_count) {
            wifi_scan();
            page = 0;
            continue;
        }
        bool saved = false;
        password[0] = 0;
        if (item == wifi_count + 1) {
            if (!keyboard("Tên mạng ẩn (SSID)", ssid, NET_SSID_MAX) || ssid[0] == 0) continue;
            if (!keyboard("Mật khẩu (nếu có)", password, NET_PASSWORD_MAX)) continue;
        } else {
            char title[80];
            strcpy(ssid, wifi_list[item].ssid);
            saved = net_saved_get(ssid, password, sizeof(password));
            snprintf(title, sizeof(title), T("Mật khẩu của %s"), ssid);
            if (!saved && wifi_list[item].secure && !keyboard(title, password, NET_PASSWORD_MAX)) continue;
        }
        if (transfer_join(ssid, password, 15000, false)) {
            if (!saved && password[0] && transfer_ask("Mạng Wi-Fi", "Đã kết nối!", ssid, "Lưu mật khẩu cho lần sau?")) {
                net_saved_put(ssid, password);
            }
            return true;
        }
        if (saved && transfer_ask("Mạng Wi-Fi", "Không kết nối được bằng mật khẩu đã lưu", ssid, "Quên mật khẩu của mạng này?")) {
            net_saved_forget(ssid);
        }
    }
}

// --- Màn hình khi máy chủ đang chạy: địa chỉ và mã QR

static int qr_x, qr_y, qr_size;

static void qr_paint(esp_qrcode_handle_t qr) {
    const int n = esp_qrcode_get_size(qr), scale = qr_size / n, x0 = qr_x + (qr_size - n * scale) / 2;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (esp_qrcode_get_module(qr, x, y)) fill(x0 + x * scale, qr_y + y * scale, scale, scale, BLACK);
        }
    }
}

// Mã QR nằm giữa chiều ngang, cạnh tối đa size điểm ảnh, mép trên ở y.
static void qr_draw(const char *content, int y, int size) {
    esp_qrcode_config_t config = ESP_QRCODE_CONFIG_DEFAULT();
    config.display_func = qr_paint;
    qr_x = (W - size) / 2;
    qr_y = y;
    qr_size = size;
    esp_qrcode_generate(&config, content);
}

// Một dòng chữ căn giữa màn hình tại *y, rồi dời *y xuống dưới dòng đó.
static void center_line(int *y, int px, const char *s) {
    text_center(W / 2, *y, px, s, W - 64);
    *y += S(px) * 13 / 10;
}

// ssid rỗng = máy đang tự phát Wi-Fi. Ở lại màn hình này tới khi bấm HOME.
static void transfer_server(const char *ssid) {
    char ip[20], url[48], line[120];
    net_ip(ip, sizeof(ip));
    snprintf(url, sizeof(url), "http://%s/", ip);
    plain_frame("Chuyển file", "Đang chạy  ·  HOME để dừng và quay lại");
    // Các dòng xếp nối nhau từ trên xuống; cỡ giao diện Lớn thì mã QR nhỏ lại cho vừa màn hình.
    const bool large = set_ui_size > 115;
    int y = LIST_TOP + 8;
    if (ssid[0] == 0) {
        const int qr = large ? 250 : 300;
        center_line(&y, 26, "1. Nối điện thoại hoặc máy tính vào Wi-Fi");
        center_line(&y, 40, NET_HOTSPOT_SSID);
        qr_draw("WIFI:T:nopass;S:" NET_HOTSPOT_SSID ";;", y + 8, qr);
        y += qr + 24;
        center_line(&y, 26, "2. Mở trình duyệt, vào địa chỉ");
        center_line(&y, 38, url);
        center_line(&y, 24, "hoặc http://" NET_HOSTNAME ".local/");
        qr_draw(url, y + 8, qr);
        y += qr + 20;
        center_line(&y, 24, "Mã trên: vào mạng. Mã dưới: mở trang.");
    } else {
        const int qr = large ? 360 : 420;
        snprintf(line, sizeof(line), T("Đã vào mạng: %s"), ssid);
        center_line(&y, 28, line);
        y = text_wrap(32, y + 12, 26, "Trên điện thoại hoặc máy tính đang dùng cùng mạng Wi-Fi này, mở trình duyệt và vào địa chỉ:", W - 64, 3);
        y += 12;
        center_line(&y, 42, url);
        center_line(&y, 26, "hoặc http://" NET_HOSTNAME ".local/");
        qr_draw(url, y + 16, qr);
        y += qr + 32;
        center_line(&y, 24, "Quét mã QR bằng điện thoại để mở trang.");
    }
    refresh("transfer server", page_waveform(), MODE_GC16, true);
    ESP_LOGI(TAG, "transfer: serving at %s (%s)", url, ssid[0] ? "joined a network" : "hotspot");
    for (int in = 0; in != IN_HOME && in != IN_BACK;) in = list_input(0, 1);
}

// Ổ đĩa USB: thẻ nhớ giao hẳn cho máy tính tới khi máy tính bấm Eject hoặc người dùng bấm HOME.
// Trong lúc này cổng USB không còn là cổng log, nên không điều khiển được qua cổng log.
static void transfer_usb(void) {
    transfer_notice("Chuyển file", "Đang bật ổ đĩa USB…", "", "");
    if (!usb_drive_start()) {
        transfer_alert("Chuyển file", "Không bật được ổ đĩa USB", "Kiểm tra thẻ nhớ rồi thử lại.");
        return;
    }
    plain_frame("Chuyển file", "HOME để ngắt và quay lại");
    int y = text_wrap(32, LIST_TOP + 60, 34, "Ổ đĩa USB đang bật", W - 64, 2);
    y = text_wrap(32, y + 20, 26, "Cắm cáp USB vào máy tính. Thẻ nhớ của máy hiện thành một ổ đĩa; chép sách vào thư mục books.", W - 64, 4);
    y = text_wrap(32, y + 20, 26, "Chép xong, bấm Eject (ngắt an toàn) ổ đĩa trên máy tính: máy sẽ tự quay lại. Hoặc bấm HOME sau khi đã Eject.", W - 64,
                  5);
    text_wrap(32, y + 20, 24, "Trong lúc này máy dừng đọc sách và không dùng thẻ nhớ.", W - 64, 3);
    refresh("usb drive", page_waveform(), MODE_GC16, true);
    for (char touch = 0; !usb_drive_ejected() && touch != 'H' && touch != 'R' && !ai_poll(); touch = touch_poll()) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        battery_poll(true);  // cắm cáp là bắt đầu sạc: tia sét hiện lên
    }
    transfer_notice("Chuyển file", "Đang ngắt ổ đĩa USB…", "", "");
    usb_drive_stop();
}

#define MODE_ROW_H S(150)
#define MODE_COUNT 3

static void transfer_modal(void) {
    static const char *const names[MODE_COUNT] = {"Vào mạng Wi-Fi", "Tạo điểm phát Wi-Fi", "Kết nối USB"};
    static const char *const notes[MODE_COUNT] = {"Máy vào Wi-Fi nhà; chép file từ máy khác cùng mạng.",
                                                  "Máy tự phát Wi-Fi; nối thẳng điện thoại hay máy tính vào.",
                                                  "Cắm cáp vào máy tính; thẻ nhớ hiện thành ổ đĩa."};
    for (;;) {
        if (go_home) return;
        plain_frame("Chuyển file", "Chạm một dòng để chọn  ·  ‹ để quay lại");
        for (int i = 0; i < MODE_COUNT; ++i) {
            const int y = LIST_TOP + i * MODE_ROW_H;
            gfx_text(hl->front_fb, 32, y + S(22), 34, names[i], W - 110);
            text_wrap(32, y + S(74), 22, notes[i], W - 110, 2);
            gfx_text(hl->front_fb, W - 50, y + S(50), 32, "›", 20);
            fill(32, y + MODE_ROW_H - 1, W - 64, 1, BLACK);
        }
        refresh("transfer", page_waveform(), MODE_GC16, true);
        ESP_LOGI(TAG, "transfer: mode picker shown");
        int row = -1;
        while (row < 0 || row >= MODE_COUNT) {
            const int in = list_input(LIST_TOP, MODE_ROW_H);
            if (in == IN_HOME || in == IN_BACK) return;
            if (in == IN_TAP && tap_y >= LIST_TOP) row = (tap_y - LIST_TOP) / MODE_ROW_H;
        }
        if (row == 2) {
            transfer_usb();
            return;
        }
        char ssid[NET_SSID_MAX + 1] = "";
        bool up;
        if (row == 0) {
            up = transfer_wifi(ssid);
        } else {
            transfer_notice("Chuyển file", "Đang bật điểm phát Wi-Fi…", "", "");
            up = net_start() && net_hotspot();
            if (!up) transfer_alert("Chuyển file", "Không bật được điểm phát Wi-Fi", "");
        }
        if (up && !net_server_start()) {
            transfer_alert("Chuyển file", "Không chạy được máy chủ web", "");
            up = false;
        }
        if (up) transfer_server(ssid);
        net_stop();
        if (up) return;
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "RO-m4p M1 panel + touch test, reset reason %d", (int)esp_reset_reason());
    ESP_LOGI(TAG, "PSRAM free %u KB, internal free %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    static char crash_line[200];  // tóm tắt lần crash trước, ghi vào thẻ nhớ sau khi gắn thẻ
    if (esp_core_dump_image_check() == ESP_OK) {
        esp_core_dump_summary_t *dump = malloc(sizeof(*dump));
        if (dump != NULL && esp_core_dump_get_summary(dump) == ESP_OK) {
            snprintf(crash_line, sizeof(crash_line), "task %s pc=0x%08x ra=0x%08x sp=0x%08x cause=0x%x tval=0x%08x elf=%.16s",
                     dump->exc_task, (unsigned)dump->exc_pc, (unsigned)dump->ex_info.ra, (unsigned)dump->ex_info.sp,
                     (unsigned)dump->ex_info.mcause, (unsigned)dump->ex_info.mtval, (const char *)dump->app_elf_sha256);
        } else {
            snprintf(crash_line, sizeof(crash_line), "summary unreadable");
        }
        free(dump);
        ESP_LOGW(TAG, "core dump: previous crash: %s; erasing it", crash_line);
        esp_core_dump_image_erase();
    } else {
        ESP_LOGI(TAG, "core dump: none stored");
    }

    gpio_set_direction(BOOT_BUTTON_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BOOT_BUTTON_GPIO, GPIO_PULLUP_ONLY);

    // Hãng: bus I2C, bộ mở rộng IO, nguồn, bus panel, bật thử rồi tắt TPS65185.
    if (!EpdPanel_Init()) {
        ESP_LOGE(TAG, "panel init FAILED (ioexp=%d tps=%d); nothing will be drawn", epd_board_adapter_ioexp_ok(),
                 epd_board_adapter_tps_ok());
    }
    hl = EpdPanel_GetHighlevelState();
    const bool panel_ok = EpdPanel_IsReady();

    const int vcom = read_vcom_mv();
    base_vcom_mv = vcom ? vcom : VCOM_DEFAULT_MV;
    ESP_LOGI(TAG, "vcom: %d mV (%s)", base_vcom_mv, vcom ? "from panel calibration record" : "medium level, record not read");
    epd_set_vcom(base_vcom_mv);

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_err = nvs_flash_init();
    }
    clean_every_load();
    settings_load();
    lang_set(set_lang);
    gfx_ui(set_ui_size, FONT_UI);
    for (int i = 0; i < SET_COUNT; ++i) {
        if (settings[i].key) ESP_LOGI(TAG, "setting %s = %d", settings[i].key, *settings[i].value);
    }
    page_wf_build();
    ESP_LOGI(TAG, "nvs: %s, clean every %d pages (0 = off), page waveform: %d phases%s", esp_err_to_name(nvs_err),
             clean_every, phases_of(page_waveform(), MODE_GC16), page_phases.luts ? "" : " (FALLBACK to full GC16)");

    touch_init();
    light_init();
    battery_read();
    // Mở lại cuốn đọc lần trước. Chưa có thì vào Thư viện; thẻ không có sách thì mở văn bản mẫu nhúng sẵn.
    int page = 0;
    char path[sizeof(book_path)] = "";
    if (sd_mount()) {
        sd_list(SD_MOUNT_POINT);
        if (crash_line[0]) {
            mkdir(DATA_DIR, 0775);
            FILE *f = fopen(DATA_DIR "/crash.txt", "a");
            if (f != NULL) {
                fprintf(f, "%s\n", crash_line);
                fclose(f);
            }
        }
        card_prepare();
        library_scan();
        nvs_handle_t nvs;
        if (nvs_open("ro", NVS_READONLY, &nvs) == ESP_OK) {
            size_t len = sizeof(path);
            if (nvs_get_str(nvs, "book", path, &len) != ESP_OK) path[0] = 0;
            len = sizeof(ui_font_name);
            if (nvs_get_str(nvs, "ui_font", ui_font_name, &len) != ESP_OK) ui_font_name[0] = 0;
            len = sizeof(read_font_name);
            if (nvs_get_str(nvs, "read_font", read_font_name, &len) != ESP_OK) read_font_name[0] = 0;
            nvs_close(nvs);
        }
        fonts_scan();
        font_apply(false);
        font_apply(true);
        if (path[0] && strcmp(path, SAMPLE) != 0) page = open_book(path);
    }
    if (page == 0 && lib_count == 0) page = open_book(SAMPLE);
    ESP_LOGI(TAG, "keys: Vol+/PREV = previous page, Vol-/NEXT = next page, HOME = library / back, "
                  "tap left / middle / right third = previous / contents / next, AI short = menu when reading / back elsewhere, "
                  "AI hold = light,hold POWER 3 s = off, hold Vol+ and Vol- 3 s = crash test");

    int pattern = 1;
    const bool resumed = resume_take();  // lần trước máy tắt nguồn trong lúc ngủ: vào lại màn hình trước khi ngủ
    if (panel_ok && resumed) {
        screen_redraw(page);
    } else if (panel_ok && page > 0) {
        show_page(page, true);
    } else if (panel_ok && lib_count > 0) {
        show_home();
    } else if (panel_ok) {
        show_pattern(pattern);
    }
    if (page == 0) page = 1;

    btn_t k_up = {.name = "Vol+"};
    btn_t k_down = {.name = "Vol-"};
    btn_t k_power = {.name = "POWER", .long_ms = BOARD_POWER_LONG_PRESS_MS};
    int both_vol_ms = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        battery_poll(panel_ok && screen != SCR_READ);  // trang sách không có dòng tiêu đề
        // Sách mới mở: dàn tiếp các trang còn lại trong lúc rảnh.
        if (screen == SCR_READ && book_path[0]) reader_paginate(30);

        // Điều khiển từ máy tính qua cổng log: b = đo các waveform, g = thử lưu ảnh, + / - = đổi hình thử,
        // n / p = trang sau / trước, c = đổi số trang giữa hai lần làm sạch, h = phím HOME,
        // m = chạm giữa màn hình, 0..9 = chạm mục thứ mấy của màn hình đang hiện, S = mở Cài đặt.
        const int ch = fgetc(stdin);
        if (panel_ok && ch == 'b') benchmark();
        if (panel_ok && ch == 'g') ghost_test();
        if (panel_ok && (ch == '+' || ch == '-')) {
            pattern = (pattern + (ch == '+' ? 1 : PATTERN_COUNT - 1)) % PATTERN_COUNT;
            show_pattern(pattern);
        }
        if (ch == 's' && sd_mount()) sd_list(SD_MOUNT_POINT);  // s = gắn thẻ nhớ (nếu chưa) và liệt kê
        if (ch == 'Z') {
            // Z = ghi màn hình đang hiện rồi khởi động lại, như khi máy tắt nguồn trong lúc ngủ (để thử).
            resume_save();
            reader_close();
            zip_close();
            sd_unmount();
            esp_restart();
        }
        int turn = ch == 'n' ? 1 : ch == 'p' ? -1 : 0;
        bool cycle_clean = ch == 'c';
        bool home = ch == 'h';
        bool go_back = ch == 'B';  // lùi một cấp: vuốt sang phải, hoặc chạm nút quay lại
        go_home = false;
        bool sleep_now = ch == 'z';  // z = ngủ ngay (để thử)
        // "=N." = tới trang N của cuốn đang đọc (để thử, và để trả lại trang sau khi thử).
        static int goto_page = -1;
        if (ch == '=') {
            goto_page = 0;
        } else if (goto_page >= 0 && ch >= '0' && ch <= '9') {
            goto_page = goto_page * 10 + (ch - '0');
            continue;
        } else if (goto_page >= 0 && ch == '.') {
            if (panel_ok && screen == SCR_READ && book_path[0] && reader_has_page(goto_page - 1)) {
                page = goto_page;
                show_page(page, false);
            }
            goto_page = -1;
        }
        bool tap = ch == 'm' || (ch >= '0' && ch <= '9');
        if (ch == 'm') {
            tap_x = W / 2;
            tap_y = H / 2;
        } else if (tap) {
            // Chạm giả: mục thứ k của màn hình đang hiện. Màn hình chính: 0 = cuốn lớn, 1-4 = cuốn nhỏ, 5-8 = bốn nút.
            const int k = ch - '0';
            tap_x = W * 3 / 4;
            tap_y = LIST_TOP + k * MENU_ROW_H + 10;
            if (screen == SCR_TOC) tap_y = LIST_TOP + k * TOC_ROW_H + 10;
            if (screen == SCR_LIBRARY) tap_y = LIST_TOP + k * LIB_ROW_H + 10;
            if (screen == SCR_FILES) tap_y = LIST_TOP + k * FILE_ROW_H + 10;
            if (screen == SCR_SETTINGS) {
                tap_y = settings_cat < 0 ? LIST_TOP + k * CAT_ROW_H + 10 : settings_nth(k) >= 0 ? settings_row_y(settings_nth(k)) + 10 : 0;
            }
            if (screen == SCR_POPUP) {
                tap_x = W / 2;
                tap_y = popup_y + POP_HEAD_H + k * POP_ROW_H + 10;
            }
            if (screen == SCR_HOME) {
                // 9 = cuốn ưa thích đầu tiên.
                tap_x = k == 0 ? 100 : k <= 4 ? 32 + (k - 1) * HOME_TILE_STEP + 60 : k == 9 ? 100 : (k - 5) * (W / 4) + W / 8;
                tap_y = k == 0 ? HOME_BIG_Y + 50 : k <= 4 ? HOME_SMALL_Y + 50 : k == 9 ? HOME_FAV_Y + 50 : HOME_BAR_Y + 60;
            }
        }
        bool open_settings = ch == 'S' && screen != SCR_SETTINGS && screen != SCR_POPUP;

        // Nút AI bấm ngắn (a từ cổng log): đang đọc thì mở menu, ở màn hình khác thì lùi một cấp. A = giữ nút AI.
        if (ch == 'A') {
            light_on = !light_on;
            light_set(light_on);
        }
        bool ai_menu = false;
        if (ai_poll() || ch == 'a') {
            if (screen == SCR_READ) {
                ai_menu = true;
            } else {
                go_back = true;
            }
        }
        if (cycle_clean && panel_ok && screen == SCR_READ) {
            clean_every_cycle();
            show_page(page, true);
        }

        uint8_t in[2];
        if (!epd_board_adapter_ioexp_read_inputs(in)) continue;
        const bool up = !(in[1] & P1_VOL_UP), down = !(in[1] & P1_VOL_DOWN);
        both_vol_ms = (up && down) ? both_vol_ms + POLL_MS : 0;
        if (both_vol_ms >= 3000) {
            ESP_LOGW(TAG, "crash test: aborting on purpose");
            abort();
        }
        const key_event_t e_up = key_update(&k_up, up && !down);
        const key_event_t e_down = key_update(&k_down, down && !up);
        // Vol+ = trang trước, Vol− = trang sau (PLAN mục 7.2), trừ khi Cài đặt đảo lại.
        if (e_up == KEY_SHORT) turn = set_swap_vol ? 1 : -1;
        if (e_down == KEY_SHORT) turn = set_swap_vol ? -1 : 1;
        const key_event_t power = key_update(&k_power, !(in[1] & P1_POWER));
        // Phím nguồn luôn là phím ngủ / thức: bấm một lần để ngủ, bấm lần nữa để thức.
        if (power != KEY_NONE) sleep_now = true;

        const char touch = panel_ok ? touch_poll() : 0;
        // Tự ngủ khi không có thao tác nào trong set_sleep_after phút.
        static int64_t last_input_us;
        if (ch > 0 || gpio_get_level(BOOT_BUTTON_GPIO) == 0 || up || down || !(in[1] & P1_POWER) || touch) last_input_us = esp_timer_get_time();
        if (set_sleep_after > 0 && esp_timer_get_time() - last_input_us > (int64_t)set_sleep_after * 60 * 1000000) sleep_now = true;
        if (sleep_now && panel_ok) {
            // Ngủ: hiện màn hình ngủ, tắt đèn, chỉ còn chờ phím nguồn (cảm ứng không đánh thức; Vol và AI chỉ đánh
            // thức khi Cài đặt chọn "Phím bất kỳ").
            // Bấm phím nguồn lần nữa là hiện lại ngay. Ngủ quá set_sleep_off phút thì tắt nguồn hẳn để giữ pin;
            // khi đó bấm phím nguồn là máy khởi động lại và mở đúng trang đang đọc.
            ESP_LOGI(TAG, "sleep: %s", power != KEY_NONE ? "POWER pressed" : ch == 'z' ? "test command" : "idle");
            show_sleep();
            light_set(false);
            const int64_t slept_at = esp_timer_get_time();
            bool wake = false;
            for (bool released = false, down_seen = false; !wake;) {
                if (esp_timer_get_time() - slept_at >= (int64_t)set_sleep_off * 60 * 1000000) break;
                vTaskDelay(pdMS_TO_TICKS(50));
                uint8_t keys[2] = {0xFF, 0xFF};
                epd_board_adapter_ioexp_read_inputs(keys);
                const bool pressed = !(keys[1] & P1_POWER);
                if (!pressed && down_seen) wake = true;  // thức lúc nhả phím, để lần bấm này không bị tính là lệnh ngủ
                if (!pressed) released = true;
                if (pressed && released) down_seen = true;
                if (set_sleep_wake && (!(keys[1] & P1_VOL_UP) || !(keys[1] & P1_VOL_DOWN) || gpio_get_level(BOOT_BUTTON_GPIO) == 0)) {
                    // Chờ nhả phím rồi mới thức, để lần bấm này không lật trang hay bật tắt đèn.
                    do {
                        vTaskDelay(pdMS_TO_TICKS(50));
                        keys[1] = 0xFF;
                        epd_board_adapter_ioexp_read_inputs(keys);
                    } while (!(keys[1] & P1_VOL_UP) || !(keys[1] & P1_VOL_DOWN) || gpio_get_level(BOOT_BUTTON_GPIO) == 0);
                    wake = true;
                }
                if (fgetc(stdin) == 'z') wake = true;  // z từ cổng log = thức (để thử)
            }
            k_power.held_ms = 0;
            k_power.long_fired = false;
            if (!wake) {
                ESP_LOGI(TAG, "sleep: powering off after %d minutes", set_sleep_off);
                resume_save();
                char reopen[sizeof(book_path)];
                strcpy(reopen, book_path);
                reader_close();
                zip_close();
                book_path[0] = 0;
                sd_unmount();
                epd_board_adapter_pwr_key_pulse_train();
                // Còn chạy tới đây là nguồn chưa cắt được: gắn lại thẻ, mở lại sách và coi như vừa thức.
                ESP_LOGW(TAG, "still powered after the power-off pulses");
                const bool card = sd_mount();
                if (reopen[0] && (card || strcmp(reopen, SAMPLE) == 0)) {
                    const int opened = open_book(reopen);
                    if (opened > 0) page = opened;
                }
            }
            if (light_on) light_set(true);
            last_input_us = esp_timer_get_time();
            ESP_LOGI(TAG, "sleep: awake again");
            battery_read();  // pin có thể đã đổi nhiều trong lúc ngủ
            screen_redraw(page);
            continue;
        }
        if (touch == 'H') home = true;
        if (touch == 'N') turn = 1;
        if (touch == 'P') turn = -1;
        if (touch == 'T') tap = true;
        // Vuốt sang trái hoặc lên = trang sau (PLAN mục 7.2). Trang sách nằm ngang thì trái và lên tính theo trang.
        const int orient = screen == SCR_READ && book_path[0] ? set_orient : GFX_PORTRAIT;
        const char *const fwd = orient == GFX_LANDSCAPE ? "UR" : orient == GFX_LANDSCAPE_FLIP ? "DL" : "LU";
        if (touch == 'L' || touch == 'R' || touch == 'U' || touch == 'D') turn = strchr(fwd, touch) ? 1 : -1;
        // Vuốt sang phải = lùi một cấp, trừ trang sách, thư viện và mục lục (ở đó vuốt là đổi trang).
        if (touch == 'R' && (screen == SCR_FILES || screen == SCR_MENU || screen == SCR_SETTINGS || screen == SCR_POPUP)) {
            go_back = true;
            turn = 0;
        }
        if (tap && screen != SCR_READ && screen != SCR_HOME && screen != SCR_POPUP && BACK_ZONE(tap_x, tap_y)) {
            go_back = true;
            tap = false;
        }
        // Phím HOME về thẳng màn hình chính: pop-up đang mở thì đóng, rồi màn Cài đặt tự thoát ở dưới.
        if (home && screen == SCR_POPUP) {
            screen = SCR_SETTINGS;
            popup_menu = false;
        }
        if (!panel_ok) continue;

        if (open_settings) {
            settings_from = screen == SCR_READ || screen == SCR_MENU ? SCR_READ : SCR_HOME;
            show_settings();
            continue;
        }

        // Khi đọc: chạm một lần = trang sau; chạm hai (hoặc ba) lần liền nhau = menu. Lần chạm đầu phải chờ
        // DOUBLE_TAP_MS xem có lần thứ hai không rồi mới lật trang. m từ cổng log = mở menu.
        static int64_t tap_at, menu_at;  // tap_at: lúc có lần chạm đang chờ, 0 = không chờ
        const int64_t now = esp_timer_get_time();
        if (screen != SCR_READ) tap_at = 0;
        if (screen == SCR_READ && book_path[0] && ((tap && tap_at) || ch == 'm' || ai_menu)) {
            tap_at = 0;
            menu_at = now;
            show_menu();
            continue;
        }
        if (tap && screen == SCR_READ) {
            tap = false;
            tap_at = now;
        } else if (tap_at && now - tap_at >= DOUBLE_TAP_MS * 1000) {
            tap_at = 0;
            turn = 1;
        }
        // Lần chạm thứ ba của một lần chạm ba rơi vào lúc menu vừa hiện: bỏ qua.
        if (tap && screen == SCR_MENU && esp_timer_get_time() - menu_at < 700000) tap = false;

        char open_path[600] = "";  // sách cần mở, do màn hình chính hoặc Quản lý file chọn
        screen_t back = SCR_HOME;
        if (screen == SCR_READ) {
            if (home) {
                show_home();
            } else if (turn && page + turn >= 1 && (!book_path[0] || reader_has_page(page + turn - 1))) {
                page += turn;
                show_page(page, false);
            }
        } else if (screen == SCR_HOME) {
            const int tab = tap && tap_y >= HOME_BAR_Y ? tap_x / (W / 4) : -1;
            const int small = 1 + (tap_x - 32) / HOME_TILE_STEP, starred = fav_page * 4 + (tap_x - 32) / HOME_TILE_STEP;
            if (tap && tap_y >= HOME_BIG_Y && tap_y < HOME_BIG_Y + COVER_BIG_H && recent_count > 0) {
                snprintf(open_path, sizeof(open_path), "%s", recent[0]);
            } else if (tap && tap_x >= 32 && tap_y >= HOME_SMALL_Y && tap_y < HOME_FAV_LABEL_Y && small < recent_count) {
                snprintf(open_path, sizeof(open_path), "%s", recent[small]);
            } else if (tap && tap_x >= 32 && tap_y >= HOME_FAV_Y && tap_y < HOME_BAR_Y && starred < fav_count) {
                snprintf(open_path, sizeof(open_path), "%s", fav[starred]);
            } else if (turn && fav_page + turn >= 0 && fav_page + turn < (fav_count + 3) / 4) {
                // Vuốt ở màn hình chính: sang trang khác của hàng Ưa thích.
                fav_page += turn;
                show_home();
            } else if (tab == 0) {
                library_scan();
                lib_page = 0;
                show_library();
            } else if (tab == 1) {
                files_scan();
                files_page = 0;
                show_files();
            } else if (tab == 2) {
                // Chuyển file được ưu tiên: dừng phần đọc sách (đóng cuốn đang mở và file EPUB của nó), xong thì mở lại.
                char reopen[sizeof(book_path)];
                strcpy(reopen, book_path);
                const unsigned before = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
                reader_close();
                zip_close();
                book_path[0] = 0;
                ESP_LOGI(TAG, "transfer: reading stopped, internal heap free %u -> %u bytes", before,
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
                transfer_modal();
                last_input_us = esp_timer_get_time();
                library_scan();  // sách và phông chữ có thể vừa được chép vào
                const int had_ui = set_ui_font, had_read = set_read_font;
                fonts_scan();
                if (had_ui && set_ui_font == 0) font_apply(false);  // file phông đang dùng đã bị xoá
                if (had_read && set_read_font == 0) font_apply(true);
                if (reopen[0]) {
                    const int opened = open_book(reopen);  // 0 nếu cuốn đó vừa bị xoá hay đổi tên
                    if (opened > 0) page = opened;
                }
                show_home();
            } else if (tab == 3) {
                settings_from = SCR_HOME;
                show_settings();
            } else if (home && book_path[0]) {
                // HOME lần nữa: về lại trang sách đang đọc.
                screen = SCR_READ;
                show_page(page, true);
            }
        } else if (screen == SCR_LIBRARY) {
            const int pages = (lib_count + LIB_ROWS - 1) / LIB_ROWS;
            if (turn && lib_page + turn >= 0 && lib_page + turn < pages) {
                lib_page += turn;
                show_library();
            } else if (tap && tap_y >= LIST_TOP && tap_x >= W - 32 - LIB_STAR_W) {
                const int i = lib_page * LIB_ROWS + (tap_y - LIST_TOP) / LIB_ROW_H;
                char path[300];
                if (i < lib_count && (tap_y - LIST_TOP) / LIB_ROW_H < LIB_ROWS) {
                    snprintf(path, sizeof(path), BOOKS_DIR "/%s", lib_name[i]);
                    fav_toggle(path);
                    show_library();
                }
            } else if (tap && tap_y >= LIST_TOP) {
                const int opened = library_open((tap_y - LIST_TOP) / LIB_ROW_H);
                if (opened > 0) {
                    page = opened;
                    screen = SCR_READ;
                    show_page(page, true);
                } else {
                    show_library();
                }
            } else if (home || go_back) {
                show_home();
            }
        } else if (screen == SCR_FILES) {
            const int up = files_in_subdir(), total = files_count + up;
            // Lùi khi đang ở thư mục con = lên thư mục trên (dòng đầu của danh sách).
            const int item = go_back && up ? 0 : tap && tap_y >= LIST_TOP ? files_page * FILE_ROWS + (tap_y - LIST_TOP) / FILE_ROW_H : -1;
            if (turn && files_page + turn >= 0 && files_page + turn < (total + FILE_ROWS - 1) / FILE_ROWS) {
                files_page += turn;
                show_files();
            } else if (item >= 0 && item < total) {
                if (item < up) {
                    *strrchr(files_dir, '/') = 0;
                } else {
                    snprintf(open_path, sizeof(open_path), "%s/%s", files_dir, files[item - up].name);
                }
                if (item < up || files[item - up].dir) {
                    if (open_path[0] && strlen(open_path) < sizeof(files_dir)) strcpy(files_dir, open_path);
                    open_path[0] = 0;
                    files_scan();
                    files_page = 0;
                    show_files();
                }
                back = SCR_FILES;
            } else if (home || go_back) {
                show_home();
            }
        } else if (screen == SCR_TOC) {
            const int pages = (toc_count + TOC_ROWS - 1) / TOC_ROWS;
            const int i = toc_page * TOC_ROWS + (tap_y - LIST_TOP) / TOC_ROW_H;
            if (turn && toc_page + turn >= 0 && toc_page + turn < pages) {
                toc_page += turn;
                show_toc(page);
            } else if (tap && tap_y >= LIST_TOP && tap_y < LIST_TOP + TOC_ROWS * TOC_ROW_H && i < toc_count) {
                page = reader_page_of_offset(toc[i].offset) + 1;
                screen = SCR_READ;
                show_page(page, false);
            } else if (home) {
                show_home();
            } else if (go_back) {
                screen = SCR_READ;
                show_page(page, false);
            }
        } else if (screen == SCR_MENU) {
            const int row = tap && tap_y >= LIST_TOP ? (tap_y - LIST_TOP) / MENU_ROW_H : -1;
            if (row == MENU_TOC && toc_count > 0) {
                toc_page = -1;  // mở ở trang mục lục chứa chương đang đọc
                show_toc(page);
            } else if (row == MENU_MARKS || row == MENU_GOTO) {
                if (row == MENU_MARKS) {
                    bookmarks_modal(&page);
                } else {
                    goto_modal(&page);
                }
                last_input_us = esp_timer_get_time();
                if (go_home) {
                    show_home();
                    continue;
                }
                screen = SCR_READ;
                show_page(page, true);
            } else if (row == MENU_MARK) {
                mark_toggle(page);
                screen = SCR_READ;
                show_page(page, false);
            } else if (row == MENU_FAV) {
                if (book_dir[0]) fav_toggle(book_path);
                show_menu();
            } else if (row == MENU_CACHE) {
                // Xoá bản chữ, mục lục, bảng trang và ảnh bìa của cuốn này rồi mở lại: máy chuyển sách lại từ đầu.
                if (book_dir[0] && transfer_ask("Xoá bộ đệm cuốn này", "Máy sẽ chuyển lại cuốn sách từ file gốc.",
                                                "Vị trí đang đọc và dấu trang được giữ nguyên.", "Xoá bộ đệm?")) {
                    char again[sizeof(book_path)], dir[sizeof(book_dir)];
                    strcpy(again, book_path);
                    strcpy(dir, book_dir);
                    reader_close();
                    zip_close();
                    book_path[0] = 0;
                    cache_clear_dir(dir);
                    snprintf(open_path, sizeof(open_path), "%s", again);
                } else {
                    screen = SCR_READ;
                    show_page(page, true);
                }
                last_input_us = esp_timer_get_time();
            } else if (home) {
                show_home();
            } else if (row == MENU_SETTINGS) {
                settings_from = SCR_READ;
                show_settings();
            } else if (row == MENU_ORIENT) {
                popup_menu = true;
                show_popup(SET_ORIENT);
            } else if (row == MENU_LIGHT) {
                light_on = !light_on;
                light_set(light_on);
                show_menu();
            } else if (row == MENU_CLEAN || go_back) {
                screen = SCR_READ;
                show_page(page, row == MENU_CLEAN);
            }
        } else if (screen == SCR_SETTINGS) {
            int row = -1;
            if (settings_cat < 0) {
                // Danh sách các nhóm: chạm để mở một nhóm.
                const int c = tap && tap_y >= LIST_TOP ? (tap_y - LIST_TOP) / CAT_ROW_H : -1;
                if (c >= 0 && c < CAT_COUNT) {
                    settings_cat = c;
                    show_settings();
                    continue;
                }
            } else if (go_back) {
                settings_cat = -1;
                show_settings();
                continue;
            }
            for (int i = 0; tap && settings_cat >= 0 && i < SET_COUNT; ++i) {
                const int y = settings_row_y(i);
                if (settings[i].cat == settings_cat && tap_y >= y && tap_y < y + SET_ROW_H) row = i;
            }
            if (row >= 0 && settings[row].type == ROW_TOGGLE) {
                setting_set(row, !*settings[row].value);
                show_settings();
            } else if (row == SET_UPDATE) {
                char file[200], version[80], small[240];
                const esp_app_desc_t *app = esp_app_get_description();
                if (update_pick(file, sizeof(file), version, sizeof(version)) == 0) {
                    transfer_alert("Cập nhật firmware", "Không thấy bản cập nhật",
                                   "Chép file .bin của firmware RO-m4p vào thư mục gốc của thẻ nhớ rồi thử lại.");
                } else if (file[0] && !go_home) {
                    snprintf(small, sizeof(small), T("Bản này: %s. Đang chạy: %.24s, %s %s."), version, app->version, app->date, app->time);
                    if (transfer_ask("Cập nhật firmware", strrchr(file, '/') + 1, small, "Cập nhật?")) {
                        const char *failed = update_install(file, update_progress);
                        if (failed == NULL) {
                            transfer_notice("Cập nhật firmware", "Đã cập nhật", "Máy đang khởi động lại…", "");
                            reader_close();
                            zip_close();
                            sd_unmount();
                            esp_restart();
                        }
                        snprintf(small, sizeof(small), T("Lỗi ở bước: %s. Firmware đang chạy vẫn nguyên."), failed);
                        transfer_alert("Cập nhật firmware", "Cập nhật không thành công", small);
                    }
                }
                last_input_us = esp_timer_get_time();
                show_settings();
            } else if (row == SET_CLEAR_CACHE) {
                if (transfer_ask("Xoá bộ đệm sách", "Xoá bản chữ, bảng trang và ảnh bìa mà máy đã tạo cho mọi cuốn sách.",
                                 "Sách, vị trí đang đọc và dấu trang được giữ nguyên. Lần mở kế tiếp của mỗi cuốn sẽ chậm hơn.",
                                 "Xoá bộ đệm?")) {
                    char again[sizeof(book_path)];
                    strcpy(again, book_path);
                    reader_close();
                    zip_close();
                    book_path[0] = 0;
                    cache_clear_all();
                    if (again[0]) {
                        const int reopened = open_book(again);
                        if (reopened > 0) page = reopened;
                    }
                }
                last_input_us = esp_timer_get_time();
                show_settings();
            } else if (row >= 0) {
                show_popup(row);
            } else if (home || go_back) {
                settings_cat = -1;
                if (book_path[0] && layout_sig() != book_layout) {
                    // Vị trí đọc là vị trí byte, nên mở lại sách với cách dàn trang mới vẫn về đúng chỗ.
                    char again[sizeof(book_path)];
                    snprintf(again, sizeof(again), "%s", book_path);
                    const int reopened = open_book(again);
                    if (reopened > 0) page = reopened;
                }
                if (!home && settings_from == SCR_READ && book_path[0]) {
                    screen = SCR_READ;
                    show_page(page, true);
                } else {
                    show_home();
                }
            }
        } else if (screen == SCR_POPUP) {
            // Chạm một lựa chọn để chọn; chạm chỗ khác hoặc HOME để đóng.
            const int x = (W - POP_W) / 2;
            const int k = tap && tap_x >= x && tap_x < x + POP_W && tap_y >= popup_y + POP_HEAD_H
                              ? (tap_y - popup_y - POP_HEAD_H) / POP_ROW_H
                              : -1;
            if (tap || go_back) {
                if (popup_setting != SET_INFO && k >= 0 && k < settings[popup_setting].count) {
                    setting_set(popup_setting, settings[popup_setting].choices[k]);
                    if (popup_setting == SET_CLEAN) pages_until_clean = clean_every;
                    if (popup_setting == SET_UI_SIZE) gfx_ui(set_ui_size, FONT_UI);
                    if (popup_setting == SET_LANG) lang_set(set_lang);
                    if (popup_setting == SET_UI_FONT) font_apply(false);
                    if (popup_setting == SET_READ_FONT) font_apply(true);
                    if (light_on) light_set(true);
                }
                if (popup_menu) {
                    // Pop-up mở từ menu khi đọc (hướng đọc sách): dàn trang lại nếu vừa đổi, rồi về trang sách.
                    popup_menu = false;
                    if (book_path[0] && layout_sig() != book_layout) {
                        char again[sizeof(book_path)];
                        snprintf(again, sizeof(again), "%s", book_path);
                        const int reopened = open_book(again);
                        if (reopened > 0) page = reopened;
                    }
                    screen = SCR_READ;
                    show_page(page, true);
                } else {
                    show_settings();
                }
            }
        }

        if (open_path[0]) {
            const int opened = open_with_notice(open_path);
            if (opened > 0) {
                page = opened;
                screen = SCR_READ;
                show_page(page, true);
            } else if (back == SCR_FILES) {
                show_files();
            } else {
                show_home();
            }
        }
    }
}
