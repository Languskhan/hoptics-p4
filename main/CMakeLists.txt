idf_component_register(SRCS "main.cpp" "radio.cpp" "extras.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_driver_gpio esp_driver_uart esp_driver_spi
                                esp_driver_sdmmc sdmmc fatfs vfs esp_psram esp_timer spi_flash esp_wifi esp_netif esp_event nvs_flash
                                espressif__esp_lcd_ek79007 espressif__esp_lvgl_port lvgl__lvgl
                                espressif__esp_lcd_touch espressif__esp_lcd_touch_gt911
                                espressif__esp_hosted espressif__esp_wifi_remote jgromes__radiolib)
