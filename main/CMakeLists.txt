idf_component_register(SRCS "light_control.c" "main.c"
                    INCLUDE_DIRS "."
                    EMBED_FILES "index.html"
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
                     esp_http_server
                     json
                    )
