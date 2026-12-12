// Hoptics P4 Console: MeshCore companion with a 10.1" touch console on the Elecrow CrowPanel Advanced (ESP32-P4).
#include <stdlib.h>
#include <time.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "node.h"
#include "hw.h"
#include "ui.h"

extern "C" void app_main(void) {
    esp_err_t e = nvs_flash_init();
    if (e != ESP_OK) {                                             // first boot or leftover bytes from older firmware
        ESP_LOGW("MAIN", "NVS: %s, formatting the settings area", esp_err_to_name(e));
        nvs_flash_erase(); nvs_flash_init();
    }
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1); tzset();          // local time for the clock (Pacific)

    bool radio = hx_node_start();                                  // mesh task on core 1
    if (hw_display_init() == ESP_OK) { ui_start(); hw_backlight(80); }
    hw_sound_init();
    hw_gps_start();
    ESP_LOGI("MAIN", "Hoptics P4 Console started, radio %s", radio ? "OK" : "NOT FOUND");
}
