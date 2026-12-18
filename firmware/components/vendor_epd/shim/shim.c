// Phần thay thế tối thiểu cho các module của hãng mà mã panel gọi tới nhưng dự án này không mang theo.
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>

#include "boards/common/storage/sdmmc/sdmmc_storage.h"
#include "config.h"
#include "infra/tasks/task_create.h"

void SdmmcStorage_ReleaseHold(void) {
    static const gpio_num_t pins[] = {SDMMC_CLK_PIN, SDMMC_CMD_PIN, SDMMC_D0_PIN,
                                      SDMMC_D1_PIN,  SDMMC_D2_PIN,  SDMMC_D3_PIN};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        gpio_hold_dis(pins[i]);
    }
}

// Bản của hãng còn giữ một khoá ngân sách bộ nhớ dùng chung với bộ giải mã JPEG; ở đây không có.
BaseType_t FirmwareCreateTask(TaskFunction_t entry, const char* name, uint32_t stack_bytes, void* argument,
                              UBaseType_t priority, TaskHandle_t* handle, BaseType_t core, uint32_t stack_caps) {
    if (stack_caps != 0) {
        return xTaskCreatePinnedToCoreWithCaps(entry, name, stack_bytes, argument, priority, handle, core, stack_caps);
    }
    return xTaskCreatePinnedToCore(entry, name, stack_bytes, argument, priority, handle, core);
}
