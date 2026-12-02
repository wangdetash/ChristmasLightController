#include <string.h>

#include "driver/gpio.h"
#include "nvs_flash.h"

#include "esp_event.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_crt_bundle.h"
#include "esp_https_ota.h"
#include "esp_system.h"

#include "esp_ota_ops.h"

#include "wifi_provisioning/manager.h"
#include "wifi_provisioning/scheme_ble.h"

#include "esp_app_desc.h"

#include <stdlib.h>
#include <time.h>
#include "esp_netif_sntp.h"

#define WIFI_CONNECTED_BIT BIT0

#define FIRMWARE_URL \
    "https://github.com/wangdetash/ChristmasLightController/releases/latest/download/Christmas_light_controller.bin"

/* Change these to match your board and LED wiring. */
#define BLINK_GPIO_BOARD GPIO_NUM_2
#define BLINK_GPIO_PIN1 GPIO_NUM_5
#define BLINK_GPIO_PIN2 GPIO_NUM_18
#define BLINK_GPIO_PIN3 GPIO_NUM_19
#define LED_ON_LEVEL 1
#define LED_OFF_LEVEL (!LED_ON_LEVEL)
#define LIGHTS_ON_MINUTE (18 * 60 + 00)
#define LIGHTS_OFF_MINUTE (24 * 60 + 00)
#define SCHEDULE_CHECK_INTERVAL_MS 1000

static const char *TAG = "christmas_controller";
static EventGroupHandle_t s_wifi_event_group;


static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;
    if (event_base == WIFI_PROV_EVENT && event_id == WIFI_PROV_END) {
        ESP_LOGI(TAG, "Provisioning completed");
        wifi_prov_mgr_deinit();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_err_t err = esp_wifi_connect();
        if (err == ESP_ERR_WIFI_SSID) {
            ESP_LOGI(TAG, "No saved SSID; waiting for provisioning");
        } else if (err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(err));
        }
    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "Wi-Fi disconnected; retrying");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;

        ESP_LOGI(TAG, "Connected. IP address: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void)
{
    s_wifi_event_group = xEventGroupCreate();
    configASSERT(s_wifi_event_group != NULL);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_config));

    ESP_ERROR_CHECK(esp_event_handler_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));

    ESP_ERROR_CHECK(esp_event_handler_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_prov_mgr_config_t prov_config = {
        .scheme = wifi_prov_scheme_ble,
        .scheme_event_handler =
            WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM,
    };

    ESP_ERROR_CHECK(esp_event_handler_register(
    WIFI_PROV_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));

    ESP_ERROR_CHECK(wifi_prov_mgr_init(prov_config));

    bool provisioned = false;
    ESP_ERROR_CHECK(wifi_prov_mgr_is_provisioned(&provisioned));

    if (!provisioned) {
        const char *service_name = "ChristmasLight";
        const char *proof_of_possession = "christmas-test";

        ESP_LOGI(TAG, "Starting BLE provisioning");

        ESP_ERROR_CHECK(wifi_prov_mgr_start_provisioning(
            WIFI_PROV_SECURITY_1,
            proof_of_possession,
            service_name,
            NULL));
    } else {
        ESP_LOGI(TAG, "Wi-Fi credentials already provisioned");

        wifi_prov_mgr_deinit();

        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());
    }
}

static void perform_fota(const char *firmware_url)
{
    esp_http_client_config_t http_config = {
        .url = firmware_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size_tx = 4096,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_https_ota_handle_t ota_handle = NULL;

    ESP_LOGI(TAG, "Checking firmware at %s", firmware_url);
    ESP_LOGI(TAG, "OTA HTTP TX buffer: %d bytes", http_config.buffer_size_tx);
    esp_err_t err = esp_https_ota_begin(&ota_config, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start OTA: %s", esp_err_to_name(err));
        return;
    }

    esp_app_desc_t candidate = {0};

    err = esp_https_ota_get_img_desc(ota_handle, &candidate);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not read firmware information: %s",
                 esp_err_to_name(err));
        esp_https_ota_abort(ota_handle);
        return;
    }

    const esp_app_desc_t *running = esp_app_get_description();

    ESP_LOGI(TAG, "Running version: %s", running->version);
    ESP_LOGI(TAG, "Available version: %s", candidate.version);

    if (strncmp(candidate.project_name, running->project_name,
                sizeof(candidate.project_name)) != 0) {
        ESP_LOGE(TAG, "Firmware belongs to a different project");
        esp_https_ota_abort(ota_handle);
        return;
    }

    if (strncmp(candidate.version, running->version,
                sizeof(candidate.version)) == 0) {
        ESP_LOGI(TAG, "This firmware version is already installed");
        esp_https_ota_abort(ota_handle);
        return;
    }

    ESP_LOGI(TAG, "Downloading firmware");

    do {
        err = esp_https_ota_perform(ota_handle);
    } while (err == ESP_ERR_HTTPS_OTA_IN_PROGRESS);

    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(ota_handle)) {
        ESP_LOGE(TAG, "Firmware download failed or was incomplete: %s",
                 esp_err_to_name(err));
        esp_https_ota_abort(ota_handle);
        return;
    }

    err = esp_https_ota_finish(ota_handle);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Update installed. Restarting...");
        esp_restart();
    } else {
        ESP_LOGE(TAG, "Could not finish OTA: %s", esp_err_to_name(err));
    }
}

static void confirm_running_firmware(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;

    if (running == NULL) {
        ESP_LOGE(TAG, "Could not identify the running partition");
        return;
    }

    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "New firmware started; confirming it as valid");

        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to confirm firmware: %s",
                     esp_err_to_name(err));
        }
    }
}

static void initialize_time(void)
{
    // POSIX timezone notation: IST is UTC+05:30.
    if (setenv("TZ", "IST-5:30", 1) != 0) {
        ESP_LOGE(TAG, "Could not configure IST timezone");
        abort();
    }
    tzset();

    esp_sntp_config_t config =
        ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");

    ESP_ERROR_CHECK(esp_netif_sntp_init(&config));

    ESP_LOGI(TAG, "Synchronizing with pool.ntp.org; lights remain OFF");
    esp_err_t err;
    while ((err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000))) != ESP_OK) {
        if (err != ESP_ERR_TIMEOUT) {
            ESP_ERROR_CHECK(err);
        }
        ESP_LOGW(TAG, "Waiting for NTP time; lights remain OFF...");
    }

    ESP_LOGI(TAG, "NTP time synchronized");
}

static void set_lights(bool on)
{
    const int level = on ? LED_ON_LEVEL : LED_OFF_LEVEL;
    ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_BOARD, level));
    ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_PIN1, level));
    ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_PIN2, level));
    ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_PIN3, level));
}

static void light_schedule_task(void *arg)
{
    (void)arg;
    bool lights_on = false;
    ESP_LOGI(TAG, "Daily schedule: ON 18:00, OFF 23:00 IST");

    // This task is started only after the first successful NTP sync.
    // Reevaluate the interval so booting mid-schedule and NTP corrections work.
    while (1) {
        time_t now = time(NULL);
        struct tm local_time;
        bool should_be_on = false;

        if (now != (time_t)-1 && localtime_r(&now, &local_time) != NULL) {
            const int minute = local_time.tm_hour * 60 + local_time.tm_min;
           
            should_be_on = minute >= LIGHTS_ON_MINUTE &&
                           minute < LIGHTS_OFF_MINUTE;
            char formatted[64];
            strftime(formatted, sizeof(formatted),
                     "%Y-%m-%d %H:%M:%S %Z", &local_time);
            ESP_LOGI(TAG, "Current IST time: %s", formatted);
        } else {
            ESP_LOGW(TAG, "Cannot read current time; keeping lights OFF");
        }

        if (should_be_on != lights_on) {
            set_lights(should_be_on);
            lights_on = should_be_on;
            ESP_LOGI(TAG, "Scheduled lights %s", lights_on ? "ON" : "OFF");
        }

        vTaskDelay(pdMS_TO_TICKS(SCHEDULE_CHECK_INTERVAL_MS));
    }
}

void app_main(void)
{

    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    const gpio_config_t led_config_board = {
        .pin_bit_mask = (1ULL << BLINK_GPIO_BOARD) | (1ULL << BLINK_GPIO_PIN1) |
                        (1ULL << BLINK_GPIO_PIN2) | (1ULL << BLINK_GPIO_PIN3),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    // Preload OFF before enabling the output drivers.
    set_lights(false);

    ESP_ERROR_CHECK(gpio_config(&led_config_board));
    
    confirm_running_firmware();

    wifi_init_sta();

    ESP_LOGI(TAG, "Waiting for Wi-Fi connection");
    xEventGroupWaitBits(s_wifi_event_group,
                        WIFI_CONNECTED_BIT,
                        pdFALSE,
                        pdTRUE,
                        portMAX_DELAY);

    initialize_time();
    // Keep scheduling active even while the OTA request is in progress.
    if (xTaskCreate(light_schedule_task, "light_schedule", 4096, NULL,
                    5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not start light scheduler; lights remain OFF");
        return;
    }
    perform_fota(FIRMWARE_URL);
}
