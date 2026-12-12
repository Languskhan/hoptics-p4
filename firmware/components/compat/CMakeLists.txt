idf_component_register(SRCS "src/arduino_compat.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_timer freertos rweather_crypto)
