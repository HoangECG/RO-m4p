// Chuyển file qua Wi-Fi (PLAN mục 7.1, làm theo File Transfer của CrossPoint): vào mạng có sẵn hoặc tự phát
// điểm truy cập, rồi chạy một máy chủ web để quản lý file trên thẻ nhớ từ trình duyệt.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define NET_HOTSPOT_SSID "RO-m4p"
#define NET_HOSTNAME "ro-m4p"  // http://ro-m4p.local/
#define NET_SSID_MAX 32
#define NET_PASSWORD_MAX 64

typedef struct {
    char ssid[NET_SSID_MAX + 1];
    int rssi;
    bool secure;
} net_ap_t;

typedef enum { NET_OK, NET_FAILED, NET_NOT_FOUND, NET_TIMEOUT } net_result_t;

bool net_start(void);                    // bật Wi-Fi (chế độ trạm)
int net_scan(net_ap_t *out, int max);    // quét, gộp tên trùng (giữ sóng mạnh nhất), xếp sóng mạnh trước
net_result_t net_join(const char *ssid, const char *password, int timeout_ms);
bool net_hotspot(void);                  // phát mạng mở NET_HOTSPOT_SSID, kênh 1, tối đa 4 máy
bool net_server_start(void);             // máy chủ web cổng 80, mDNS; thêm DNS bắt mọi tên miền khi là điểm phát
void net_stop(void);                     // dừng máy chủ và tắt Wi-Fi
void net_ip(char *out, size_t size);
int net_rssi(void);
void net_mac(char *out, size_t size);    // xx-xx-xx-xx-xx-xx

// Mạng đã lưu mật khẩu (tối đa 8, trong NVS của máy); mạng dùng gần nhất đứng đầu.
int net_saved_count(void);
const char *net_saved_ssid(int i);
bool net_saved_get(const char *ssid, char *password, size_t size);
void net_saved_put(const char *ssid, const char *password);
void net_saved_forget(const char *ssid);
