#include "side_link.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cluster_ota.h"
#include "cluster_wireless.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "side_display.h"

static const char *TAG = "side_link";

void side_link_report_view(cluster_display_target_t self,
                           cluster_display_view_t view)
{
    const cluster_display_mode_t mode = {.target = self, .view = view};
    uint8_t payload[CLUSTER_DISPLAY_MODE_PAYLOAD_SIZE];
    if (cluster_display_mode_encode(&mode, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_DISPLAY_MODE, payload,
                                      sizeof(payload));
    }
}

static uint8_t *read_card(const char *path, size_t size)
{
    struct stat info;
    if (stat(path, &info) != 0 || (size_t)info.st_size != size) return NULL;
    uint8_t *data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!data) return NULL;
    FILE *file = fopen(path, "rb");
    const size_t read = file ? fread(data, 1, size, file) : 0U;
    if (file) fclose(file);
    if (read != size) {
        heap_caps_free(data);
        return NULL;
    }
    return data;
}

static void write_card(const char *theme, const char *path, const uint8_t *data,
                       size_t size)
{
    char directory[96];
    snprintf(directory, sizeof(directory), "%s/themes", SIDE_SD_MOUNT_POINT);
    mkdir(directory, 0775);
    snprintf(directory, sizeof(directory), "%s/themes/%s", SIDE_SD_MOUNT_POINT,
             theme);
    if (mkdir(directory, 0775) != 0 && errno != EEXIST) return; /* no card */
    FILE *file = fopen(path, "wb");
    if (!file) return;
    const bool ok = fwrite(data, 1, size, file) == size;
    fclose(file);
    if (!ok) remove(path);
    else ESP_LOGI(TAG, "Saved %s to the SD card", path);
}

static uint8_t *download(const char *theme, const char *name, size_t size)
{
    if (!cluster_wireless_ready()) return NULL;
    char url[160];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER
             "/api/theme/file?theme=%s&name=%s", theme, name);
    const esp_http_client_config_t config = {.url = url, .timeout_ms = 10000};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;
    uint8_t *data = NULL;
    if (esp_http_client_open(client, 0) == ESP_OK &&
        esp_http_client_fetch_headers(client) >= 0 &&
        esp_http_client_get_status_code(client) == 200) {
        data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        size_t total = 0U;
        while (data && total < size) {
            const int read = esp_http_client_read(client, (char *)data + total,
                                                  (int)(size - total));
            if (read <= 0) break;
            total += (size_t)read;
        }
        if (data && total != size) {
            ESP_LOGW(TAG, "%s/%s: got %u of %u bytes", theme, name,
                     (unsigned)total, (unsigned)size);
            heap_caps_free(data);
            data = NULL;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return data;
}

/* The P4's checksum of its copy, so a stale card copy is replaced after a
 * theme update; false when the P4 cannot be asked. */
static bool p4_crc(const char *theme, const char *name, uint32_t *crc)
{
    if (!cluster_wireless_ready()) return false;
    char url[176];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER
             "/api/theme/file?theme=%s&name=%s&crc=1", theme, name);
    const esp_http_client_config_t config = {.url = url, .timeout_ms = 4000};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    char body[64] = {0};
    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK &&
        esp_http_client_fetch_headers(client) >= 0 &&
        esp_http_client_get_status_code(client) == 200) {
        const int read = esp_http_client_read(client, body, sizeof(body) - 1);
        const char *field = read > 0 ? strstr(body, "\"crc\":") : NULL;
        if (field) {
            *crc = (uint32_t)strtoul(field + 6, NULL, 10);
            ok = true;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ok;
}

/* A card copy shows at once; this checks it against the P4's afterwards
 * (the P4 checksums 460 KB, which held a theme switch dark), and refreshes
 * the card when the P4 has a newer one, for the next switch or restart. */
typedef struct {
    char theme[24];
    char name[40];
    size_t size;
    uint32_t crc;
} theme_check_t;

#define THEME_CHECK_DELAY_MS 3000
static QueueHandle_t theme_checks;

static void theme_check_task(void *argument)
{
    (void)argument;
    theme_check_t check;
    for (;;) {
        if (xQueueReceive(theme_checks, &check, portMAX_DELAY) != pdTRUE) continue;
        vTaskDelay(pdMS_TO_TICKS(THEME_CHECK_DELAY_MS));
        uint32_t latest;
        if (!p4_crc(check.theme, check.name, &latest) || latest == check.crc) continue;
        uint8_t *data = download(check.theme, check.name, check.size);
        if (!data) continue;
        char path[128];
        snprintf(path, sizeof(path), "%s/themes/%s/%s", SIDE_SD_MOUNT_POINT, check.theme, check.name);
        ESP_LOGI(TAG, "%s/%s changed on the P4; card updated for next time", check.theme, check.name);
        write_card(check.theme, path, data, check.size);
        heap_caps_free(data);
    }
}

static void check_later(const char *theme, const char *name, const uint8_t *data, size_t size)
{
    if (!theme_checks) {
        theme_checks = xQueueCreate(4, sizeof(theme_check_t));
        if (!theme_checks) return;
        if (xTaskCreate(theme_check_task, "theme_check", 4096, NULL, 2, NULL) != pdPASS) {
            vQueueDelete(theme_checks);
            theme_checks = NULL;
            return;
        }
    }
    theme_check_t check = {.size = size, .crc = esp_rom_crc32_le(0U, data, size)};
    strlcpy(check.theme, theme, sizeof(check.theme));
    strlcpy(check.name, name, sizeof(check.name));
    xQueueSend(theme_checks, &check, 0);
}

uint8_t *side_link_theme_file(const char *theme, const char *name, size_t size)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/themes/%s/%s", SIDE_SD_MOUNT_POINT, theme,
             name);
    uint8_t *data = read_card(path, size);
    if (data) {
        check_later(theme, name, data, size);
        return data;
    }
    data = download(theme, name, size);
    if (data) {
        ESP_LOGI(TAG, "Downloaded %s/%s from the P4", theme, name);
        write_card(theme, path, data, size);
    }
    return data;
}

static void post_diagnostics(const char *board, const char *text)
{
    if (!cluster_wireless_ready()) return;
    char url[64];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER "/api/diag?board=%s",
             board);
    const esp_http_client_config_t config = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 2000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return;
    esp_http_client_set_post_field(client, text, (int)strlen(text));
    esp_http_client_perform(client);
    esp_http_client_cleanup(client);
}

static void diagnostics_task(void *argument)
{
    const char *board = argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        char render[96];
        side_display_render_summary(render, sizeof(render));
        cluster_wireless_stats_t link;
        cluster_wireless_get_stats(&link);
        char text[256];
        snprintf(text, sizeof(text),
                 "view %u; internal %u free (lowest %u), PSRAM %u free; %s; P4 lost %u, "
                 "wifi drops %u (last reason %u), silence resets %u, "
                 "queue drops %u",
                 (unsigned)side_pages_current_view(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), render,
                 (unsigned)side_pages_center_lost_count(),
                 (unsigned)link.disconnects, (unsigned)link.last_reason,
                 (unsigned)link.silence_resets, (unsigned)link.queue_drops);
        ESP_LOGI(TAG, "%s", text);
        post_diagnostics(board, text);
    }
}

void side_link_start_diagnostics(const char *board)
{
    xTaskCreate(diagnostics_task, "diagnostics", 4096, (void *)board, 1, NULL);
}
