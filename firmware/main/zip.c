#include "zip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "miniz.h"  // tinfl nằm trong ROM của chip

static const char *TAG = "zip";
static FILE *zf;
static uint8_t *cd;  // mục lục trung tâm
static uint32_t cd_size;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

void zip_close(void) {
    if (zf) fclose(zf);
    zf = NULL;
    free(cd);
    cd = NULL;
    cd_size = 0;
}

bool zip_open(const char *path) {
    zip_close();
    zf = fopen(path, "rb");
    if (zf == NULL) return false;
    fseek(zf, 0, SEEK_END);
    const long size = ftell(zf);
    // Bản ghi kết thúc nằm trong 22 byte + chú thích (tối đa 65535 byte) cuối file.
    const long tail_len = size < 65557 ? size : 65557;
    uint8_t *tail = malloc((size_t)tail_len);
    long i = -1;
    if (tail != NULL && fseek(zf, size - tail_len, SEEK_SET) == 0 && fread(tail, 1, (size_t)tail_len, zf) == (size_t)tail_len) {
        for (i = tail_len - 22; i >= 0 && rd32(tail + i) != 0x06054b50; --i) {
        }
    }
    uint32_t cd_offset = 0;
    if (i >= 0) {
        cd_size = rd32(tail + i + 12);
        cd_offset = rd32(tail + i + 16);
    }
    free(tail);
    if (i >= 0 && cd_size > 0 && cd_size < 4 * 1024 * 1024) cd = malloc(cd_size);
    if (cd == NULL || fseek(zf, (long)cd_offset, SEEK_SET) != 0 || fread(cd, 1, cd_size, zf) != cd_size) {
        ESP_LOGW(TAG, "%s: not a ZIP file or directory unreadable", path);
        zip_close();
        return false;
    }
    return true;
}

bool zip_find(const char *name, zip_entry_t *entry) {
    const size_t len = strlen(name);
    const uint8_t *p = cd, *end = cd + cd_size;
    while (p + 46 <= end && rd32(p) == 0x02014b50) {
        const size_t n = rd16(p + 28);
        if (n == len && p + 46 + n <= end && memcmp(p + 46, name, len) == 0) {
            entry->method = rd16(p + 10);
            entry->comp_size = rd32(p + 20);
            entry->size = rd32(p + 24);
            entry->offset = rd32(p + 42);
            return true;
        }
        p += 46 + n + rd16(p + 30) + rd16(p + 32);
    }
    return false;
}

#define IN_SIZE 4096

static bool extract(const zip_entry_t *entry, bool (*sink)(const uint8_t *, size_t, void *), void *ctx, uint8_t *in) {
    uint8_t header[30];
    if (fseek(zf, (long)entry->offset, SEEK_SET) != 0 || fread(header, 1, 30, zf) != 30 || rd32(header) != 0x04034b50 ||
        fseek(zf, rd16(header + 26) + rd16(header + 28), SEEK_CUR) != 0) {
        return false;
    }
    uint32_t remaining = entry->comp_size;
    if (entry->method == 0) {
        while (remaining > 0) {
            const size_t n = fread(in, 1, remaining < IN_SIZE ? remaining : IN_SIZE, zf);
            if (n == 0 || !sink(in, n, ctx)) return false;
            remaining -= (uint32_t)n;
        }
        return true;
    }
    if (entry->method != 8) return false;

    tinfl_decompressor *inflator = malloc(sizeof(tinfl_decompressor));
    uint8_t *dict = malloc(TINFL_LZ_DICT_SIZE);
    bool ok = false;
    if (inflator != NULL && dict != NULL) {
        tinfl_init(inflator);
        const uint8_t *in_ptr = in;
        size_t in_avail = 0, dict_ofs = 0;
        for (;;) {
            if (in_avail == 0 && remaining > 0) {
                in_avail = fread(in, 1, remaining < IN_SIZE ? remaining : IN_SIZE, zf);
                if (in_avail == 0) break;
                remaining -= (uint32_t)in_avail;
                in_ptr = in;
            }
            size_t in_n = in_avail, out_n = TINFL_LZ_DICT_SIZE - dict_ofs;
            const tinfl_status status = tinfl_decompress(inflator, in_ptr, &in_n, dict, dict + dict_ofs, &out_n,
                                                         remaining > 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0);
            in_ptr += in_n;
            in_avail -= in_n;
            if (out_n > 0 && !sink(dict + dict_ofs, out_n, ctx)) break;
            dict_ofs = (dict_ofs + out_n) & (TINFL_LZ_DICT_SIZE - 1);
            if (status == TINFL_STATUS_DONE) {
                ok = true;
                break;
            }
            if (status < TINFL_STATUS_DONE) break;
        }
    }
    free(inflator);
    free(dict);
    return ok;
}

bool zip_extract(const zip_entry_t *entry, bool (*sink)(const uint8_t *, size_t, void *), void *ctx) {
    // Bộ đệm riêng và trả lại vị trí đọc của file, để một lần giải nén lồng bên trong không làm hỏng lần bên ngoài.
    const long saved = ftell(zf);
    uint8_t *in = malloc(IN_SIZE);
    const bool ok = in != NULL && extract(entry, sink, ctx, in);
    free(in);
    fseek(zf, saved, SEEK_SET);
    return ok;
}

typedef struct {
    char *data;
    size_t len, cap;
} mem_t;

static bool mem_sink(const uint8_t *data, size_t len, void *ctx) {
    mem_t *m = ctx;
    if (m->len + len > m->cap) return false;
    memcpy(m->data + m->len, data, len);
    m->len += len;
    return true;
}

char *zip_read_all(const char *name, size_t max_size) {
    zip_entry_t e;
    if (!zip_find(name, &e) || e.size > max_size) return NULL;
    mem_t m = {.data = malloc(e.size + 1), .cap = e.size};
    if (m.data == NULL) return NULL;
    if (!zip_extract(&e, mem_sink, &m)) {
        free(m.data);
        return NULL;
    }
    m.data[m.len] = 0;
    return m.data;
}
