idf_component_register(EMBED_FILES "fonts/emoji20.bin" "terrain/smf_dem.bin"
                                   "themes/th_8bit.jpg" "themes/th_containment.jpg" "themes/th_terminal.jpg" "themes/th_rainbow.jpg" "themes/th_waifu.jpg" "themes/th_fieldops.jpg" "themes/th_bunker.jpg" "themes/th_bluffman.jpg" "themes/th_amber.jpg" "themes/th_dracula.jpg" "themes/th_waterfall.jpg"
                       SRCS "main.cpp" "splash.cpp" "splash_draw.cpp" "diag.cpp" "lv_mem_psram.cpp" "node.cpp" "hw.cpp" "ui.cpp" "ui_chrome.cpp" "ui_home.cpp" "ui_radio.cpp" "ui_chat.cpp" "ui_fleet.cpp" "ui_alerts.cpp" "ui_settings.cpp" "theme.cpp" "hx_logo.c" "net.cpp" "web.cpp" "mqtt_obs.cpp" "map.cpp" "reach_net.cpp" "reach_store.cpp" "ui_reachpg.cpp" "fonts.cpp" "fonts/hx_extra_14.c" "fonts/hx_extra_16.c" "fonts/hx_extra_18.c" "fonts/hx_extra_20.c" "fonts/hx_extra_24.c" "fonts/hx_extra_36.c" "fonts/hx_ox_14.c" "fonts/hx_ox_18.c" "fonts/hx_ox_24.c" "fonts/hx_ox_32.c" "fonts/hx_mono_12.c" "fonts/hx_mono_14.c" "fonts/hx_mono_16.c"
                            "ui_reach.cpp"   # [B]
                            "region.cpp" "ui_region.cpp"   # [R]
                            "repstat.cpp" "ui_repstat.cpp"   # [RS]
                            "fieldtest.cpp" "ui_fieldtest.cpp"   # [FT]
                            "ui_radioset.cpp" "tones.cpp" "ui_tones.cpp" "devices.cpp" "ui_devices.cpp" "area.cpp" "ui_area.cpp" "ui_holo.cpp" "ui_updates.cpp" "upd.cpp" "tm.cpp" "backup.cpp" "ui_backup.cpp" "chasqui.cpp" "ui_chasqui.cpp"
                            "tz.cpp" "prefs.cpp" "ui_options.cpp" "ui_clock.cpp" "ui_block.cpp"
                            "ui_power.cpp"   # [D] screen sleep / night dim
                       INCLUDE_DIRS "."
                       WHOLE_ARCHIVE                     # lv_mem_psram.cpp is only referenced from inside LVGL
                       REQUIRES meshcore compat rweather_crypto jgromes__radiolib esp_driver_gpio esp_driver_spi esp_driver_jpeg
                                esp_timer nvs_flash esp_system esp_lcd esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_driver_uart esp_psram esp_mm
                                espressif__esp_lcd_ek79007 espressif__esp_lvgl_port lvgl__lvgl espressif__esp_lcd_touch espressif__esp_lcd_touch_gt911
                                esp_wifi esp_netif esp_event espressif__esp_hosted espressif__esp_wifi_remote
                                esp_https_server esp_http_server app_update bootloader_support esp_app_format mbedtls mqtt json lwip esp_http_client fatfs sdmmc esp_driver_sdmmc vfs)
# The dashboard, gzipped. web/reach.js is the Reach page shared with every Hoptics dashboard (hoptics-mc hoptics/web/reach.js).
idf_build_get_property(python PYTHON)
set(WEB_GZ index.html.gz app.css.gz app.js.gz reach.js.gz)
list(TRANSFORM WEB_GZ PREPEND "${CMAKE_CURRENT_BINARY_DIR}/")
add_custom_command(OUTPUT ${WEB_GZ}
                   COMMAND ${python} ${COMPONENT_DIR}/../tools/gz_web.py ${COMPONENT_DIR} ${CMAKE_CURRENT_BINARY_DIR}
                   DEPENDS ${COMPONENT_DIR}/../tools/gz_web.py ${COMPONENT_DIR}/web_assets.h ${COMPONENT_DIR}/web/reach.js VERBATIM)
add_custom_target(web_gz DEPENDS ${WEB_GZ})
foreach(f ${WEB_GZ})
    target_add_binary_data(${COMPONENT_LIB} "${f}" BINARY DEPENDS web_gz)
endforeach()
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-reorder -Wno-class-memaccess)   # MeshCore headers
# The Reach page is plain UI code that runs only on a tap or a 0.5 s poll, and Reach's server side waits on the network:
# optimise both for size (about 22 KB and 5.7 KB less flash than -O2, same stack depth), nothing in them is hot.
set_source_files_properties(ui_reachpg.cpp reach_net.cpp PROPERTIES COMPILE_OPTIONS "-Os")
