#include "theme_service.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp/esp-bsp.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"

#define THEME_FILE_MAX_BYTES (2U * 1024U * 1024U)
#define THEME_CHUNK_BYTES 4096U
#define THEME_NAME_MAX 40U

static const char *TAG = "theme_service";

/* Names are a single path component: letters, digits, '_', '-', '.'. */
static bool name_ok(const char *name)
{
    const size_t length = strlen(name);
    if (length == 0U || length > THEME_NAME_MAX || strstr(name, "..")) {
        return false;
    }
    for (const char *c = name; *c; ++c) {
        const bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                        (*c >= '0' && *c <= '9') || *c == '_' || *c == '-' ||
                        *c == '.';
        if (!ok) return false;
    }
    return true;
}

static int file_path(char *output, size_t size, const char *theme,
                     const char *name)
{
    return snprintf(output, size, "%s/themes/%s/%s", BSP_SD_MOUNT_POINT, theme,
                    name);
}

/* Reads ?theme=..&name=.. and builds the file path. */
static esp_err_t request_path(httpd_req_t *request, char *path, size_t size)
{
    char query[128];
    char theme[THEME_NAME_MAX + 1];
    char name[THEME_NAME_MAX + 1];
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "theme", theme, sizeof(theme)) != ESP_OK ||
        httpd_query_key_value(query, "name", name, sizeof(name)) != ESP_OK ||
        !name_ok(theme) || !name_ok(name)) {
        return ESP_ERR_INVALID_ARG;
    }
    const int length = file_path(path, size, theme, name);
    return length > 0 && (size_t)length < size ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

static esp_err_t make_parent_dirs(const char *path)
{
    char directory[128];
    snprintf(directory, sizeof(directory), "%s/themes", BSP_SD_MOUNT_POINT);
    mkdir(directory, 0775);
    strlcpy(directory, path, sizeof(directory));
    char *slash = strrchr(directory, '/');
    if (!slash) return ESP_FAIL;
    *slash = '\0';
    if (mkdir(directory, 0775) != 0 && errno != EEXIST) return ESP_FAIL;
    return ESP_OK;
}

static esp_err_t upload_handler(httpd_req_t *request)
{
    char path[160];
    if (request_path(request, path, sizeof(path)) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "theme and name required");
    }
    if (request->content_len == 0U ||
        request->content_len > THEME_FILE_MAX_BYTES) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "file too large");
    }
    if (make_parent_dirs(path) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "no SD card");
    }
    char temporary[168];
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    FILE *file = fopen(temporary, "wb");
    if (!file) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "cannot write SD card");
    }
    static char chunk[THEME_CHUNK_BYTES];
    size_t remaining = request->content_len;
    while (remaining > 0U) {
        const int received = httpd_req_recv(
            request, chunk, remaining < sizeof(chunk) ? remaining : sizeof(chunk));
        if (received == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (received <= 0 || fwrite(chunk, 1, (size_t)received, file) !=
                                 (size_t)received) {
            fclose(file);
            remove(temporary);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "upload interrupted");
        }
        remaining -= (size_t)received;
    }
    fclose(file);
    remove(path);
    if (rename(temporary, path) != 0) {
        remove(temporary);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "cannot store file");
    }
    ESP_LOGI(TAG, "Stored %s (%u bytes)", path, (unsigned)request->content_len);
    char reply[64];
    snprintf(reply, sizeof(reply), "{\"ok\":true,\"size\":%u}",
             (unsigned)request->content_len);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, reply);
}

static esp_err_t download_handler(httpd_req_t *request)
{
    char path[160];
    if (request_path(request, path, sizeof(path)) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "theme and name required");
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        httpd_resp_send_404(request);
        return ESP_OK;
    }
    char query[128];
    char unused[4];
    static char chunk[THEME_CHUNK_BYTES];
    size_t read;
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "crc", unused, sizeof(unused)) == ESP_OK) {
        /* Lets a side display check its cached copy without downloading. */
        uint32_t crc = 0U;
        size_t size = 0U;
        while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0U) {
            crc = esp_rom_crc32_le(crc, (const uint8_t *)chunk, read);
            size += read;
        }
        fclose(file);
        char reply[64];
        snprintf(reply, sizeof(reply), "{\"size\":%u,\"crc\":%lu}",
                 (unsigned)size, (unsigned long)crc);
        httpd_resp_set_type(request, "application/json");
        return httpd_resp_sendstr(request, reply);
    }
    /* The radio app ships on the card too, so the head unit's browser can
     * download and install updates from the dash. */
    const char *extension = strrchr(path, '.');
    if (extension && strcmp(extension, ".apk") == 0) {
        httpd_resp_set_type(request, "application/vnd.android.package-archive");
        httpd_resp_set_hdr(request, "Content-Disposition", "attachment; filename=\"MackoDash.apk\"");
    } else {
        httpd_resp_set_type(request, "application/octet-stream");
    }
    esp_err_t error = ESP_OK;
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0U) {
        error = httpd_resp_send_chunk(request, chunk, (ssize_t)read);
        if (error != ESP_OK) break;
    }
    fclose(file);
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    return error;
}

esp_err_t theme_service_register(httpd_handle_t server)
{
    const httpd_uri_t handlers[] = {
        {.uri = "/api/theme/file", .method = HTTP_POST, .handler = upload_handler},
        {.uri = "/api/theme/file", .method = HTTP_GET, .handler = download_handler},
    };
    for (size_t index = 0; index < sizeof(handlers) / sizeof(handlers[0]);
         ++index) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &handlers[index]),
                            TAG, "register theme URI");
    }
    return ESP_OK;
}

esp_err_t theme_service_load_rgb565(const char *theme, const char *name,
                                    uint32_t width, uint32_t height,
                                    lv_image_dsc_t *image)
{
    char path[160];
    file_path(path, sizeof(path), theme, name);
    const size_t size = (size_t)width * height * 2U;
    FILE *file = fopen(path, "rb");
    if (!file) {
        ESP_LOGW(TAG, "%s is not on the SD card", path);
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t *pixels = heap_caps_aligned_alloc(128, (size + 127U) & ~(size_t)127U,
                                              MALLOC_CAP_SPIRAM);
    if (!pixels) {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }
    const size_t read = fread(pixels, 1, size, file);
    fclose(file);
    if (read != size) {
        heap_caps_free(pixels);
        ESP_LOGW(TAG, "%s is %u bytes, expected %u", path, (unsigned)read,
                 (unsigned)size);
        return ESP_ERR_INVALID_SIZE;
    }
    *image = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = width,
            .h = height,
            .stride = width * 2U,
        },
        .data_size = size,
        .data = pixels,
    };
    return ESP_OK;
}
