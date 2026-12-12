# Hoptics Bench: CrowPanel Advanced 10.1" (ESP32-P4)

A hardware probe for the Elecrow CrowPanel Advanced 10.1" (board V1.2/V1.3, ESP32-P4 rev v1.x) with the SX1262 wireless module. It tests every part of the board, shows the results on screen and prints a report on UART0 at 115200 baud. It's the starting point for the Hoptics firmware on this board.

**Safe by design:** LoRa is receive-only. The SD card is never formatted (one 2 MB temp file, deleted after). Wi-Fi only scans. Header pins are only read with internal pulls, never driven. The STC8 power MCU is only read.

## What it checks
CPU, PSRAM speed, flash, display, 5-point touch, I2C scan, SD card read/write speed, Wi-Fi through the C6 (firmware version + scan), speaker (BEEP button), PDM mic level, SX1262 on the SMF MeshCore preset (909.875 MHz / 62.5 kHz / SF9 / CR5, sync 0x12) with packet decoding and a noise-floor graph, GPS on the UART1 header (auto-baud NMEA), the 11 free expansion-header GPIO, and the STC8 battery MCU.

See **[PORTS.md](PORTS.md)** for every connector and pin, and what can be added to each.

## Build
ESP-IDF v5.5.x, target `esp32p4`. `sdkconfig.defaults` sets P4 rev <3.0, 360 MHz, PSRAM HEX at 200 MHz, 16 MB flash and the ESP-Hosted SDIO link (C6 reset on GPIO32).

```
idf.py set-target esp32p4
idf.py build
```
Dependencies are pinned in `main/idf_component.yml` and fetched by the component manager.

## Flash
Merge to one image and write it at 0x0 with the web ESP Tool (https://espressif.github.io/esptool-js/):
```
cd build && python -m esptool --chip esp32p4 merge-bin -o hoptics-bench.bin @flash_args
```
