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
#include "esp_system.h"
#include "esp_timer.h"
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
#include "my_waveform.h"
#include "reader.h"
#include "sdcard.h"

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

// ---------- Sách đang đọc ----------

#define BOOKS_DIR SD_MOUNT_POINT "/books"
#define DATA_DIR SD_MOUNT_POINT "/.ro-m4p"
#define SAMPLE "(sample)"

static char book_path[300];  // rỗng = không có sách, lật trang hiện trang chữ thử
static char book_dir[64];    // thư mục dữ liệu của sách trên thẻ (PLAN mục 7.5); rỗng với văn bản mẫu
extern const uint8_t sample_start[] asm("_binary_sample_vi_txt_start");
extern const uint8_t sample_end[] asm("_binary_sample_vi_txt_end");

static bool has_ext(const char *name, const char *ext) {
    const size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

// Cuốn đứng sau `after` trong /sd/books (theo thứ tự của thẻ), quay vòng; after rỗng thì lấy cuốn đầu.
static bool next_book(const char *after, char *out, size_t out_size) {
    DIR *d = opendir(BOOKS_DIR);
    if (d == NULL) return false;
    char first[300] = "", path[300];
    bool take = after[0] == 0, found = false;
    for (struct dirent *e; !found && (e = readdir(d)) != NULL;) {
        if (e->d_type == DT_DIR || e->d_name[0] == '.' || !(has_ext(e->d_name, ".epub") || has_ext(e->d_name, ".txt")) ||
            snprintf(path, sizeof(path), BOOKS_DIR "/%s", e->d_name) >= (int)sizeof(path)) {
            continue;
        }
        if (first[0] == 0) strcpy(first, path);
        if (take) {
            found = true;
        } else if (strcmp(path, after) == 0) {
            take = true;
        }
    }
    closedir(d);
    if (!found && first[0]) {
        strcpy(path, first);
        found = true;
    }
    if (found) snprintf(out, out_size, "%s", path);
    return found;
}

// Mở file chữ của một cuốn trên thẻ. EPUB được chuyển thành văn bản một lần, lưu trong thư mục dữ liệu của sách.
static FILE *open_book_file(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return NULL;
    // Mã sách = băm FNV-1a của đường dẫn và kích thước.
    uint32_t hash = 2166136261u;
    for (const char *c = path; *c; ++c) hash = (hash ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < 4; ++i) hash = (hash ^ (uint8_t)(st.st_size >> (8 * i))) * 16777619u;
    mkdir(DATA_DIR, 0775);
    mkdir(DATA_DIR "/books", 0775);
    snprintf(book_dir, sizeof(book_dir), DATA_DIR "/books/%08x", (unsigned)hash);
    mkdir(book_dir, 0775);
    if (!has_ext(path, ".epub")) return fopen(path, "rb");

    char text_path[96], tmp_path[96];
    snprintf(text_path, sizeof(text_path), "%s/text-v1.txt", book_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/text.tmp", book_dir);
    if (stat(text_path, &st) != 0) {
        const int64_t t0 = esp_timer_get_time();
        if (!epub_to_text(path, tmp_path) || rename(tmp_path, text_path) != 0) return NULL;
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

// Mở một cuốn (đường dẫn trên thẻ, hoặc SAMPLE) và trả về trang đang đọc dở (đếm từ 1). 0 nếu không mở được.
static int open_book(const char *path) {
    book_dir[0] = 0;
    FILE *f = strcmp(path, SAMPLE) == 0 ? fmemopen((void *)sample_start, (size_t)(sample_end - sample_start), "rb")
                                        : open_book_file(path);
    char index_path[96];
    snprintf(index_path, sizeof(index_path), "%s/pages.idx", book_dir);
    if (!reader_open(f, path, book_dir[0] ? index_path : NULL)) {
        book_path[0] = 0;
        return 0;
    }
    snprintf(book_path, sizeof(book_path), "%s", path);
    const int page = reader_page_of_offset(position_load()) + 1;
    ESP_LOGI(TAG, "book: %s, page %d of %d", book_path, page, reader_page_count());
    nvs_handle_t nvs;
    if (nvs_open("ro", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_str(nvs, "book", book_path);  // cuốn mở lại lúc bật máy; NVS không ghi khi giá trị không đổi
        nvs_commit(nvs);
        nvs_close(nvs);
    }
    return page;
}

// Lật trang như CrossPoint: sóng lật trang không chớp, cứ clean_every trang thì một lần GC16 đầy đủ.
// Trang đếm từ 1.
static void show_page(int page, bool force_clean) {
    const bool clean = force_clean || (clean_every > 0 && pages_until_clean <= 1);
    char title[40];
    epd_hl_set_all_white(hl);
    if (book_path[0]) {
        reader_draw(page - 1, hl->front_fb);
        snprintf(title, sizeof(title), "%d / %d   %d%%", page, reader_page_count(), page * 100 / reader_page_count());
        text(W - 32 - (int)strlen(title) * 16, H - 36, 2, title);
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

// Gọi mỗi vòng lặp. Ghi toạ độ lúc chạm và lúc nhả; vẽ dấu cộng tại điểm chạm.
// Trả về 'H', 'P', 'N' khi vừa chạm phím viền HOME, PREV, NEXT; ngược lại 0.
static char touch_poll(void) {
    static bool down;
    static int last_x, last_y;
    uint8_t b[5];
    if (!down && gpio_get_level(TOUCH_INT_PIN) != 0) return 0;
    if (!touch_read(0x02, b, sizeof(b))) return 0;
    const int count = b[0] & 0x0F;
    const int event = b[1] >> 6;  // 0 = chạm, 1 = nhả, 2 = đang giữ
    if (count == 0 || count > 2 || event == 1) {
        if (down) ESP_LOGI(TAG, "touch up at raw x=%d y=%d", last_x, last_y);
        down = false;
        return 0;
    }
    last_x = ((b[1] & 0x0F) << 8) | b[2];
    last_y = ((b[3] & 0x0F) << 8) | b[4];
    if (down) return 0;
    down = true;
    if (last_y > H) {
        const char *key = abs(last_x - TOUCH_VK_HOME_X) <= TOUCH_VK_TOL   ? "HOME"
                          : abs(last_x - TOUCH_VK_PREV_X) <= TOUCH_VK_TOL ? "PREV"
                          : abs(last_x - TOUCH_VK_NEXT_X) <= TOUCH_VK_TOL ? "NEXT"
                                                                          : "?";
        ESP_LOGI(TAG, "touch down bezel %s raw x=%d y=%d", key, last_x, last_y);
        return key[0] == '?' ? 0 : key[0];
    }
    ESP_LOGI(TAG, "touch down raw x=%d y=%d points=%d", last_x, last_y, count);
    // Đang đọc sách: chạm nửa phải sang trang sau, nửa trái về trang trước.
    if (book_path[0]) return last_x >= W / 2 ? 'N' : 'P';
    const int x = last_x < 20 ? 20 : last_x > W - 21 ? W - 21 : last_x;
    const int y = last_y < 20 ? 20 : last_y > H - 21 ? H - 21 : last_y;
    fill(x - 20, y - 1, 41, 3, BLACK);
    fill(x - 1, y - 20, 3, 41, BLACK);
    refresh("DU-14 touch mark", my_waveform_fast_du(), MODE_DU, false);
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

static void light_set(bool on) {
    const uint32_t duty = on ? FL_DUTY_MAX * 60 / 100 : 0;
    for (int ch = 0; ch < 2; ++ch) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
    }
    ESP_LOGI(TAG, "light %s", on ? "on" : "off");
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

void app_main(void) {
    ESP_LOGI(TAG, "RO-m4p M1 panel + touch test, reset reason %d", (int)esp_reset_reason());
    ESP_LOGI(TAG, "PSRAM free %u KB, internal free %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    if (esp_core_dump_image_check() == ESP_OK) {
        ESP_LOGW(TAG, "core dump: found one from a previous crash, erasing it");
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
    page_wf_build();
    ESP_LOGI(TAG, "nvs: %s, clean every %d pages (0 = off), page waveform: %d phases%s", esp_err_to_name(nvs_err),
             clean_every, phases_of(page_waveform(), MODE_GC16), page_phases.luts ? "" : " (FALLBACK to full GC16)");

    touch_init();
    light_init();
    // M2: mở file .txt đầu tiên trong /sd/books, không có thì ở thư mục gốc của thẻ,
    // không có nữa thì mở văn bản mẫu nhúng trong firmware.
    int page = 0;
    char path[sizeof(book_path)] = "";
    if (sd_mount()) {
        sd_list(SD_MOUNT_POINT);
        // Cuốn mở lần trước; không có hoặc không mở được thì cuốn đầu tiên trong /sd/books.
        nvs_handle_t nvs;
        if (nvs_open("ro", NVS_READONLY, &nvs) == ESP_OK) {
            size_t len = sizeof(path);
            if (nvs_get_str(nvs, "book", path, &len) != ESP_OK) path[0] = 0;
            nvs_close(nvs);
        }
        if (path[0] && strcmp(path, SAMPLE) != 0) page = open_book(path);
        if (page == 0 && next_book("", path, sizeof(path))) page = open_book(path);
    }
    if (page == 0) page = open_book(SAMPLE);
    if (page == 0) page = 1;
    ESP_LOGI(TAG, "keys: Vol+/Vol-/NEXT/PREV = turn page, HOME = next test pattern, AI short = light, "
                  "AI hold = change clean interval, POWER short = next book, hold POWER 3 s = off, "
                  "hold Vol+ and Vol- 3 s = crash test");

    int pattern = 1;
    if (panel_ok && book_path[0]) {
        show_page(page, true);
    } else if (panel_ok) {
        show_pattern(pattern);
    }

    btn_t k_ai = {.name = "AI", .long_ms = BOARD_BOOT_LONG_PRESS_MS};
    btn_t k_up = {.name = "Vol+"};
    btn_t k_down = {.name = "Vol-"};
    btn_t k_power = {.name = "POWER", .long_ms = BOARD_POWER_LONG_PRESS_MS};
    bool light_on = false;
    int both_vol_ms = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));

        // Điều khiển từ máy tính qua cổng log: b = đo các waveform, g = thử lưu ảnh, + / - = đổi hình thử,
        // n / p = lật trang, c = đổi số trang giữa hai lần làm sạch.
        const int ch = fgetc(stdin);
        if (panel_ok && ch == 'b') benchmark();
        if (panel_ok && ch == 'g') ghost_test();
        if (panel_ok && (ch == '+' || ch == '-')) {
            pattern = (pattern + (ch == '+' ? 1 : PATTERN_COUNT - 1)) % PATTERN_COUNT;
            show_pattern(pattern);
        }
        if (ch == 's' && sd_mount()) sd_list(SD_MOUNT_POINT);  // s = gắn thẻ nhớ (nếu chưa) và liệt kê
        int turn = ch == 'n' ? 1 : ch == 'p' ? -1 : 0;
        bool cycle_clean = ch == 'c';

        const key_event_t ai = key_update(&k_ai, gpio_get_level(BOOT_BUTTON_GPIO) == 0);
        if (ai == KEY_SHORT) {
            light_on = !light_on;
            light_set(light_on);
        }
        if (ai == KEY_LONG) cycle_clean = true;
        if (cycle_clean && panel_ok) {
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
        if (e_up == KEY_SHORT) turn = 1;
        if (e_down == KEY_SHORT) turn = -1;
        const key_event_t power = key_update(&k_power, !(in[1] & P1_POWER));
        // POWER bấm ngắn (hoặc k qua cổng log): mở cuốn kế tiếp trong /sd/books.
        if ((power == KEY_SHORT || ch == 'k') && panel_ok && next_book(book_path, path, sizeof(path))) {
            fill(0, H / 2 - 40, W, 80, WHITE);
            text(W / 2 - 15 * 12, H / 2 - 12, 3, "OPENING BOOK...");
            refresh("DU-14 opening", my_waveform_fast_du(), MODE_DU, false);
            page = open_book(path);
            if (page == 0) page = open_book(SAMPLE);
            show_page(page ? page : 1, true);
        }
        if (power == KEY_LONG) {
            ESP_LOGI(TAG, "power off");
            light_set(false);
            epd_board_adapter_pwr_key_pulse_train();
            ESP_LOGW(TAG, "still powered (USB connected?)");
        }

        // Phím viền: NEXT / PREV lật trang, HOME sang hình thử kế tiếp.
        const char bezel = panel_ok ? touch_poll() : 0;
        if (bezel == 'H') {
            pattern = (pattern + 1) % PATTERN_COUNT;
            show_pattern(pattern);
        }
        if (bezel == 'N') turn = 1;
        if (bezel == 'P') turn = -1;
        if (turn && panel_ok && page + turn >= 1 && (!book_path[0] || page + turn <= reader_page_count())) {
            page += turn;
            show_page(page, false);
        }
    }
}
