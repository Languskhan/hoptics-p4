idf_component_register(SRCS "main.cpp" "node.cpp" "hw.cpp" "ui.cpp" "net.cpp" "web.cpp" "mqtt_obs.cpp" "map.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES meshcore compat rweather_crypto jgromes__radiolib esp_driver_gpio esp_driver_spi
                                esp_timer nvs_flash esp_system esp_lcd esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_driver_uart esp_psram
                                espressif__esp_lcd_ek79007 espressif__esp_lvgl_port lvgl__lvgl espressif__esp_lcd_touch espressif__esp_lcd_touch_gt911
                                esp_wifi esp_netif esp_event espressif__esp_hosted espressif__esp_wifi_remote
                                esp_https_server esp_http_server app_update bootloader_support esp_app_format mbedtls mqtt json lwip esp_http_client fatfs sdmmc esp_driver_sdmmc vfs)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-reorder -Wno-class-memaccess)   # MeshCore headers
