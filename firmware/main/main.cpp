// Hoptics P4 Console: MeshCore companion with a 10.1" touch console on the Elecrow CrowPanel Advanced (ESP32-P4).
#include <stdlib.h>
#include <time.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "node.h"
#include "hw.h"
#include "devices.h"
#include "area.h"
#include "tm.h"
#include "backup.h"
#include "link.h"
#include "ui.h"
#include "net.h"
#include "mqtt_obs.h"
#include "diag.h"
#include "web.h"
#include "esp_ota_ops.h"
#include "ota_keep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" void app_main(void) {
    // Only the two "this area can't be used as it is" answers wipe it (that also wipes the node identity). Any other
    // failure (e.g. out of memory) leaves the flash alone: the console runs on defaults and saves nothing this time.
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW("MAIN", "NVS: %s, formatting the settings area", esp_err_to_name(e));
        nvs_flash_erase(); e = nvs_flash_init();
    }
    if (e != ESP_OK) ESP_LOGE("MAIN", "NVS: %s, settings can't be saved this session", esp_err_to_name(e));
    bk_boot_apply();                                               // a restore staged before the restart: written first
    diag_boot();                                                   // remember why we restarted (shown on the web page)
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1); tzset();          // local time for the clock (Pacific)

    tm_start();                                                    // Mesh Time Machine (packet history for replay)
    bool radio = hx_node_start();                                  // mesh task on core 1
    bool display_ok = hw_display_init() == ESP_OK;
    if (display_ok) { ui_start(); hw_backlight(ui_saved_brightness()); devices_start(); }   // add-ons share the touch bus
    hw_sound_init();
    hw_gps_start();
    net_start();
    link_start();                                                  // Hoptics Link: your boards on the same Wi-Fi (read-only)
    mqtt_obs_start();
    area_start();                                                  // area desk feeds (Wi-Fi only, can be turned off)                                              // observer uploads (off until turned on)
    ESP_LOGI("MAIN", "Hoptics P4 Console %s started, radio %s", esp_app_get_description()->version, radio ? "OK" : "NOT FOUND");

    // After a Wi-Fi update the bootloader waits for this app to confirm itself, or the previous version comes back.
    // The rule is in ota_keep.h: radio and screen up and, when a Wi-Fi network is set up, Wi-Fi joined and the
    // dashboard serving again (the update came over Wi-Fi: a version that can't get back on it could never be
    // replaced remotely). A network that is down or slow while the Wi-Fi chip answers is not held against it.
    esp_ota_img_states_t s;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY) {
        int v = OTAK_WAIT;
        for (int t = 1; v == OTAK_WAIT; t++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            net_status_t ns; net_get_status(&ns);
            v = ota_keep_verdict(t, radio, display_ok, ns.enabled && ns.have_creds, ns.chip_ok, ns.connected, web_running());
        }
        if (v == OTAK_KEEP || v == OTAK_KEEP_NET) { esp_ota_mark_app_valid_cancel_rollback(); ESP_LOGI("MAIN", "update confirmed: %s", ota_keep_name(v)); }
        else {
            ESP_LOGE("MAIN", "update not healthy (%s), going back to the previous version", ota_keep_name(v));
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }
}
