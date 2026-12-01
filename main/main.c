#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Change these to match your board and LED wiring. */
#define BLINK_GPIO_BOARD GPIO_NUM_2
#define BLINK_GPIO_PIN1 GPIO_NUM_5
#define LED_ON_LEVEL 1
#define BLINK_INTERVAL_MS 500

void app_main(void)
{
    const gpio_config_t led_config_board = {
        .pin_bit_mask = (1ULL << BLINK_GPIO_BOARD) | (1ULL << BLINK_GPIO_PIN1),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&led_config_board));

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
