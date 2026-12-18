// Chế độ ổ đĩa USB (PLAN mục 5.10): cổng USB-C chuyển từ cổng nạp/log sang USB tốc độ cao, thẻ nhớ hiện thành
// ổ đĩa trên máy tính. Trong lúc đó máy không đọc được thẻ, và cổng log không hoạt động.
#pragma once
#include <stdbool.h>

// Mọi file trên thẻ phải đã đóng. false = không có thẻ hoặc không bật được USB (thẻ được gắn lại cho máy).
bool usb_drive_start(void);

// Máy tính đã bấm "Eject" ổ đĩa.
bool usb_drive_ejected(void);

// Ngắt khỏi máy tính, trả cổng USB về cổng nạp/log và gắn lại thẻ cho máy.
void usb_drive_stop(void);
