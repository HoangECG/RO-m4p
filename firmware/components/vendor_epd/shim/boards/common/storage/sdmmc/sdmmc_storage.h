// Thay cho sdmmc_storage.h của hãng: epd_board_adapter.c chỉ cần hàm này.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Nhả gpio_hold trên các chân thẻ nhớ (hãng giữ chúng ở mức thấp khi ngủ). */
void SdmmcStorage_ReleaseHold(void);

#ifdef __cplusplus
}
#endif
