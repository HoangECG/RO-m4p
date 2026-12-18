#include "transfer.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs.h"

#include "config.h"
#include "lang.h"
#include "sdcard.h"

static const char *TAG = "net";

// ---------- Wi-Fi ----------

#define GOT_IP BIT0
#define DISCONNECTED BIT1

static esp_netif_t *sta_netif, *ap_netif;
static EventGroupHandle_t events;
static bool inited, started, ap_mode, joined;
static int disconnect_reason;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        disconnect_reason = ((wifi_event_sta_disconnected_t *)data)->reason;
        xEventGroupSetBits(events, DISCONNECTED);
        if (joined) esp_wifi_connect();  // rớt mạng giữa chừng: tự nối lại
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(events, GOT_IP);
    }
}

bool net_start(void) {
    if (!inited) {
        esp_netif_init();
        esp_event_loop_create_default();
        sta_netif = esp_netif_create_default_wifi_sta();
        ap_netif = esp_netif_create_default_wifi_ap();
        events = xEventGroupCreate();
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
        esp_netif_set_hostname(sta_netif, NET_HOSTNAME);
        inited = true;
    }
    if (!started) {
        ESP_LOGI(TAG, "before wifi: internal heap free %u KB, largest block %u KB",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        const wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t err = esp_wifi_init(&config);
        if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err == ESP_OK) err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(err));
            esp_wifi_deinit();
            return false;
        }
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_max_tx_power(BOARD_WIFI_MAX_TX_POWER);  // như hãng: tối đa 12 dBm (PLAN mục 5.11)
        started = true;
        ap_mode = joined = false;
        ESP_LOGI(TAG, "wifi started, internal heap free %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    }
    return true;
}

int net_scan(net_ap_t *out, int max) {
    const wifi_scan_config_t config = {0};
    uint16_t found = 40;
    wifi_ap_record_t *records = calloc(found, sizeof(*records));
    int n = 0;
    if (records != NULL && esp_wifi_scan_start(&config, true) == ESP_OK && esp_wifi_scan_get_ap_records(&found, records) == ESP_OK) {
        // Kết quả đã xếp theo sóng mạnh trước, nên tên gặp lại lần sau là bản yếu hơn.
        for (int i = 0; i < found && n < max; ++i) {
            const char *ssid = (const char *)records[i].ssid;
            bool seen = ssid[0] == 0;
            for (int k = 0; k < n && !seen; ++k) seen = strcmp(out[k].ssid, ssid) == 0;
            if (seen) continue;
            strlcpy(out[n].ssid, ssid, sizeof(out[n].ssid));
            out[n].rssi = records[i].rssi;
            out[n++].secure = records[i].authmode != WIFI_AUTH_OPEN;
        }
    }
    free(records);
    ESP_LOGI(TAG, "scan: %d networks", n);  // không ghi tên mạng vào log
    return n;
}

net_result_t net_join(const char *ssid, const char *password, int timeout_ms) {
    wifi_config_t config = {0};
    strlcpy((char *)config.sta.ssid, ssid, sizeof(config.sta.ssid));
    strlcpy((char *)config.sta.password, password, sizeof(config.sta.password));
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    joined = false;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    xEventGroupClearBits(events, GOT_IP | DISCONNECTED);
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK || esp_wifi_connect() != ESP_OK) return NET_FAILED;
    const EventBits_t bits = xEventGroupWaitBits(events, GOT_IP | DISCONNECTED, pdTRUE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if (bits & GOT_IP) {
        joined = true;
        ESP_LOGI(TAG, "joined, rssi %d", net_rssi());
        return NET_OK;
    }
    esp_wifi_disconnect();
    ESP_LOGW(TAG, "join failed: %s, reason %d", bits ? "disconnected" : "timeout", bits ? disconnect_reason : 0);
    if (bits == 0) return NET_TIMEOUT;
    return disconnect_reason == WIFI_REASON_NO_AP_FOUND ? NET_NOT_FOUND : NET_FAILED;
}

bool net_hotspot(void) {
    wifi_config_t config = {.ap = {.ssid = NET_HOTSPOT_SSID, .ssid_len = sizeof(NET_HOTSPOT_SSID) - 1, .channel = 1,
                                   .authmode = WIFI_AUTH_OPEN, .max_connection = 4}};
    ap_mode = esp_wifi_set_mode(WIFI_MODE_AP) == ESP_OK && esp_wifi_set_config(WIFI_IF_AP, &config) == ESP_OK;
    ESP_LOGI(TAG, "hotspot %s", ap_mode ? "up" : "FAILED");
    return ap_mode;
}

void net_ip(char *out, size_t size) {
    esp_netif_ip_info_t info = {0};
    esp_netif_get_ip_info(ap_mode ? ap_netif : sta_netif, &info);
    snprintf(out, size, IPSTR, IP2STR(&info.ip));
}

int net_rssi(void) {
    int rssi = 0;
    return !ap_mode && esp_wifi_sta_get_rssi(&rssi) == ESP_OK ? rssi : 0;
}

void net_mac(char *out, size_t size) {
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(out, size, "%02x-%02x-%02x-%02x-%02x-%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

// ---------- Mạng đã lưu ----------

#define SAVED_MAX 8
static struct {
    char ssid[NET_SSID_MAX + 1], password[NET_PASSWORD_MAX + 1];
} saved[SAVED_MAX];
static bool saved_loaded;

static void saved_load(void) {
    if (saved_loaded) return;
    saved_loaded = true;
    nvs_handle_t nvs;
    if (nvs_open("ro_wifi", NVS_READONLY, &nvs) != ESP_OK) return;
    size_t size = sizeof(saved);
    if (nvs_get_blob(nvs, "nets", saved, &size) != ESP_OK || size != sizeof(saved)) memset(saved, 0, sizeof(saved));
    nvs_close(nvs);
}

static void saved_store(void) {
    nvs_handle_t nvs;
    if (nvs_open("ro_wifi", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_blob(nvs, "nets", saved, sizeof(saved));
    nvs_commit(nvs);
    nvs_close(nvs);
}

int net_saved_count(void) {
    int n = 0;
    saved_load();
    while (n < SAVED_MAX && saved[n].ssid[0]) ++n;
    return n;
}

const char *net_saved_ssid(int i) { return saved[i].ssid; }

static int saved_find(const char *ssid) {
    const int n = net_saved_count();
    for (int i = 0; i < n; ++i) {
        if (strcmp(saved[i].ssid, ssid) == 0) return i;
    }
    return -1;
}

bool net_saved_get(const char *ssid, char *password, size_t size) {
    const int i = saved_find(ssid);
    if (i >= 0) strlcpy(password, saved[i].password, size);
    return i >= 0;
}

static void saved_remove(int i) {
    memmove(&saved[i], &saved[i + 1], (size_t)(SAVED_MAX - 1 - i) * sizeof(saved[0]));
    memset(&saved[SAVED_MAX - 1], 0, sizeof(saved[0]));
}

void net_saved_put(const char *ssid, const char *password) {
    int i = saved_find(ssid);
    if (i < 0) i = net_saved_count() < SAVED_MAX ? net_saved_count() : SAVED_MAX - 1;  // đầy thì bỏ mạng cũ nhất
    saved_remove(i);
    memmove(&saved[1], &saved[0], (size_t)(SAVED_MAX - 1) * sizeof(saved[0]));
    strlcpy(saved[0].ssid, ssid, sizeof(saved[0].ssid));
    strlcpy(saved[0].password, password, sizeof(saved[0].password));
    saved_store();
}

void net_saved_forget(const char *ssid) {
    const int i = saved_find(ssid);
    if (i < 0) return;
    saved_remove(i);
    saved_store();
}

// ---------- DNS của điểm phát: mọi tên miền đều trỏ về máy, để điện thoại tự mở trang ----------

static volatile bool dns_run;
static TaskHandle_t dns_handle;

static void dns_task(void *arg) {
    static uint8_t packet[512 + 16];
    const int sock = socket(AF_INET, SOCK_DGRAM, 0);
    const struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    const struct timeval timeout = {.tv_sec = 1};
    esp_netif_ip_info_t info = {0};
    esp_netif_get_ip_info(ap_netif, &info);
    if (sock >= 0 && bind(sock, (const struct sockaddr *)&addr, sizeof(addr)) == 0) {
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        while (dns_run) {
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            const int n = recvfrom(sock, packet, 512, 0, (struct sockaddr *)&from, &from_len);
            if (n < 12) continue;
            // Trả lời: giữ nguyên câu hỏi, thêm một bản ghi A trỏ tới tên trong câu hỏi (con trỏ 0xC00C).
            const uint8_t answer[16] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4};
            packet[2] = (uint8_t)(0x80 | (packet[2] & 0x01));
            packet[3] = 0x80;
            packet[6] = 0;
            packet[7] = 1;
            memset(packet + 8, 0, 4);
            memcpy(packet + n, answer, 12);
            memcpy(packet + n + 12, &info.ip.addr, 4);
            sendto(sock, packet, (size_t)n + 16, 0, (const struct sockaddr *)&from, from_len);
        }
    }
    if (sock >= 0) close(sock);
    dns_handle = NULL;
    vTaskDelete(NULL);
}

// ---------- Máy chủ web ----------

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
static httpd_handle_t server;

static void url_decode(char *s) {
    char *out = s;
    for (; *s; ++s) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            const char hex[3] = {s[1], s[2], 0};
            *out++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *out++ = *s == '+' ? ' ' : *s;
        }
    }
    *out = 0;
}

// Tham số của URL (GET) hoặc thân dạng form (POST), người gọi free. Không có thì là chuỗi rỗng.
static char *params_of(httpd_req_t *req) {
    const bool post = req->method == HTTP_POST && req->content_len > 0 && req->content_len < 8192;
    const size_t len = post ? req->content_len : httpd_req_get_url_query_len(req);
    char *s = calloc(1, len + 1);
    if (s == NULL) return NULL;
    if (post) {
        for (size_t got = 0; got < len;) {
            const int n = httpd_req_recv(req, s + got, len - got);
            if (n <= 0) {
                s[0] = 0;
                break;
            }
            got += (size_t)n;
        }
    } else if (len > 0) {
        httpd_req_get_url_query_str(req, s, len + 1);
    }
    return s;
}

static bool param(const char *params, const char *key, char *out, size_t size) {
    // Giá trị còn mã hoá %XX dài gấp mấy lần lúc giải mã (tên tiếng Việt), nên giải mã ở bộ đệm riêng rồi mới chép.
    const size_t raw_size = params ? strlen(params) + 1 : 0;
    char *raw = raw_size ? malloc(raw_size) : NULL;
    bool ok = raw != NULL && httpd_query_key_value(params, key, raw, raw_size) == ESP_OK;
    if (ok) {
        url_decode(raw);
        ok = strlcpy(out, raw, size) < size;
        if (!ok) out[0] = 0;
    }
    free(raw);
    return ok;
}

// Tên file hợp lệ: không rỗng, không bắt đầu bằng dấu chấm (file ẩn, "..", dữ liệu của máy), không có dấu gạch chéo.
static bool name_ok(const char *name) {
    if (name[0] == 0 || name[0] == '.' || strlen(name) > 200 || strcmp(name, "System Volume Information") == 0) return false;
    for (const char *c = name; *c; ++c) {
        if (*c == '/' || *c == '\\' || (unsigned char)*c < 0x20) return false;
    }
    return true;
}

// Đường dẫn trên trang web ("/", "/books/x.epub") -> đường dẫn trên máy. false nếu có phần nào không hợp lệ.
static bool card_path(const char *path, char *out, size_t size) {
    char part[256];
    if (path[0] != '/' || strlen(path) + sizeof(SD_MOUNT_POINT) >= size) return false;
    strcpy(out, SD_MOUNT_POINT);
    for (const char *p = path + 1; *p;) {
        const char *slash = strchr(p, '/');
        const size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (n > 0) {
            if (n >= sizeof(part)) return false;
            memcpy(part, p, n);
            part[n] = 0;
            if (!name_ok(part)) return false;
            strcat(out, "/");
            strcat(out, part);
        }
        p += n + (slash ? 1 : 0);
    }
    return true;
}

static esp_err_t reply(httpd_req_t *req, const char *status, const char *text) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t page_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

// Trang không có: ở chế độ điểm phát thì chuyển về trang chính, để cửa sổ đăng nhập mạng của điện thoại mở ra trang này.
static esp_err_t not_found(httpd_req_t *req, httpd_err_code_t error) {
    if (!ap_mode) return reply(req, "404 Not Found", "Not found");
    char ip[20], location[40];
    net_ip(ip, sizeof(ip));
    snprintf(location, sizeof(location), "http://%s/", ip);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", location);
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t status_get(httpd_req_t *req) {
    char ip[20], json[320];
    uint64_t total = 0, unused = 0;
    net_ip(ip, sizeof(ip));
    esp_vfs_fat_info(SD_MOUNT_POINT, &total, &unused);
    snprintf(json, sizeof(json),
             "{\"device\":\"RO-m4p\",\"version\":\"%s\",\"ip\":\"%s\",\"mode\":\"%s\",\"rssi\":%d,\"freeHeap\":%u,\"uptime\":%u,"
             "\"cardTotal\":%llu,\"cardFree\":%llu,\"lang\":\"%s\"}",
             __DATE__, ip, ap_mode ? "AP" : "STA", net_rssi(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
             (unsigned)(esp_timer_get_time() / 1000000), (unsigned long long)total, (unsigned long long)unused, lang_code());
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

// Danh sách một thư mục: [{"name":..,"size":..,"isDirectory":..,"isEpub":..}, ...]. File ẩn không hiện.
static esp_err_t files_get(httpd_req_t *req) {
    char path[300] = "/", full[400], child[700], item[900];
    char *params = params_of(req);
    param(params, "path", path, sizeof(path));
    free(params);
    DIR *dir = card_path(path, full, sizeof(full)) ? opendir(full) : NULL;
    if (dir == NULL) return reply(req, "404 Not Found", "Folder not found");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    bool first = true;
    for (struct dirent *e; (e = readdir(dir)) != NULL;) {
        if (!name_ok(e->d_name)) continue;
        struct stat st = {0};
        snprintf(child, sizeof(child), "%s/%s", full, e->d_name);
        stat(child, &st);
        size_t n = (size_t)snprintf(item, sizeof(item), "%s{\"name\":\"", first ? "" : ",");
        for (const char *c = e->d_name; *c && n < sizeof(item) - 100; ++c) {
            if (*c == '"' || *c == '\\') item[n++] = '\\';
            item[n++] = *c;
        }
        const size_t len = strlen(e->d_name);
        snprintf(item + n, sizeof(item) - n, "\",\"size\":%ld,\"isDirectory\":%s,\"isEpub\":%s}", (long)st.st_size,
                 e->d_type == DT_DIR ? "true" : "false", len > 5 && strcasecmp(e->d_name + len - 5, ".epub") == 0 ? "true" : "false");
        httpd_resp_sendstr_chunk(req, item);
        first = false;
    }
    closedir(dir);
    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t download_get(httpd_req_t *req) {
    char path[300] = "", full[400], header[700];
    char *params = params_of(req);
    param(params, "path", path, sizeof(path));
    free(params);
    struct stat st;
    FILE *f = card_path(path, full, sizeof(full)) && stat(full, &st) == 0 && !S_ISDIR(st.st_mode) ? fopen(full, "rb") : NULL;
    if (f == NULL) return reply(req, "404 Not Found", "File not found");
    // Tên file trong tiêu đề theo RFC 5987, để tên tiếng Việt còn nguyên.
    const char *name = strrchr(path, '/') + 1;
    size_t n = (size_t)snprintf(header, sizeof(header), "attachment; filename*=UTF-8''");
    for (const char *c = name; *c && n < sizeof(header) - 4; ++c) {
        n += (size_t)snprintf(header + n, 4, isalnum((unsigned char)*c) || *c == '.' || *c == '-' || *c == '_' ? "%c" : "%%%02X",
                              (unsigned char)*c);
    }
    const size_t len = strlen(name);
    httpd_resp_set_type(req, len > 5 && strcasecmp(name + len - 5, ".epub") == 0 ? "application/epub+zip" : "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", header);
    char *buf = malloc(16384);
    esp_err_t err = buf ? ESP_OK : ESP_FAIL;
    for (size_t got; err == ESP_OK && (got = fread(buf, 1, 16384, f)) > 0;) err = httpd_resp_send_chunk(req, buf, (ssize_t)got);
    free(buf);
    fclose(f);
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
    return err;
}

// POST /upload?path=<thư mục>&name=<tên>[&overwrite=1], thân là nội dung file. Ghi vào "<tên>.part" rồi đổi tên,
// để file dở dang không thay thế file cũ.
static esp_err_t upload_post(httpd_req_t *req) {
    char path[300] = "/", name[256] = "", flag[4], dir[400], target[700], part[720];
    const size_t query_len = httpd_req_get_url_query_len(req);  // tham số nằm trên URL, thân là nội dung file
    char *params = calloc(1, query_len + 1);
    if (params != NULL && query_len > 0) httpd_req_get_url_query_str(req, params, query_len + 1);
    const bool overwrite = param(params, "overwrite", flag, sizeof(flag));
    param(params, "path", path, sizeof(path));
    param(params, "name", name, sizeof(name));
    free(params);
    struct stat st;
    if (!name_ok(name) || !card_path(path, dir, sizeof(dir)) || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return reply(req, "400 Bad Request", "Bad name or folder");
    }
    snprintf(target, sizeof(target), "%s/%s", dir, name);
    snprintf(part, sizeof(part), "%s.part", target);
    const bool exists = stat(target, &st) == 0;
    if (exists && (!overwrite || S_ISDIR(st.st_mode))) return reply(req, "409 Conflict", "File already exists");
    FILE *f = fopen(part, "wb");
    char *buf = malloc(16384);
    bool ok = f != NULL && buf != NULL;
    const int64_t t0 = esp_timer_get_time();
    int stalls = 0;  // số lần liên tiếp chờ 20 giây mà không có dữ liệu
    for (size_t left = req->content_len; ok && left > 0;) {
        const int n = httpd_req_recv(req, buf, left < 16384 ? left : 16384);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++stalls < 3) continue;
        if (n > 0) stalls = 0;
        ok = n > 0 && fwrite(buf, 1, (size_t)n, f) == (size_t)n;
        if (ok) left -= (size_t)n;
    }
    free(buf);
    if (f != NULL && fclose(f) != 0) ok = false;
    if (ok && exists) ok = remove(target) == 0;
    if (ok) ok = rename(part, target) == 0;
    if (!ok) remove(part);
    ESP_LOGI(TAG, "upload: %u bytes in %d ms, %s", (unsigned)req->content_len, (int)((esp_timer_get_time() - t0) / 1000),
             ok ? "saved" : "FAILED");
    return ok ? reply(req, "200 OK", "File uploaded") : reply(req, "500 Internal Server Error", "Upload failed");
}

// POST /mkdir (path, name), /rename (path, name), /move (path, dest), /delete (path).
static esp_err_t change_post(httpd_req_t *req) {
    char path[300] = "", name[256] = "", dest[300] = "", from[400], to_dir[400], to[700];
    char *params = params_of(req);
    param(params, "path", path, sizeof(path));
    param(params, "name", name, sizeof(name));
    param(params, "dest", dest, sizeof(dest));
    free(params);
    struct stat st;
    const char *uri = req->uri;
    if (!card_path(path, from, sizeof(from))) return reply(req, "400 Bad Request", "Bad path");
    if (strncmp(uri, "/mkdir", 6) == 0) {
        if (!name_ok(name)) return reply(req, "400 Bad Request", "Bad folder name");
        snprintf(to, sizeof(to), "%s/%s", from, name);
        if (stat(to, &st) == 0) return reply(req, "409 Conflict", "Already exists");
        return mkdir(to, 0775) == 0 ? reply(req, "200 OK", "Folder created") : reply(req, "500 Internal Server Error", "Cannot create folder");
    }
    // Các lệnh còn lại cần một mục có thật, không phải gốc thẻ.
    if (strcmp(from, SD_MOUNT_POINT) == 0 || stat(from, &st) != 0) return reply(req, "404 Not Found", "Not found");
    if (strncmp(uri, "/delete", 7) == 0) {
        const bool ok = S_ISDIR(st.st_mode) ? rmdir(from) == 0 : remove(from) == 0;
        return ok ? reply(req, "200 OK", "Deleted")
                  : reply(req, "500 Internal Server Error", S_ISDIR(st.st_mode) ? "Folder is not empty" : "Cannot delete");
    }
    if (strncmp(uri, "/rename", 7) == 0) {
        if (!name_ok(name)) return reply(req, "400 Bad Request", "Bad name");
        snprintf(to, sizeof(to), "%.*s/%s", (int)(strrchr(from, '/') - from), from, name);
    } else {
        if (!card_path(dest, to_dir, sizeof(to_dir)) || stat(to_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return reply(req, "400 Bad Request", "Bad destination folder");
        }
        const size_t from_len = strlen(from);
        if (strncmp(to_dir, from, from_len) == 0 && (to_dir[from_len] == '/' || to_dir[from_len] == 0)) {
            return reply(req, "400 Bad Request", "Cannot move a folder into itself");
        }
        snprintf(to, sizeof(to), "%s%s", to_dir, strrchr(from, '/'));
    }
    if (stat(to, &st) == 0) return reply(req, "409 Conflict", "Target already exists");
    return rename(from, to) == 0 ? reply(req, "200 OK", "Done") : reply(req, "500 Internal Server Error", "Cannot rename or move");
}

bool net_server_start(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 12288;
    config.max_uri_handlers = 12;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 20;
    config.send_wait_timeout = 20;
    if (httpd_start(&server, &config) != ESP_OK) {
        server = NULL;
        return false;
    }
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_get},
        {.uri = "/files", .method = HTTP_GET, .handler = page_get},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/api/files", .method = HTTP_GET, .handler = files_get},
        {.uri = "/download", .method = HTTP_GET, .handler = download_get},
        {.uri = "/upload", .method = HTTP_POST, .handler = upload_post},
        {.uri = "/mkdir", .method = HTTP_POST, .handler = change_post},
        {.uri = "/rename", .method = HTTP_POST, .handler = change_post},
        {.uri = "/move", .method = HTTP_POST, .handler = change_post},
        {.uri = "/delete", .method = HTTP_POST, .handler = change_post},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) httpd_register_uri_handler(server, &routes[i]);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found);
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(NET_HOSTNAME);
        mdns_instance_name_set("RO-m4p");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    if (ap_mode) {
        dns_run = true;
        xTaskCreate(dns_task, "dns", 4096, NULL, 5, &dns_handle);
    }
    ESP_LOGI(TAG, "web server started, %s mode, internal heap free %u KB", ap_mode ? "hotspot" : "station",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    return true;
}

void net_stop(void) {
    dns_run = false;
    for (int i = 0; i < 30 && dns_handle != NULL; ++i) vTaskDelay(pdMS_TO_TICKS(100));
    if (server != NULL) {
        httpd_stop(server);
        mdns_free();
        server = NULL;
    }
    if (started) {
        joined = false;
        esp_wifi_disconnect();
        esp_wifi_stop();
        esp_wifi_deinit();
        started = ap_mode = false;
    }
    ESP_LOGI(TAG, "wifi off");
}
