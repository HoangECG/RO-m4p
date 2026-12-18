// M0: bản chẩn đoán phần cứng cho Metalio E-Ink 4 Plus.
// Kiểm tra bus I2C, bộ mở rộng IO, phím, pin và đèn nền. KHÔNG điều khiển panel e-ink.
// Chân và mức điện lấy từ config.h và epd_board_adapter.c của hãng (xem docs/metalio-4plus.yaml).
#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PIN_I2C_SDA 0
#define PIN_I2C_SCL 1
#define PIN_FL_COOL 6
#define PIN_FL_WARM 7
#define PIN_USB_ANA_SW 36  // cao = cổng USB-C nối vào USB Serial/JTAG
#define PIN_BOOT 61        // nút AI, nhấn = mức thấp

#define ADDR_EXPANDER 0x20  // TCA9555
#define ADDR_GAUGE 0x55     // BQ27220

// Thanh ghi TCA9555: mỗi thanh ghi là một cặp (Port0, Port1)
#define TCA_REG_INPUT 0x00
#define TCA_REG_OUTPUT 0x02
#define TCA_REG_CONFIG 0x06  // bit 1 = chân vào

// Port0: bit5 = nguồn màn hình/camera (bật). Các chân điều khiển TPS65185, rung, loa giữ ở 0.
#define P0_OUTPUT 0x20
#define P0_INPUTS 0xC0
// Port1: bit2 = reset cảm ứng (cao = chạy), bit4 = nguồn chung (bật), bit3 = xung tắt nguồn (thấp).
#define P1_OUTPUT 0x14
#define P1_INPUTS 0xE3
#define P1_VOL_UP 0x01
#define P1_VOL_DOWN 0x02
#define P1_PWR_PULSE 0x08
#define P1_POWER 0x80

#define FL_DUTY_MAX (1023 * 10 / 100)  // hãng giới hạn mỗi kênh ở 10% duty
#define POWER_OFF_HOLD_MS 3000
#define POLL_MS 20

static const char *TAG = "m0";
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t expander;
static i2c_master_dev_handle_t gauge;

static i2c_master_dev_handle_t add_device(uint8_t addr) {
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev = NULL;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &dev));
    return dev;
}

static esp_err_t expander_write(uint8_t reg, uint8_t port0, uint8_t port1) {
    const uint8_t data[3] = {reg, port0, port1};
    return i2c_master_transmit(expander, data, sizeof(data), 100);
}

// Trả về mức Port1, hoặc -1 nếu đọc lỗi. Đọc cả hai port cũng xoá ngắt của TCA9555.
static int expander_read_port1(void) {
    const uint8_t reg = TCA_REG_INPUT;
    uint8_t in[2];
    if (i2c_master_transmit_receive(expander, &reg, 1, in, 2, 100) != ESP_OK) return -1;
    return in[1];
}

static bool expander_init(void) {
    // Ghi mức ra trước rồi mới đổi hướng, để không chân nào bật nhầm khi chuyển thành chân ra.
    if (expander_write(TCA_REG_OUTPUT, P0_OUTPUT, P1_OUTPUT) != ESP_OK) return false;
    if (expander_write(TCA_REG_CONFIG, P0_INPUTS, P1_INPUTS) != ESP_OK) return false;
    return expander_read_port1() >= 0;
}

static const char *device_name(uint8_t addr) {
    switch (addr) {
        case 0x18:
        case 0x19: return "SC7A20H accelerometer";
        case 0x20: return "TCA9555 IO expander";
        case 0x38: return "FT6336U touch";
        case 0x51: return "PCF8563 RTC";
        case 0x55: return "BQ27220 fuel gauge";
        case 0x68: return "TPS65185 panel PMIC";
        case 0x6B: return "CX25601N charger";
        default: return "unknown";
    }
}

// Chỉ thăm dò địa chỉ, không đọc thanh ghi: hãng ghi chú đọc mù có thể làm treo BQ27220.
static void scan_bus(void) {
    static const uint8_t expected[] = {0x19, 0x20, 0x38, 0x51, 0x55, 0x6B};
    uint8_t found_expected = 0;
    for (uint8_t addr = 0x08; addr < 0x78; ++addr) {
        if (i2c_master_probe(bus, addr, 50) != ESP_OK) continue;
        ESP_LOGI(TAG, "I2C 0x%02X %s", addr, device_name(addr));
        for (size_t i = 0; i < sizeof(expected); ++i) {
            if (expected[i] == addr) ++found_expected;
        }
    }
    // TPS65185 (0x68) đang ngủ nên thường không trả lời ở bước này.
    ESP_LOGI(TAG, "I2C scan: %u of %u expected devices found", found_expected, (unsigned)sizeof(expected));
}

static int gauge_read(uint8_t reg) {
    uint8_t v[2];
    if (i2c_master_transmit_receive(gauge, &reg, 1, v, 2, 100) != ESP_OK) return -1;
    return v[0] | (v[1] << 8);
}

static void log_battery(void) {
    const int mv = gauge_read(0x08);
    const int ma = gauge_read(0x0C);
    const int soc = gauge_read(0x2C);
    if (mv < 0 || ma < 0 || soc < 0) {
        ESP_LOGW(TAG, "battery: gauge read failed");
        return;
    }
    ESP_LOGI(TAG, "battery: %d mV, %d mA, %d %%", mv, (int16_t)ma, soc);
}

static void light_init(void) {
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    const int pins[2] = {PIN_FL_COOL, PIN_FL_WARM};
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

// percent: 0..100 của mức tối đa hãng cho phép; hai kênh lạnh và ấm bằng nhau.
static void light_set(int percent) {
    const uint32_t duty = FL_DUTY_MAX * percent / 100;
    for (int ch = 0; ch < 2; ++ch) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
    }
    ESP_LOGI(TAG, "light: %d %% (duty %u of 1023)", percent, (unsigned)duty);
}

// Trình tự tắt nguồn của hãng: 15 xung trên P1.3, mỗi mức 100 ms.
static void power_off(void) {
    ESP_LOGI(TAG, "power off");
    light_set(0);
    for (int i = 0; i < 15; ++i) {
        expander_write(TCA_REG_OUTPUT, P0_OUTPUT, P1_OUTPUT | P1_PWR_PULSE);
        vTaskDelay(pdMS_TO_TICKS(100));
        expander_write(TCA_REG_OUTPUT, P0_OUTPUT, P1_OUTPUT);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGW(TAG, "still powered (USB connected?)");
}

void app_main(void) {
    ESP_LOGI(TAG, "RO-m4p M0 diagnostic, reset reason %d", (int)esp_reset_reason());

    gpio_set_direction(PIN_USB_ANA_SW, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_USB_ANA_SW, 1);
    gpio_set_direction(PIN_BOOT, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_BOOT, GPIO_PULLUP_ONLY);

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    expander = add_device(ADDR_EXPANDER);
    gauge = add_device(ADDR_GAUGE);

    const bool expander_ok = expander_init();
    ESP_LOGI(TAG, "IO expander: %s", expander_ok ? "ok" : "FAILED");
    vTaskDelay(pdMS_TO_TICKS(300));  // nguồn ổn định và chip cảm ứng khởi động xong
    scan_bus();
    log_battery();
    light_init();
    ESP_LOGI(TAG, "keys: AI = light on/off, Vol+/Vol- = brightness, hold POWER 3 s = power off");

    bool light_on = false;
    int light_percent = 60;
    bool boot_was = false;
    int port1_was = 0xFF;
    int power_held_ms = 0;
    bool power_armed = false;
    int since_battery_ms = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));

        const bool boot = gpio_get_level(PIN_BOOT) == 0;
        if (boot && !boot_was) {
            light_on = !light_on;
            ESP_LOGI(TAG, "key AI");
            light_set(light_on ? light_percent : 0);
        }
        boot_was = boot;

        const int port1 = expander_ok ? expander_read_port1() : -1;
        if (port1 >= 0) {
            const int pressed = port1_was & ~port1;  // phím nhấn = mức thấp
            if (pressed & (P1_VOL_UP | P1_VOL_DOWN)) {
                light_percent += (pressed & P1_VOL_UP) ? 20 : -20;
                if (light_percent > 100) light_percent = 100;
                if (light_percent < 20) light_percent = 20;
                ESP_LOGI(TAG, "key Vol%c", (pressed & P1_VOL_UP) ? '+' : '-');
                if (light_on) light_set(light_percent);
            }
            if (pressed & P1_POWER) ESP_LOGI(TAG, "key POWER");
            // Chỉ tính giữ POWER sau khi phím đã được nhả một lần, để lần giữ phím lúc bật máy không tắt máy lại.
            if (port1 & P1_POWER) power_armed = true;
            power_held_ms = (port1 & P1_POWER) ? 0 : power_held_ms + POLL_MS;
            if (power_armed && power_held_ms >= POWER_OFF_HOLD_MS) {
                power_off();
                power_held_ms = 0;
            }
            port1_was = port1;
        }

        since_battery_ms += POLL_MS;
        if (since_battery_ms >= 5000) {
            since_battery_ms = 0;
            log_battery();
        }
    }
}
