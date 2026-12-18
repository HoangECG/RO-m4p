// Gắn thẻ theo cách của hãng (SdCardManager.cc, commit 6ef40d7): 4-bit, kéo lên trong chip, dữ liệu đi qua
// một bộ đệm DMA trong RAM nội, nhận thẻ ở tần số dò mặc định rồi 100 kHz nếu không được.
#include "sdcard.h"

#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_private/esp_cache_private.h"
#include "sd_protocol_defs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "config.h"

static const char *TAG = "sd";
static sdmmc_card_t *card;
static void *dma_buffer;
static uint32_t init_khz;

// Bộ đệm trong PSRAM không đưa thẳng cho DMA; driver chép qua dma_buffer.
static bool internal_buffer_ok(int slot, const void *buf, size_t size) {
    return esp_ptr_internal(buf) && sdmmc_host_check_buffer_alignment(slot, buf, size);
}

// Mỗi lần nhận thẻ bắt đầu bằng GO_IDLE: đặt tần số của lần thử này ở đó.
static esp_err_t transaction(int slot, sdmmc_command_t *cmd) {
    if (cmd->opcode == MMC_GO_IDLE_STATE) {
        const esp_err_t err = sdmmc_host_set_card_clk(slot, init_khz);
        if (err != ESP_OK) return err;
    }
    return sdmmc_host_do_transaction(slot, cmd);
}

bool sd_mount(void) {
    if (card) return true;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.do_transaction = transaction;
    host.check_buffer_alignment = internal_buffer_ok;
    if (dma_buffer == NULL) {
        size_t align = 0;
        esp_cache_get_alignment(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL, &align);
        dma_buffer = heap_caps_aligned_alloc(align < 4 ? 4 : align, 4096, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (dma_buffer == NULL) {
        ESP_LOGE(TAG, "no memory for the transfer buffer");
        return false;
    }
    host.dma_aligned_buffer = dma_buffer;
    host.unaligned_multi_block_rw_max_chunk_size = 4096 / 512;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = SDMMC_CLK_PIN;
    slot.cmd = SDMMC_CMD_PIN;
    slot.d0 = SDMMC_D0_PIN;
    slot.d1 = SDMMC_D1_PIN;
    slot.d2 = SDMMC_D2_PIN;
    slot.d3 = SDMMC_D3_PIN;
    slot.width = 4;
    slot.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    const esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 8,
    };
    init_khz = SDMMC_FREQ_PROBING;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &mount, &card);
    if (err != ESP_OK && err != ESP_FAIL && err != ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "card not recognised at %u kHz (%s), retrying at 100 kHz", (unsigned)init_khz, esp_err_to_name(err));
        init_khz = 100;
        err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &mount, &card);
    }
    if (err != ESP_OK) {
        // ESP_FAIL: nhận được thẻ nhưng không gắn được hệ thống file (thẻ không phải FAT32).
        ESP_LOGW(TAG, "mount FAILED: %s%s", esp_err_to_name(err),
                 err == ESP_FAIL ? " (card found, file system not FAT32?)" : " (no card?)");
        card = NULL;
        return false;
    }
    uint64_t total = 0, free_bytes = 0;
    esp_vfs_fat_info(SD_MOUNT_POINT, &total, &free_bytes);
    ESP_LOGI(TAG, "mounted: %s, %d kHz, %u MB total, %u MB free", card->cid.name, card->real_freq_khz,
             (unsigned)(total >> 20), (unsigned)(free_bytes >> 20));
    return true;
}

void sd_list(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        ESP_LOGW(TAG, "cannot open %s", dir);
        return;
    }
    int count = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL; ++count) {
        char path[512];
        struct stat st = {0};
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        stat(path, &st);
        ESP_LOGI(TAG, "  %s %s (%ld bytes)", e->d_type == DT_DIR ? "[dir]" : "     ", e->d_name, (long)st.st_size);
    }
    closedir(d);
    ESP_LOGI(TAG, "%s: %d entries", dir, count);
}
