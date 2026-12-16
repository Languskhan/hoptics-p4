// Hoptics P4 Console: MeshCore companion with a 10.1" touch console on the Elecrow CrowPanel Advanced (ESP32-P4).
#include <stdlib.h>
#include <time.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "node.h"
#include "hw.h"
#include "ui.h"
#include "net.h"
#include "mqtt_obs.h"
#include "diag.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" void app_main(void) {
    esp_err_t e = nvs_flash_init();
    if (e != ESP_OK) {                                             // first boot or leftover bytes from older firmware
        ESP_LOGW("MAIN", "NVS: %s, formatting the settings area", esp_err_to_name(e));
        nvs_flash_erase(); nvs_flash_init();
    }
    diag_boot();                                                   // remember why we restarted (shown on the web page)
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1); tzset();          // local time for the clock (Pacific)

    bool radio = hx_node_start();                                  // mesh task on core 1
    bool display_ok = hw_display_init() == ESP_OK;
    if (display_ok) { ui_start(); hw_backlight(ui_saved_brightness()); }
    hw_sound_init();
    hw_gps_start();
    net_start();
    mqtt_obs_start();                                              // observer uploads (off until turned on)
    ESP_LOGI("MAIN", "Hoptics P4 Console %s started, radio %s", esp_app_get_description()->version, radio ? "OK" : "NOT FOUND");

    // After a Wi-Fi update the bootloader waits for this app to confirm itself. Only confirm after
    // 20 s of normal running with the radio up; if it crashes or never confirms, the old version returns.
    esp_ota_img_states_t s;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY) {
        vTaskDelay(pdMS_TO_TICKS(20000));
        if (radio && display_ok) { esp_ota_mark_app_valid_cancel_rollback(); ESP_LOGI("MAIN", "update confirmed"); }
        else { ESP_LOGE("MAIN", "update not healthy, going back to the previous version"); esp_ota_mark_app_invalid_rollback_and_reboot(); }
    }
}
