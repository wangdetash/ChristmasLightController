idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_driver_gpio
                     esp_wifi
                     esp_event
                     esp_netif
                     nvs_flash
                     esp_https_ota
                     app_update
                     mbedtls
                     wifi_provisioning
                     esp_app_format
                    )
