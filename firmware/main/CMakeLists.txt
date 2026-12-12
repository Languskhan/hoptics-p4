idf_component_register(SRCS "main.cpp" "node.cpp" "hw.cpp" "ui.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES meshcore compat rweather_crypto jgromes__radiolib esp_driver_gpio esp_driver_spi
                                esp_timer nvs_flash esp_system esp_lcd esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_driver_uart esp_psram
                                espressif__esp_lcd_ek79007 espressif__esp_lvgl_port lvgl__lvgl espressif__esp_lcd_touch espressif__esp_lcd_touch_gt911)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-reorder -Wno-class-memaccess)   # MeshCore headers
