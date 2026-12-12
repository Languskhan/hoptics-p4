# CrowPanel Advanced 10.1" (DHE04310D), board V1.3: ports and pins for Hoptics

Traced from Elecrow's V1.3 Eagle schematic (`ESP32-P4 Display 10.1 inch V1.3.sch`) and checked on real hardware with Hoptics Bench.
V1.3 has the same circuit as V1.2; only the certification printing changed. **V1.0/V1.1 boards differ** (LoRa IRQ/reset on IO53/IO54), and **V2.0 uses an ESP32-P4 rev 3.x chip that needs a separate build**.

## Core facts (verified on the board)

| Item | Value |
|---|---|
| SoC | ESP32-P4NRW32, chip rev v1.3, 2 cores, **360 MHz max** (rev <3.0; 400 MHz needs a v3 chip) |
| Build target | ESP-IDF `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` (v3 images will not boot) |
| PSRAM | 32 MB HEX, stable at **200 MHz** (88 MB/s write, 55 MB/s copy measured) |
| Flash | 16 MB (W25Q128) |
| Display | EK79007, 1024×600, MIPI-DSI 2-lane at 900 Mbps, RGB565, **no byte swap**. Backlight PWM GPIO31, LCD power GPIO29, LCD reset GPIO41 |
| Touch | GT911 at **0x14**, 5-point (verified, chip config reg 0x804C = 5), INT GPIO42, RST GPIO40, on the P4 I2C bus (SDA45/SCL46) |
| Wi-Fi/BLE | ESP32-C6-MINI-1 over SDIO (CLK18, CMD19, D0-D3 = 17,16,15,14), **EN/reset = GPIO32** (Elecrow's lesson config says 54; that is wrong on V1.2+). C6 runs ESP-Hosted slave **2.12.3**. 2.4 GHz only |
| Internal LDOs | LDO3 = 2.5 V (MIPI PHY), LDO4 = 3.3 V |
| Console | UART0 TX37 / RX38 via CH340K on the "UART0" USB-C |
| RTC crystal | 32.768 kHz on GPIO0/1 |

## External connectors

### UART0 USB-C (J1)
CH340K USB-serial to P4 UART0, auto-reset/boot via DTR/RTS. Power input. Flashing and serial log.

### USB2.0 USB-C (J16)
ESP32-P4 **native USB 2.0 high-speed OTG** (dedicated pins, no GPIO used). Power input (VBUS2). Hoptics uses: USB companion / mass storage / CDC to a PC; host mode is untested (VBUS is an input on this board).

### UART1 header (J2, HY2.0 4-pin, 2.0 mm) — your GPS
| Pin | Signal | P4 |
|---|---|---|
| 1 | RXD1 (board receives) | **GPIO48** ← GPS TX |
| 2 | TXD1 (board sends) | **GPIO47** → GPS RX |
| 3 | 3.3 V | |
| 4 | GND | |
3.3 V logic. **Verified:** a GPS here auto-detected at 9600 baud, 3D fix with 9 satellites, HDOP 1.2 (GPS + BeiDou). Good for: GPS (NMEA/UBX), a second radio over UART (Meshtastic/MeshCore node, RNode/KISS), a serial sensor.

### I2C1 header (J13, HY2.0 4-pin)
| Pin | Signal |
|---|---|
| 1 | SCL (3.3 V side of a BSS138 level shifter from GPIO46) |
| 2 | SDA (3.3 V side, from GPIO45) |
| 3 | 3.3 V |
| 4 | GND |
Same bus as the touch controller and the STC8. **Addresses already used: 0x14 (GT911), 0x2F (STC8)**; avoid 0x5D too (GT911's other address). Good for Qwiic/STEMMA-style sensors: BME280/BME680 (0x76/0x77), SHT4x (0x44), RTC DS3231 (0x68), INA219/INA226 power monitors (0x40-0x4F), OLED (0x3C), light sensor BH1750 (0x23), IMU, QMC5883 compass (0x0D).

### UART3-IN header (J10, XH2.54 4-pin, 2.54 mm)
| Pin | Signal | P4 |
|---|---|---|
| 1 | TXD3 (board sends) | GPIO34 via BSS138 |
| 2 | RXD3 (board receives) | GPIO33 via BSS138 |
| 3 | **+5 V IN** (can power the board) | |
| 4 | GND | |
**5 V-tolerant** level-shifted UART plus a 5 V power input. Good for: 5 V GPS/serial devices, an RS-232/RS-485 adapter (weather station), powering from a 5 V bus. Note: GPIO34 is a boot strapping pin, so a device must not hold that line low during reset.

### 2×12 expansion header (J7, 2.54 mm)
| Pin | Signal | Pin | Signal |
|---|---|---|---|
| 1 | 3.3 V | 2 | 5 V |
| 3 | 3.3 V | 4 | 5 V |
| 5 | 3.3 V | 6 | 5 V |
| 7 | GND | 8 | GND |
| 9 | **IO2** | 10 | GND |
| 11 | **IO3** | 12 | **IO54** (ADC2_CH5) |
| 13 | **IO4** | 14 | **IO53** (ADC2_CH4) |
| 15 | **IO5** | 16 | **IO52** (ADC2_CH3) |
| 17 | **IO25** | 18 | **IO51** (ADC2_CH2) |
| 19 | **IO49** (ADC2_CH0) | 20 | **IO50** (ADC2_CH1) |
| 21-24 | GND | | |
11 free GPIO (**verified free and unshorted** with the input-only pull test), all 3.3 V only, **IO49-IO54 can read analog voltages**. Any pin can be UART/SPI/I2C/PWM/RMT through the GPIO matrix. Good for: buttons/rotary encoder, buzzer, WS2812 status LEDs (RMT), relays, a second SPI radio, analog battery or solar voltage (through a divider), wind/rain sensors (pulse counting), a fan.

### Wireless Module socket (J9 + J11, 2×7, 2.54 mm)
| Left (J9) | P4 | Right (J11) | P4 |
|---|---|---|---|
| 1 | **IO27** (SX1262 DIO1 / UART2 TX) | 1 | **IO28** (SX1262 NRST / UART2 RX) |
| 2 | IO8 SCK | 2 | IO46 SCL (3.3 V I2C) |
| 3 | IO7 MISO | 3 | IO45 SDA (3.3 V I2C) |
| 4 | IO6 MOSI | 4 | NC |
| 5 | 3.3 V (filtered) | 5 | **IO9** (SX1262 BUSY) |
| 6 | GND | 6 | **IO10** (SX1262 NSS) |
| 7 | 5 V on the schematic (silkscreen says NC: measure first) | 7 | NC |
SX1262 module (Elecrow DAC0010): **TCXO 1.6 V, DIO2 = RF switch**, +22 dBm max. The socket also exposes SPI + UART2 + I2C, so other modules fit: LR1121 (sub-GHz + 2.4 GHz LoRa), SX1280 (2.4 GHz), nRF24 (Elecrow lesson), or a UART radio.

### microSD (J5)
SDMMC slot 0, **1-bit only**: CLK43, CMD44, D0 39 (D1-D3 not routed to the P4). Works at 40 MHz: 2.6 MB/s write, 1.3 MB/s read measured. Fine for map tiles, logs, packet history, cities.bin.

### Camera (FPC1, 24-pin)
MIPI-CSI 2-lane. Camera I2C is its own bus: **I2C2 SCL GPIO13 / SDA GPIO12** (level-shifted), CSI reset GPIO11, 2.8 V / 1.8 V rails on board. Elecrow sells a 2 MP module. Hoptics ideas: scan a QR code to add a contact or channel.

### Battery (J3, PH2.0 2-pin) and power
TP4059 charger (CHG/STDBY to the STC8), MT3608 boost to 5 V, POWER slide switch. Battery voltage and charge state are read by the **STC8H1K08 helper MCU at I2C 0x2F** (ADC on P3.2). Its I2C protocol is unpublished: a plain 8-byte read returns `0x59` repeated, so it needs a register/command we don't know yet. Hoptics only reads it until the protocol is confirmed. 1-cell Li-ion/LiPo.

### Speakers (J4 "SPK-L", J6 "SPK-R", PH2.0 2-pin)
I2S out: LRCK GPIO21, BCLK GPIO22, DOUT GPIO23, MCLK GPIO24. Amplifier shutdown **GPIO30, active low**. Mic: PDM CLK GPIO24, DATA GPIO26 (verified live). The ES8311/ES7210 codecs on the schematic **do not answer on I2C** on this board (not fitted), so audio is plain I2S.

### Buttons and test pads
BOOT (K3) and RESET (K4). J8 = STC8 programming UART pads (leave alone).

## Pins Hoptics must leave alone
GPIO0/1 (32 kHz crystal), 6-10 + 27/28 (LoRa), 11-13 (camera), 14-19 (C6 SDIO), 20-26 (audio), 29-31 (LCD power/backlight), 30 (amp), 32 (C6 EN), 33/34 (UART3), 35/36 (boot straps), 37/38 (console), 39/43/44 (SD), 40-42 (touch/LCD), 45/46 (I2C), 47/48 (UART1/GPS).

## Bench results on board V1.3 (Dec 2026)
All PASS: CPU, PSRAM @200 MHz, flash, display, 5-point touch, I2C, SD (3.45 MB/s write / 1.41 read at 40 MHz 1-bit), Wi-Fi via C6 (fw 2.12.3), speaker, PDM mic, SX1262 on SMF (0 CRC errors, noise floor -118 dBm with the stub antenna indoors), GPS on UART1, all 11 header GPIO. Ran 9+ minutes with the UI live.

**Lessons for the Hoptics port:** LVGL's built-in printf has no float support (format with libc first). Don't talk to the GT911 from another task after LVGL starts polling it. The LVGL port only passes 1 touch point; read `tp->data.points` for the real count. Use C6 EN = GPIO32.
