// Thẻ nhớ microSD qua SDMMC 4-bit, gắn tại /sd (PLAN mục 5.9).
#pragma once
#include <stdbool.h>

#define SD_MOUNT_POINT "/sd"

// Gắn thẻ FAT32. Trả về false khi không có thẻ hoặc thẻ không đọc được; gọi lại được.
bool sd_mount(void);

// In tên và cỡ các mục trong một thư mục ra log.
void sd_list(const char *dir);
