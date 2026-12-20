// Hoptics P4 - Elecrow CrowPanel Advanced 10.1" (DHE04310D) board V1.2/V1.3, ESP32-P4 rev v1.x.
// Every pin here was traced from Elecrow's V1.3 schematic and verified on hardware with Hoptics Bench.
#pragma once
// Free connectors (from the V1.3 and V2.0 schematics; same pin map on both):
//   J10 UART_5V_IN (XH2.54 4p): GPIO34 TX / GPIO33 RX through 5 V level shifters, +5V, GND
//   J13 I2C_OUT (HY2.0 4p):     GPIO45 SDA / GPIO46 SCL (the touch + STC8 bus), 3V3, GND
//   J2  UART0_OUT (HY2.0 4p):   GPIO47 TX / GPIO48 RX, 3V3, GND (GPS)
//   J7  2x12 header:            GPIO2-5, 49-54 (V1.3 also GPIO25), 3V3, 5V, GND
//   V2.0 only: PCF8563 RTC at I2C 0x51 with a rechargeable backup cell (probe for it; V1.3 has none).
//   USB-C ports are sinks only (5.1k CC pull-downs, no VBUS switch): no USB host power.

#define HX_BOARD_NAME "CrowPanel Advanced 10.1"

// Display (EK79007, MIPI-DSI 2 lane) + backlight
#define HX_LCD_H 1024
#define HX_LCD_V 600
#define HX_PIN_BL_PWM 31

// I2C (touch GT911 @0x14, STC8 power MCU @0x2F)
#define HX_PIN_I2C_SDA 45
#define HX_PIN_I2C_SCL 46
#define HX_PIN_TP_INT 42
#define HX_PIN_TP_RST 40

// SX1262 wireless socket (board V1.2+: IRQ 27, reset 28)
#define HX_PIN_LORA_SCK 8
#define HX_PIN_LORA_MISO 7
#define HX_PIN_LORA_MOSI 6
#define HX_PIN_LORA_NSS 10
#define HX_PIN_LORA_BUSY 9
#define HX_PIN_LORA_DIO1 27
#define HX_PIN_LORA_RST 28

// GPS on the UART1 header: board RX = GPIO48 (GPS TX), board TX = GPIO47
#define HX_PIN_GPS_RX 48
#define HX_PIN_GPS_TX 47

// microSD slot 0, 1-bit
#define HX_PIN_SD_CLK 43
#define HX_PIN_SD_CMD 44
#define HX_PIN_SD_D0 39

// Audio: I2S out + amplifier enable (active low)
#define HX_PIN_I2S_BCLK 22
#define HX_PIN_I2S_WS 21
#define HX_PIN_I2S_DOUT 23
#define HX_PIN_AMP_EN 30
