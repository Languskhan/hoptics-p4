# Hoptics P4 Console

A native ESP-IDF MeshCore companion for the CrowPanel Advanced 10.1" (ESP32-P4 rev v1.3) with the SX1262 module. No Arduino framework is used.

**Status: 0.4.5-alpha.** Console with ops-overview Home, live map, My fleet, MQTT observer (LetsMesh + a custom server such as SacMesh), Wi-Fi, an HTTPS dashboard and Wi-Fi updates with rollback. 0.4.3 made the uplinks heal themselves, stopped false fleet alarms and added restart/memory diagnostics; 0.4.4 frees internal RAM (LVGL heap, MQTT outbox and UI buffers moved to PSRAM) and splits radio errors by signal strength. 0.4.5 is a review-and-polish pass: security hardening of the web dashboard, OTA and MQTT, a real Alerts page, direct-message list with unread badges, saved screen settings, and smoother lists.

### What changed in 0.4.5
- **Security:** the dashboard only answers requests addressed to the device's own IP (blocks DNS-rebinding tricks), and changes need a matching Origin. Settings → Wi-Fi shows the start of the HTTPS certificate fingerprint so you can check it matches the browser warning. The access code is hidden until you tap it. Changing the custom MQTT server or username now requires typing the password again, so a stored password is never sent to a new server. Map tiles are checked before decoding. Network time can't jump the clock once GPS has set it.
- **Alerts page:** the full list of what needs a look (Home shows the top 3). "+N more" on Home and the Map banner open it. The rail shows a count.
- **Chat:** recent direct-message conversations are listed under the channels, with unread dots and an unread count on the Chat button. Messages over one mesh packet are refused with the reason; failed DMs are marked failed. Lists keep their scroll position and only redraw when something changed. The keyboard no longer covers the field you are typing in.
- **Screen:** brightness and the message chime are remembered across restarts. Radar distances are in miles. GPS shows "searching, N in view" instead of a blank. Radio and About show the live radio settings and errors split into weak-signal and strong-signal.
- **Confirmations:** New code and Forget Wi-Fi ask first.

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
`main/fonts/emoji20.bin` is generated, not committed: `python3 tools/gen_emoji.py <noto-emoji>/2D/png/72 main/fonts/emoji20.bin 20` (Noto Emoji, Apache-2.0).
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

## Uplinks and fleet status (0.4.3)
- **Uplink self-heal:** an MQTT server that stays down for 3 minutes gets a fresh client (new DNS lookup, TLS session and login). If every server is down for 10 minutes while Wi-Fi still has an address, the Console rejoins Wi-Fi (at most once per 10 minutes).
- **Uplink alerts:** shown only after a server has been down for 2 minutes, with the real reason (e.g. "Connection failed: ...") and how long.
- **Fleet:** your repeaters count as heard when they advert *or* when their path hash shows up anywhere in a packet's path (2- and 3-byte hashes). Relay times are saved, so a restart doesn't forget them. "Quiet" (amber) after 6 h, "Not heard" (red, needs you) after 49 h, since stock repeaters flood an advert only every 47 h.
- **Diagnostics:** the web page shows the last restart reasons, the lowest free internal RAM, Wi-Fi drops and how often each uplink dropped.

## Memory (0.4.4)
Internal RAM is kept for Wi-Fi, TLS, DMA and task stacks. LVGL allocates from PSRAM (`main/lv_mem_psram.cpp`, `CONFIG_LV_USE_CUSTOM_MALLOC`), MQTT's outbox is in PSRAM (`CONFIG_MQTT_OUTBOX_DATA_ON_EXTERNAL_MEMORY`), and UI-only buffers use `EXT_RAM_BSS_ATTR`. After changing `sdkconfig.defaults`, delete `sdkconfig` before building so the new settings apply.

## Security notes
- **Input handling:** all received text is sanitized before display; packet buffers are fixed-size and length-checked.
- **Command path:** the UI only talks to the mesh task through a queue.
- **Private key storage:** the private key sits unencrypted in NVS, the same as stock MeshCore. Flash/NVS encryption needs eFuses burned and is not enabled.

## Licenses
- MeshCore: MIT
- rweather Crypto: MIT
- RadioLib: MIT
- base64 (Densaugeo): see `components/compat/LICENSE.base64`
