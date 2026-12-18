// Thẻ nhớ microSD qua SDMMC 4-bit, gắn tại /sd (PLAN mục 5.9).
#pragma once
#include <stdbool.h>

#include "sd_protocol_types.h"

#define SD_MOUNT_POINT "/sd"

// Gắn thẻ FAT32. Trả về false khi không có thẻ hoặc thẻ không đọc được; gọi lại được.
bool sd_mount(void);

// Tháo thẻ khỏi hệ thống file của máy. Mọi file phải đã đóng.
void sd_unmount(void);

// Chế độ ổ đĩa USB: mở thẻ ở mức khối, không gắn hệ thống file (thẻ phải đang tháo). NULL khi không có thẻ.
sdmmc_card_t *sd_raw_open(void);
void sd_raw_close(void);

// In tên và cỡ các mục trong một thư mục ra log.
void sd_list(const char *dir);
