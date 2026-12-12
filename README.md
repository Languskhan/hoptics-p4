# Hoptics P4

Hoptics firmware for the **Elecrow CrowPanel Advanced 10.1"** (ESP32-P4 + ESP32-C6, board V1.3) with the SX1262 LoRa module.

| Folder | What it is |
|---|---|
| [`firmware/`](firmware/) | **Hoptics P4 Console**: a MeshCore companion node with a 10.1" touch UI, set up for the SMF mesh |
| [`bench/`](bench/) | **Hoptics Bench**: hardware probe that tests every part of the board. [`bench/PORTS.md`](bench/PORTS.md) is the full port and pin map |

Both are built with ESP-IDF v5.5.6. The binaries only run on **chip revision v1.x** boards (V1.3). V2.0 boards have a rev 3.x chip and need a separate build.
