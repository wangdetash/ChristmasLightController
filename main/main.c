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

#include "credentials.h"

#define WIFI_CONNECTED_BIT BIT0

/* Change these to match your board and LED wiring. */
#define BLINK_GPIO_BOARD GPIO_NUM_2
#define BLINK_GPIO_PIN1 GPIO_NUM_5
#define LED_ON_LEVEL 1
#define BLINK_INTERVAL_MS 500

static const char *TAG = "christmas_controller";
static EventGroupHandle_t s_wifi_event_group;


static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        ESP_ERROR_CHECK(esp_wifi_connect());
    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_DISCONNECTED) {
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

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_init_config));

    ESP_ERROR_CHECK(esp_event_handler_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));

    ESP_ERROR_CHECK(esp_event_handler_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {0};

    strlcpy((char *)wifi_config.sta.ssid,
            WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password,
            WIFI_PASSWORD, sizeof(wifi_config.sta.password));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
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
        .pin_bit_mask = (1ULL << BLINK_GPIO_BOARD) | (1ULL << BLINK_GPIO_PIN1),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&led_config_board));

    wifi_init_sta();

    ESP_LOGI(TAG, "Waiting for Wi-Fi connection");
    xEventGroupWaitBits(s_wifi_event_group,
                        WIFI_CONNECTED_BIT,
                        pdFALSE,
                        pdTRUE,
                        portMAX_DELAY);

    while (1) {
        ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_BOARD, LED_ON_LEVEL));
        vTaskDelay(pdMS_TO_TICKS(BLINK_INTERVAL_MS));
        ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_BOARD, !LED_ON_LEVEL));
        vTaskDelay(pdMS_TO_TICKS(BLINK_INTERVAL_MS));

        ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_PIN1, LED_ON_LEVEL));
        vTaskDelay(pdMS_TO_TICKS(BLINK_INTERVAL_MS));
        ESP_ERROR_CHECK(gpio_set_level(BLINK_GPIO_PIN1, !LED_ON_LEVEL));
        vTaskDelay(pdMS_TO_TICKS(BLINK_INTERVAL_MS));
    }
}
