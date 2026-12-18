#include "usbdrive.h"

#include "esp_log.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"

#include "epd_board_adapter.h"
#include "sdcard.h"

static const char *TAG = "usb";
static tinyusb_msc_storage_handle_t storage;
static volatile bool ejected;

// Khi máy tính "Eject", thư viện tự gắn thẻ về phía ứng dụng: đó là dấu hiệu để thoát chế độ ổ đĩa.
static void on_storage_event(tinyusb_msc_storage_handle_t handle, tinyusb_msc_event_t *event, void *arg) {
    ESP_LOGI(TAG, "storage event %d, mount point %d", (int)event->id, (int)event->mount_point);
    if (event->id == TINYUSB_MSC_EVENT_MOUNT_COMPLETE && event->mount_point == TINYUSB_MSC_STORAGE_MOUNT_APP) ejected = true;
}

bool usb_drive_start(void) {
    sd_unmount();
    sdmmc_card_t *card = sd_raw_open();
    if (card == NULL) {
        sd_mount();
        return false;
    }
    ejected = false;
    const tinyusb_msc_driver_config_t driver = {.callback = on_storage_event};
    const tinyusb_msc_storage_config_t config = {
        .medium.card = card,
        .fat_fs = {.base_path = SD_MOUNT_POINT, .config.max_files = 4, .do_not_format = true},
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
    };
    esp_err_t err = tinyusb_msc_install_driver(&driver);
    if (err == ESP_OK) err = tinyusb_msc_new_storage_sdmmc(&config, &storage);
    if (err == ESP_OK) {
        epd_board_adapter_ana_sw_set(false);  // công tắc tương tự: cổng USB-C sang USB OTG tốc độ cao
        const tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
        err = tinyusb_driver_install(&usb);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(err));
        usb_drive_stop();
        return false;
    }
    ESP_LOGI(TAG, "drive mode on");
    return true;
}

bool usb_drive_ejected(void) { return ejected; }

void usb_drive_stop(void) {
    tinyusb_driver_uninstall();
    if (storage != NULL) tinyusb_msc_delete_storage(storage);
    storage = NULL;
    tinyusb_msc_uninstall_driver();
    epd_board_adapter_ana_sw_set(true);  // về cổng nạp/log
    sd_raw_close();
    const bool mounted = sd_mount();
    ESP_LOGI(TAG, "drive mode off, card %s", mounted ? "mounted again" : "NOT mounted");
}
