#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

static const char *TAG = "update";

bool update_check(const char *path, char *version, size_t size) {
    // Phần mô tả ứng dụng nằm ngay sau phần đầu file ảnh và phần đầu của đoạn thứ nhất.
    struct {
        esp_image_header_t image;
        esp_image_segment_header_t segment;
        esp_app_desc_t app;
    } head;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    const bool read = fread(&head, sizeof(head), 1, f) == 1;
    fclose(f);
    if (!read || head.image.magic != ESP_IMAGE_HEADER_MAGIC || head.app.magic_word != ESP_APP_DESC_MAGIC_WORD) return false;
    head.app.project_name[sizeof(head.app.project_name) - 1] = 0;
    head.app.version[sizeof(head.app.version) - 1] = 0;
    head.app.date[sizeof(head.app.date) - 1] = 0;
    head.app.time[sizeof(head.app.time) - 1] = 0;
    if (strcmp(head.app.project_name, esp_app_get_description()->project_name) != 0) return false;
    snprintf(version, size, "%.24s, %s %s", head.app.version, head.app.date, head.app.time);
    return true;
}

const char *update_install(const char *path, void (*progress)(int percent)) {
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (target == NULL) return "no partition";
    FILE *f = fopen(path, "rb");
    if (f == NULL) return "open";
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *block = malloc(32768);
    esp_ota_handle_t ota = 0;
    const char *failed = NULL;
    if (block == NULL || size <= 0 || (unsigned long)size > target->size) {
        failed = "size";
    } else if (esp_ota_begin(target, (size_t)size, &ota) != ESP_OK) {
        failed = "erase";
    }
    ESP_LOGI(TAG, "writing %ld bytes to %s at 0x%x", size, target->label, (unsigned)target->address);
    int shown = -1;
    for (long done = 0; failed == NULL && done < size;) {
        const size_t n = fread(block, 1, 32768, f);
        if (n == 0) {
            failed = "read";
        } else if (esp_ota_write(ota, block, n) != ESP_OK) {
            failed = "write";
        }
        done += (long)n;
        const int percent = (int)(done * 4 / size) * 25;
        if (progress != NULL && percent != shown) progress(shown = percent);
    }
    fclose(f);
    free(block);
    // esp_ota_end kiểm tra cả ảnh (mã băm, loại chip) trước khi cho phép khởi động từ nó.
    if (ota != 0 && esp_ota_end(ota) != ESP_OK && failed == NULL) failed = "verify";
    if (failed == NULL && esp_ota_set_boot_partition(target) != ESP_OK) failed = "set boot";
    ESP_LOGI(TAG, "%s", failed ? failed : "installed, restart to run it");
    return failed;
}
