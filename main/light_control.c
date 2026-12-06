#include "light_control.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <math.h>
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static SemaphoreHandle_t lock;
static void (*output)(bool);
static uint16_t schedule[2];
static bool synced, manual, requested_on, lights_on;
static const char *TAG = "light_control";
extern const unsigned char page_start[] asm("_binary_index_html_start");
extern const unsigned char page_end[] asm("_binary_index_html_end");

// Caller holds lock. Equal times disable the automatic ON interval.
static void apply_state(void)
{
    bool on = false;
    time_t now = time(NULL);
    struct tm local;
    if (synced && now != (time_t)-1 && localtime_r(&now, &local)) {
        int minute = local.tm_hour * 60 + local.tm_min;
        bool scheduled = schedule[0] < schedule[1]
            ? minute >= schedule[0] && minute < schedule[1]
            : schedule[0] > schedule[1] &&
              (minute >= schedule[0] || minute < schedule[1]);
        on = manual ? requested_on : scheduled;
    }
    if (on != lights_on) {
        output(on);
        lights_on = on;
        ESP_LOGI(TAG, "Lights %s (%s)", on ? "ON" : "OFF", manual ? "manual" : "automatic");
    }
}

void light_control_time_ready(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    synced = true;
    apply_state();
    xSemaphoreGive(lock);
}

static void controller_task(void *arg)
{
    (void)arg;
    while (1) {
        xSemaphoreTake(lock, portMAX_DELAY);
        apply_state();
        if (synced) {
            time_t now = time(NULL);
            struct tm local;
            char text[48];
            if (localtime_r(&now, &local) &&
                strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S %Z", &local)) {
                ESP_LOGI(TAG, "Current IST time: %s", text);
            }
        }
        xSemaphoreGive(lock);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static esp_err_t page_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, (const char *)page_start, page_end - page_start);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    char date[48] = "Waiting for NTP", response[512];
    cJSON *json = cJSON_CreateObject();
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not read status");
    xSemaphoreTake(lock, portMAX_DELAY);
    if (synced) {
        time_t now = time(NULL);
        struct tm local;
        if (localtime_r(&now, &local)) {
            strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S IST", &local);
        }
    }
    bool ok = cJSON_AddStringToObject(json, "time", date) &&
              cJSON_AddBoolToObject(json, "synced", synced) &&
              cJSON_AddBoolToObject(json, "manual", manual) &&
              cJSON_AddBoolToObject(json, "lights_on", lights_on) &&
              cJSON_AddNumberToObject(json, "on", schedule[0]) &&
              cJSON_AddNumberToObject(json, "off", schedule[1]);
    xSemaphoreGive(lock);
    ok = ok && cJSON_AddStringToObject(json, "firmware_version", esp_app_get_description()->version) &&
         cJSON_PrintPreallocated(json, response, sizeof(response), false);
    cJSON_Delete(json);
    if (!ok) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not read status");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, response);
}

static bool valid_minute(const cJSON *item)
{
    return cJSON_IsNumber(item) && isfinite(item->valuedouble) &&
           item->valuedouble >= 0 && item->valuedouble < 1440 &&
           item->valuedouble == item->valueint;
}

static esp_err_t settings_handler(httpd_req_t *req)
{
    char body[128], content_type[64];
    // Only JSON mutations are accepted; no cross-origin access is enabled.
    if (httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/json") != 0 ||
        req->content_len == 0 || req->content_len >= sizeof(body)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected a small JSON request");
    }
    size_t received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, body + received, req->content_len - received);
        if (count <= 0) {
            if (count == HTTPD_SOCK_ERR_TIMEOUT) {
                httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timed out");
            }
            return ESP_FAIL;
        }
        received += count;
    }
    body[received] = '\0';
    cJSON *json = cJSON_ParseWithOpts(body, NULL, true);
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(json, "on");
    const cJSON *off = cJSON_GetObjectItemCaseSensitive(json, "off");
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(json, "manual");
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(json, "lights_on");
    bool save_schedule = strcmp(req->uri, "/api/schedule") == 0;
    if (!cJSON_IsObject(json) ||
        (save_schedule ? !(valid_minute(on) && valid_minute(off))
                       : !(cJSON_IsBool(mode) && cJSON_IsBool(state)))) {
        cJSON_Delete(json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid settings");
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (save_schedule) {
        uint16_t updated[] = {on->valueint, off->valueint};
        if (memcmp(schedule, updated, sizeof(schedule)) != 0) {
            nvs_handle_t handle;
            err = nvs_open("lights", NVS_READWRITE, &handle);
            if (err == ESP_OK) {
                err = nvs_set_blob(handle, "schedule", updated, sizeof(updated));
                if (err == ESP_OK) err = nvs_commit(handle);
                nvs_close(handle);
            }
            if (err == ESP_OK) memcpy(schedule, updated, sizeof(schedule));
        }
    } else if (!synced && cJSON_IsTrue(mode) && cJSON_IsTrue(state)) {
        xSemaphoreGive(lock);
        cJSON_Delete(json);
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "Wait for NTP synchronization before turning lights ON");
    } else {
        manual = cJSON_IsTrue(mode);
        requested_on = cJSON_IsTrue(state);
    }
    apply_state();
    xSemaphoreGive(lock);
    cJSON_Delete(json);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not save schedule");
    return status_handler(req);
}

esp_err_t light_control_start(void (*set_output)(bool), int on_minute, int off_minute)
{
    output = set_output;
    schedule[0] = on_minute % 1440;
    schedule[1] = off_minute % 1440;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("lights", NVS_READONLY, &handle);
    if (err == ESP_OK) {
        uint16_t saved[2];
        size_t size = sizeof(saved);
        err = nvs_get_blob(handle, "schedule", saved, &size);
        if (err == ESP_OK && size == sizeof(saved) && saved[0] < 1440 && saved[1] < 1440) {
            memcpy(schedule, saved, sizeof(saved));
        }
        nvs_close(handle);
    }
    lock = xSemaphoreCreateMutex();
    if (!lock) return ESP_ERR_NO_MEM;
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    err = httpd_start(&server, &config);
    if (err != ESP_OK) return err;
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/schedule", .method = HTTP_POST, .handler = settings_handler},
        {.uri = "/api/control", .method = HTTP_POST, .handler = settings_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        err = httpd_register_uri_handler(server, &routes[i]);
        if (err != ESP_OK) { httpd_stop(server); return err; }
    }
    if (xTaskCreate(controller_task, "light_control", 4096, NULL, 5, NULL) != pdPASS) {
        httpd_stop(server);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Web controls ready on HTTP port 80");
    return ESP_OK;
}
