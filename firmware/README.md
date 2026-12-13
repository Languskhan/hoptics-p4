# Hoptics P4 Console

A native ESP-IDF MeshCore companion for the CrowPanel Advanced 10.1" (ESP32-P4 rev v1.3) with the SX1262 module. No Arduino framework is used.

**Status: 0.3.4-alpha.** Adds an MQTT observer (LetsMesh + a custom server such as SacMesh) and a live map with SD tile cache. Adds Wi-Fi (via the C6), an HTTPS dashboard with an access code, and Wi-Fi updates that need an on-screen Install tap and roll back on failure. Confirmed on the SMF mesh: it receives packets, its adverts reach other nodes, and GPS fix and time work.

## Features
- **MeshCore core:** pinned at commit `75b04ef` (vendored in `components/meshcore`), with direct messages, channels and contacts
- **SMF preset:** 909.875 MHz, 62.5 kHz, SF9, CR5, 22 dBm, 2-byte path hashes
- **Companion only:** it never repeats packets
- **Touch UI:** 1024×600 screens for Home, Chat, Contacts, Radio and Settings, plus first-boot naming
- **No advert before naming:** the node stays silent until it has a name
- **GPS on UART1 (J2):** auto-baud, NMEA checksums checked; sets position and clock
- **Message chimes:** played on the built-in speaker
- **Saved in NVS:** identity, name, contacts and channels

## Use it
1. Flash the image (see below), then type a name on the first screen.
2. On **Home**, tap **Advert (flood)** to announce the node to the mesh.
3. Use **Settings → add #hashtag** to join a channel; Public and #test are built in.
4. Use **Chat** for channels, and tap a contact under **Contacts** to send a direct message.

## Build
```
. $IDF_PATH/export.sh        # ESP-IDF v5.5.6
idf.py build
```
Dependencies are pinned in `main/idf_component.yml`. For an offline build, put the same component versions in `deps/`; it is used automatically when present.

## Flash
- **First install or full reflash:** flash the merged image at `0x0`. This wipes NVS, so you get a new identity.
- **Update that keeps your identity:** flash only `build/hoptics_p4.bin` at `0x50000`.

Partition layout (`partitions.csv`): NVS 256 KB, two 5 MB app slots, 5.7 MB storage.

## Tests
`test/run.sh` runs host tests under ASan/UBSan. They cover base64, hashtag channel keys and HMAC, all checked against Python.

## Security notes
- **Input handling:** all received text is sanitized before display; packet buffers are fixed-size and length-checked.
- **Command path:** the UI only talks to the mesh task through a queue.
- **Private key storage:** the private key sits unencrypted in NVS, the same as stock MeshCore. Flash/NVS encryption needs eFuses burned and is not enabled.

## Licenses
- MeshCore: MIT
- rweather Crypto: MIT
- RadioLib: MIT
- base64 (Densaugeo): see `components/compat/LICENSE.base64`
