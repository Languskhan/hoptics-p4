# Hoptics P4 Console

A native ESP-IDF MeshCore companion for the CrowPanel Advanced 10.1" (ESP32-P4 rev v1.3) with the SX1262 module. No Arduino framework is used.

**Status: beta.** Runs on boards V1.2 and V1.3 (ESP32-P4 chip revision v1.x).

### New in 0.5.8
- **Chasqui, NEED HELP:** a runner's call sounds the alarm whichever message brings it, so a lost first call no longer goes unheard. This console's own call never waits behind another message, repeats three times until someone answers, carries on after a restart, and **OK** goes twice more so a lost one doesn't leave you red.
- **Honest places:** a position 15 minutes old or more is faded on the map, and shows its age in the runners list.
- **Markers:** one busy runner can't push out yours or everyone else's. You can have 16 of your own.

### New in 0.5.7
- **15 themes:** the same list as every Hoptics device, on the screen and on the web dashboard. The dashboard remembers its own pick in each browser.

### New in 0.5.6
- **Reach, clearer:** a packet shows what this console heard at once, while the server is still being asked. **Trace a route** lists the repeaters this console hears directly first, since a trace has to start with one, and shows one repeater once even when the mesh mixes short and long path codes. A test of this console now counts its own saved position.

### New in 0.5.5
- **Reach on the web dashboard:** a **Reach** card with the same tools as the screen's Reach page: follow a packet across a map, test this console with one advert, see who hears it and which links are one-way, and trace a route step by step. It asks the CoreScope server set on the Region page, through the console, and nothing is asked until you scroll to it. With no server set it shows only what this console heard.

### New in 0.5.4
- **A map behind Reach.** Follow a packet, Test a node and Who hears you now draw on a real map, dark and in your theme's colours, so you can see where a route goes. On Follow a packet: drag to move, **+** and **-** to zoom, the round arrow to fit everything, the picture button for map or plain rings. It uses the Map page's source, saved tiles and credit.
- **Options page** (Settings > Theme card > **Options**), with the choices Hoptics Scope has: miles or kilometres, 12 or 24-hour clock, reduced animations, map pictures (download, or saved ones only), the map in Reach, the message chime (all, direct only, off), and the Verified mark with how many observers it takes. All are saved and included in backups.
- **Verified mark**, as on Hoptics Scope: a message you sent shows how many different observers on your Region server heard it, once there are enough (2 unless you change it). This console and the nodes you marked as yours don't count. On by default; it needs a server set on the Region page. The console asks that server about each message at most five times in 15 minutes, and never while Reach is open.
- **New ID** (Settings > About): makes a new key whose path code none of your contacts use, for when another node shares yours. It asks first, and restarts. Contacts must add you again; make a **Backup** first, as that is the only way back.
- **Violet** theme.
- **Fixed:** "path code isn't unique" on Who hears you read like a fault. It now says what it means: the server can't list your links, and messages aren't affected. **First seen** on Follow a packet is now in your own time, not UTC.
- **3D Holo Terrain for anywhere.** Make a terrain file for your own area on the Hoptics website (Holo Terrain maker), upload `terrain.hxd` on the dashboard's SD card list (it lands in `/sd/files/`) and restart: Map > 3D then shows your area, named at the top, framed and with the height set to suit it. A file that fails any check (format, size, corners, heights, checksum) is ignored with a note saying why, and the built-in Chico-to-Galt map is shown. Delete the file to go back to it. Format: `main/dem_fmt.h`.
- **3D line-of-sight paths now allow for the Earth's curve correctly** (4/3 Earth radius, the usual radio horizon). The old figure made the bulge about 6 times too small, so the built-in map now shows fewer paths: the ones it drops were really blocked.

- **Reach: where your packets go.** A new page with five tabs: Follow a packet, Test a node, Who hears you, Sent log and Trace. Open it from the Map page, the Radio page or a message's or packet's details. See [How to use Reach](#how-to-use-reach).
- **Region page: pick a public server from a list.** **Public servers** on the source card lists public CoreScope servers (Australia, Belgium, Czechia, Germany, the United Kingdom, Chicago, Northern California). None is set for you: a pick fills in the address, then you type the region code and press **Save**. It replaces the old **Use SacMesh** button.

### New in 0.5.3
- **Region page: no source set to begin with.** Nothing is fetched until you enter your region's CoreScope server and region code (Region > **Set the source**; **Use SacMesh** fills in Sacramento's). A source you saved before is kept. If you were on the built-in SacMesh one and never saved it, set it once. Clear both boxes to turn the feed off.

### New in 0.5.2
- **Chasqui v2**, with Hoptics-MC 0.3.5 on the handhelds ([docs/chasqui.md](docs/chasqui.md)):
  - **Team setup** (Chasqui > Actions > **Setup**): name the team's status buttons (and up to three extra ones), and set its quick reports. Both are sent to the team, and again for new runners (10 minutes apart at most). The status names also follow each roll call.
  - **Quick reports** from the runners (Need water, At checkpoint, Hazard here...) show in the ops log and as pins on the Map.
  - **New runners** get "the command post hears you".
  - **A call for help:** **Answer** tells the runner you have it, and the banner shows who is on the way, the nearest teammate and the nearest medic.
  - **Roll call:** **Ask again** asks only those who haven't answered.
  - **Roles:** hold a runner's row to mark them Lead, Medic, Sweep or Driver.
  - **On the web dashboard:** a **Chasqui team** card with the same picture as the screen, for a second person on a laptop or phone: calls for help with **Answer**, the nearest teammate and medic, your status, **Share position**, **NEED HELP**, **Roll call** and **Ask again**, the runners with their roles, a plot of where everyone is, markers (drop one by coordinates, remove yours), the ops log, and **Team setup** (status names and quick reports). The team code is never shown or sent there: creating, joining and leaving a team stay on the touch screen.
  - **Fixed:** the extra status buttons from the handhelds (S1–S3) were shown as chat, and their names were never sent by the console.
  - **Joining a team made elsewhere** (for example on Hoptics Scope): the console takes the status names and quick reports from the command post that created the team. Only the creator sets them.
- **Block a sender**, as on Hoptics-MC and Hoptics Zero: long-press a message, then **Block sender**. A direct-message contact is blocked by its key, and a channel sender by name. Their new messages are dropped with no line, chime or notice. **Settings > Screen and sound > Blocked** lists them, each with **Unblock**. At most 32, kept across restarts. The Chasqui team channel is never filtered (a teammate's NEED HELP always gets through), and the companion app still gets everything.
- **Adverts use the same wait as Hoptics Scope:** 60 s after a flood advert and 10 s after a zero-hop one, for both kinds, whether sent from the screen or the MeshCore app. Before, a flood advert could go every 30 s, and a zero-hop one right after it.
- **MeshCore 1.19.0** (commit `a292187`), the same as Hoptics-MC: its security fixes for the receive path (invalid text is refused, empty contact slots can't be used as a key-exchange sink, a negative group-message length is refused, a larger reply buffer), the ACK route check, and dropping packets whose LoRa header says they have no CRC.

### New in 0.5.1
- **Time zone** (Settings > Screen and sound > **Clock**, and on the first start): pick from 46 zones around the world. It applies at once, summer time changes by itself, and night dim follows it. It is saved and included in backups. Until you pick one, the clock stays on Pacific time. The rules come from the IANA time zone data (`tools/gen_tz.py`).

### New in 0.5.0
- First public beta. A screen watchdog restarts the console if the display stops drawing.

### New in 0.4.29
- **Hoptics Chasqui** (the new **CHASQUI** page): your team on the mesh, with no internet needed. This console is the command post.
  - **Set up:** create a team, then tap **Code** to show its team code. Runners join with that code, from another Hoptics console or handheld, or in a stock MeshCore app as a private channel.
  - **What runners share:** positions and status (OK, MOVE, RALLY, OUT), markers (rally point, hazard, water, aid, CP, note) and short reports.
  - **From the command post:**
    - **Roll call** shows who has answered.
    - **NEED HELP** sends an alarm with your position to every runner.
    - **Share position** sends yours once; **Beacon** sends it on its own every 5, 10 or 15 minutes. The beacon is off unless you switch it on.
  - **Where things show:** runners and markers appear on the Map; tap a runner or marker to jump there.
  - **Ops log:** every event is logged and also saved to the SD card each day.
  - **Removing markers:** long-press one of your own markers to remove it for the whole team.
  - **How it works:** [docs/chasqui.md](docs/chasqui.md).
- **Removed:** Hoptics Link, the Wi-Fi status view from 0.4.28. Chasqui replaces it, and the console clears Link's saved boards at start.

### New in 0.4.28
- **Mesh Time Machine** (Map > 3D > **Time Machine**): every packet the console hears is kept and can be replayed on the 3D terrain.
  - **How it stores:** the last day is kept in memory, and every packet is written to the SD card once a minute (`/sd/hoptics/tm/`, one file per UTC day, the last 7 days kept). Recording starts once the clock is set from GPS or Wi-Fi.
  - **How to use it:**
    - **Play/pause** runs the replay at 60x, 300x or 1800x; tap the speed button to change it.
    - **⏮ ⏭** jump an hour, or 6 hours in the 7-day view.
    - **24 h / 7 d** switches the activity strip; tap or drag on the strip to jump.
    - **LIVE** goes back to new packets.
    - Replayed packets glow amber and travel their real path to you.
- **Backup and restore** (Settings > About > **Backup**): saves everything to one `.hxb` file on the SD card, locked with your passphrase (PBKDF2-SHA256, 100,000 rounds, then AES-256-GCM).
  - **What it holds:** settings, contacts, channels, the node identity and the Wi-Fi, MQTT, repeater and dashboard passwords. GPS positions are left out.
  - **Getting the file:** download it, or upload one, on the web dashboard's **SD card files** list.
  - **Restoring:** pick the backup, type its passphrase and tap **Unlock and check**. Nothing changes until you confirm. The console then restarts and writes the backup first thing, before the radio starts.
  - **Passphrase:** without it, no one can open the backup, you included.
- **Removed:** the Shack page. A ham console of its own will come later.

### What changed in 0.4.8
- **Region page:** what your region's observers hear, from the CoreScope server and region code you set on the page (pick one from **Public servers** or type your own; none is set for you): summary tiles, repeaters ranked by traffic or signal (tap one for details), packets per hour over 24 h and the observer list. Fetched over HTTPS only while Wi-Fi is up, every 5 minutes while the page is open and every 30 minutes otherwise (a manual refresh at most every 30 s, longer waits after failures). It never transmits on the mesh.
- **Repeater stats:** on a repeater in Fleet, tap the row for its node drawer (type, key, route, distance, 24-hour heard bars, last SNR) and **Repeater stats** to log in as a guest and read its battery, uptime, noise floor, packet counts and airtime. The web dashboard shows the last reading too.
- **Field test:** Radio → **Field test** pings one repeater on a timer while you walk or drive, records the result with your GPS position, and shows it on a map and in charts. Each session is saved as a CSV on the SD card; download it from the dashboard's **Field tests** card.
- **Screen sleep and night dim:** Settings → **Display** dims the screen after a few idle minutes, can turn it off (only when a touch panel was found, so it can always be woken), and can keep it at the dim level between two hours at night. The first touch on a dim or dark screen only wakes it; it never presses a button. Direct messages, new alerts and update prompts wake it too.
- **Packet log:** bigger rows (44 px, easy to hit) with a signal bar; tap one for the packet's path.
- **Dashboard:** clearer update status (uploading, waiting for Install, installed, or rolled back), repeater stats in the contact list, and the Field tests card.
- **LVGL 9.3:** the graphics library goes from 9.1 to 9.3 (esp_lvgl_port 2.9.3).
- **Security hardening:** three fixes in the vendored MeshCore receive path (marked `HOPTICS PATCH`): PATH replies longer than their data, TRACE packets shorter than their header and partial path codes are now dropped instead of being read past the end, and login passwords are wiped from memory after sending. A host test feeds the real receive code hostile packets under ASan/UBSan.
- **Chat send limit:** channel posts, direct messages and resends are limited on the mesh task to one per second and 10 a minute, whatever the screen does. A message over the limit stays in the chat marked as not sent, so you can send it again later.
- **Web server hardening:** a request that claims a body the server won't read gets its connection closed (nobody can tie up the server with a fake huge upload), browser Origin headers must match the device exactly, and a cut-off status answer is never sent.
- **Safer updates:** a new version is kept only once the radio and screen are up and, if a Wi-Fi network is set up, Wi-Fi has joined and the dashboard is serving again (checked from 20 s on). The previous version comes back if the radio or screen is missing, or if by 2 minutes the Wi-Fi chip has never answered or Wi-Fi has joined but the dashboard isn't serving, so a version that breaks Wi-Fi can't strand a panel you update remotely. A network that is down or slow to give an address (the chip still answers) doesn't count against the update: it is kept after 90 s. Uploads are refused until the new version is kept. If the Wi-Fi chip doesn't start at boot, the panel now retries by itself (15 s, then longer waits up to 2 minutes).
- **Simulator for developers:** `tools/sim` runs the real touch UI on a Linux PC with fake data, renders every page in all 15 themes to PNG and checks scripted taps. See `tools/sim/README.md`.

**Field test and the radio.** Nothing is sent until you start a session. Pings go at most every 30 s (choices: 30 s, 1, 2 or 5 min), and the mesh task holds the session's own sends to 1 % airtime over any 10 minutes; pings that would go over are skipped and counted. When both tests are on, the trace comes first: "who hears me" only uses the airtime the traces leave over, and goes at most once a minute. A trace or Nearby you start by hand gets the radio first; the session waits and carries on. GPS positions stay on the device unless you download the CSV.

**Repeater stats and other people's repeaters.** Only two things are ever sent: MeshCore's login and a status request. No admin or settings commands, nothing that changes a repeater. Use the guest password (blank on most repeaters) or a read-only one. Limits on the mesh task: one request every 30 s, the same repeater at most once a minute, 20 an hour. A password is saved only if you tick **Remember**, and only after the login worked with guest or read-only rights (never admin). Saved passwords sit in NVS **unencrypted**, like the node's private key, because flash encryption is not turned on; anyone who has the board in hand could read them. They can be forgotten from the stats pop-up.

### What changed in 0.4.7
- **Wi-Fi link updated:** the panel's Wi-Fi support (ESP-Hosted) goes from 2.7.0 to 2.12.13, matching the 2.12 firmware already on the ESP32-C6 Wi-Fi chip, so the boot warning about a version mismatch is gone. It also brings upstream fixes, including one for a crash when reading the Wi-Fi signal strength (which the top bar does every 10 s) and memory-leak fixes in the SDIO link. esp_wifi_remote goes from 0.16.1 to 1.6.5 to match.

### What changed in 0.4.6
- **Themes:** the same 15 as every Hoptics device: Hoptics (dark HUD style: hex-grid background, thin card borders, corner brackets, Oxanium headings), Plain, 8-Bit, Containment, Terminal, Rainbow, Waifu, Field Ops, Bunker, Bluffman, Night red, Amber CRT, Dracula, Waterfall and E-paper. Pick one in Settings → Theme. A new theme applies after a restart; the panel offers to restart and saves contacts first. The web dashboard has the same 15: pick one at the top of the page; it is kept in that browser only and doesn't change the screen.
- **Home:** KPI row (packets per minute, repeaters heard in the last hour, noise floor, your airtime, MQTT uplinks) with 30-minute sparklines, an "Around you" radar in miles (tap it for the map), Needs attention, My fleet and live traffic.
- **Resend:** long-press any message for **Resend**, **Copy to input box** and **Packet details**. A direct message that wasn't confirmed shows a **Resend** button, and **New route + resend** once it has failed on its stored route. Channel posts ask first ("everyone will see it twice"). At most one resend per message every 10 s, checked again on the mesh task; nothing is ever resent automatically.
- **Heard by:** your channel posts and flood messages show "✓ heard by N" with the repeaters this console heard passing them on in the first 30 s.
- **Position privacy:** your GPS position is no longer put in adverts unless you turn on **Settings → Node name → share GPS**. Adverts are public: anyone in range sees them, and observers like LetsMesh put them on a map. After a flood advert the next one (either kind) waits 60 s, and 10 s after a zero-hop one, so a double tap can't flood the mesh twice.
- **Unverified tag:** names on channel posts are marked "unverified": anyone with the channel key can type any name. Direct messages are tied to the sender's key.
- **Packet reach view:** tap a row in Radio's packet log, or choose Packet details on a message: type, route, hops, size, signal and SNR in plain words (good / okay / weak / at the edge for SF9), airtime, and the path as a chain of repeaters with distances in miles where positions are known. A path code that more than one known node uses is marked, because that hop could be either.
- **Trace:** TRACE on a Fleet row, or **Trace this path** in the reach view, sends a there-and-back trace and shows the SNR of every hop and the weakest link. One trace per 15 s.
- **Nearby (who hears me):** Radio → **Nearby** asks the repeaters in direct range how well they hear this console, and shows how well you hear them. At most once a minute. The answers aren't signed.
- **Channel busy:** the Radio page's airtime gauge also shows how busy the channel was in the last minute (our sends plus every packet heard): amber from 25 %, red from 40 %.
- **Fleet:** every contact with a 24-hour "heard" strip (one bar per hour, relays included), distance in miles, filters (All, Repeaters, Rooms, Chat, Mine), counts of online / quiet / down, and a warning when nodes share a path code. **+ ADD** marks your own devices. The list only draws the rows on screen, so 350 contacts scroll smoothly.
- **Alerts:** each alert has a button to the page that fixes it; fleet alerts can be muted for 24 h (kept until a restart). A 24-hour timeline shows what needed attention, in half-hour bars.
- **Settings:** **Show frame rate** turns on a small frames-per-second overlay for checking smoothness.
- **Chat:** an empty conversation explains what to do; pop-up messages now show above the pop-ups that caused them.

### What changed in 0.4.5
- **Security:** the dashboard only answers requests addressed to the device's own IP (blocks DNS-rebinding tricks), and changes need a matching Origin. Settings → Wi-Fi shows the start of the HTTPS certificate fingerprint so you can check it matches the browser warning. The access code is hidden until you tap it. Changing the custom MQTT server or username now requires typing the password again, so a stored password is never sent to a new server. Map tiles are checked before decoding. Network time can't jump the clock once GPS has set it.
- **Alerts page:** the full list of what needs a look (Home shows the top 3). "+N more" on Home and the Map banner open it. The rail shows a count.
- **Chat:** recent direct-message conversations are listed under the channels, with unread dots and an unread count on the Chat button. Messages over one mesh packet are refused with the reason; failed DMs are marked failed. Lists keep their scroll position and only redraw when something changed. The keyboard no longer covers the field you are typing in.
- **Screen:** brightness and the message chime are remembered across restarts. Radar distances are in miles. GPS shows "searching, N in view" instead of a blank. Radio and About show the live radio settings and errors split into weak-signal and strong-signal.
- **Confirmations:** New code and Forget Wi-Fi ask first.

## Features
- **MeshCore core:** pinned at MeshCore 1.19.0, commit `a292187` (vendored in `components/meshcore`, the same as Hoptics-MC), with direct messages, channels and contacts
- **SMF preset:** 909.875 MHz, 62.5 kHz, SF9, CR5, 22 dBm, 2-byte path hashes
- **Companion only:** it never repeats packets
- **Touch UI:** 1024×600 screens for Home, Map, Fleet, Chats, Region, Radio, Alerts and Settings, plus first-boot naming
- **Reach:** follow a packet hop by hop on a map, test a node and get a plain answer, see who hears you, a log of what you sent, and trace a route ([How to use Reach](#how-to-use-reach))
- **Region feed:** what your region's observers hear, from a CoreScope server you pick (none is set for you)
- **No advert before naming:** the node stays silent until it has a name
- **GPS on UART1 (J2):** auto-baud, NMEA checksums checked; sets position and clock
- **Message chimes:** played on the built-in speaker
- **Saved in NVS:** identity, name, contacts and channels

## Use it
1. Flash the image (see below), then type a name on the first screen.
2. On **Radio**, tap **Advert** to announce the node to the whole mesh (**Zero-hop** reaches only nodes in direct range).
3. Use **Settings → Add #hashtag channel** to join a channel; Public and #test are built in.
4. Use **Chats** for channels, and tap a chat node on **Fleet** to send it a direct message.
5. On **Fleet**, tap **+ ADD** next to your own repeaters: Home, the map and Alerts then watch them for you.

## How to use Reach

Open **Reach** from the **Map** page (**Reach** button), the **Radio** page (**Reach** above the packet log), or **Follow in Reach** in the details of a message or packet (**Packet details** on a message, or a row in Radio's packet log). It has five tabs. The line under the title says where the answers come from.

**First, pick a server (optional).** Reach asks a public CoreScope server for the reports its observers uploaded. None is set for you. On the **Region** page press **Change source**, then **Public servers**, and tap your area: Australia, Belgium, Czechia, Germany (Rhineland), the United Kingdom, Chicago or Northern California. That fills in the address only. Type the region code its observers use (the list shows it when it is known; otherwise ask that server's group) and press **Save**. Or type your own server's address (it must start with `https://`). Clear both boxes to turn it off. Without a server, Reach still shows what this Console hears itself, and says so.

| Tab | What to do | What you get |
| --- | --- | --- |
| **Follow a packet** | Press **Pick packet** and tap one, or press **Follow in Reach** in a message's or packet's details to start on that packet. Press play to replay it. | A replay on the map, with how many repeaters carried it, how many observers heard it, how many hops and how far it got. **Who heard it** shows the route to each observer and the signal there. Without a server it shows what this Console heard of it. |
| **Test a node** | **This console:** press **Send one advert and listen**. The Console asks before it sends. **Another node:** type its name exactly as it is set (or the start of its key) and press **Find** (needs a server), then tap it in the list, or pick one of your contacts. Listening starts as soon as you tap it: then send a flood advert from that node. | A plain answer (Working well, Getting out, Getting out, barely, Nobody heard it), who heard it directly, what to try next, and how it compares with your last test of the same node. |
| **Who hears you** | Shows this Console. The link list needs a server. **Ask nearby now** asks the repeaters in direct range how well they hear you (no server needed). | The last 3 days of links in both directions (1 day if the server is slow): who hears you, who you hear, with the signal or times heard, and how far the signal gets out each way. |
| **Sent log** | Tap a row to follow that packet. | The last 24 packets this Console sent since it started, and the repeaters it heard pick each one up from it in the first 30 s. No server needed. The Console never repeats, so only its own packets are listed. |
| **Trace** | Press **Add repeater** for each repeater in order (**Clear** to start again), then **Send one trace**. | One small packet goes along that exact route and back, and you see the signal at every step, both ways, with the weakest one marked. No server needed. |

**Trying a new antenna or spot?** Test the node, change one thing, then test it again. The second answer says how much better or worse it did.

**What sends on the mesh.** Reach never transmits by itself, only when you press a button, and the usual limits still apply:
- **Send one trace:** one trace per 15 s.
- **Ask nearby now:** once a minute at most (60 s). The answers aren't signed.
- **Send one advert and listen:** asks first, then sends one flood advert. Adverts wait, the same as the Radio page's Advert buttons (the button shows when the next one is allowed).
- Everything else only reads: what this Console heard, and the server's reports. The server is asked only while the Reach page is open, one question at a time, over the same HTTPS connection as the Region feed. The one exception is the Verified mark (Settings > Options), which asks about messages you just sent, only while Reach is closed; turn it off there. Map pictures come from the Map page's source; **Saved only** in Options stops new downloads.

**Good to know**
- Every number is the *least* it did: **5+** means at least 5, **41+ mi** at least 41 miles. A node that heard the packet but didn't repeat or report it can't show up.
- A **?** after a code, a hollow dot or a dashed line is a likely guess: a repeater is named in a packet by the first 1 to 3 bytes of its key, and short codes can be shared by several repeaters.
- *No echo heard* in the Sent log is normal for a direct message or a quiet moment and doesn't mean the packet was lost.
- **Listening only** in Who hears you marks an observer that wasn't seen repeating anything in that time, so there is nothing to hear back from it.
- Signal colours: green is 0 dB or better, amber down to -7 dB, red below that. The Test and Trace answers say how close the signal is to the weakest your spreading factor can read.
- Distances need a location on both nodes.
- A packet sent along a set route (direct) doesn't list who carried it, so only its observers are shown.

## Build
`main/fonts/emoji20.bin` and `main/tz_list.h` are generated and committed. To make them again: `python3 tools/gen_tz.py main/tz_list.h` (needs `pip install tzdata`) and `python3 tools/gen_emoji.py <noto-emoji>/2D/png/72 main/fonts/emoji20.bin 20` (Noto Emoji, Apache-2.0).
```
. $IDF_PATH/export.sh        # ESP-IDF v5.5.6
idf.py build
```
Dependencies are pinned in `main/idf_component.yml`. For an offline build, put the same component versions in `deps/`; it is used automatically when present.

## Flash
- **First install or full reflash:** flash the merged image `hoptics_p4.factory.bin` at `0x0`. This wipes NVS, so you get a new identity. GitHub builds it for every release; to make it yourself: `idf.py merge-bin -o hoptics_p4.factory.bin`.
- **Update that keeps your identity:** flash only `build/hoptics_p4.bin` at `0x50000`.

Partition layout (`partitions.csv`): NVS 256 KB, two 5 MB app slots, 5.7 MB storage.

## Tests
`test/run.sh` runs host tests under ASan/UBSan. They cover base64, hashtag channel keys and HMAC (checked against Python), the rolling airtime and channel-busy sums, the 24-hour heard history, the LoRa airtime and SNR helpers of the reach view, the Region feed parsers (saved CoreScope replies and hostile input), the repeater stats parser, the MQTT observer formats, the field test helpers, the screen sleep and night dim rules, and the vendored MeshCore receive path fed hostile PATH and TRACE packets. Since 0.4.28 they also cover the Time Machine record format, the backup format and encryption (PBKDF2 checked against Python). They also cover the Chasqui message format and team codes, including hostile input. They also cover Reach: the CoreScope reply parsers (saved replies and hostile input), the sent log, the saved last tests and the Test verdict, and the Options helpers (12-hour clock, map scale, Verified counting). They need `libmbedtls-dev`.

## Uplinks and fleet status (0.4.3)
- **Uplink self-heal:** an MQTT server that stays down for 3 minutes gets a fresh client (new DNS lookup, TLS session and login). If every server is down for 10 minutes while Wi-Fi still has an address, the Console rejoins Wi-Fi (at most once per 10 minutes).
- **Uplink alerts:** shown only after a server has been down for 2 minutes, with the real reason (e.g. "Connection failed: ...") and how long.
- **Fleet:** your repeaters count as heard when they advert *or* when their path hash shows up anywhere in a packet's path (2- and 3-byte hashes). Relay times are saved, so a restart doesn't forget them. "Quiet" (amber) after 6 h, "Not heard" (red, needs you) after 49 h, since stock repeaters flood an advert only every 47 h.
- **Diagnostics:** the web page shows the last restart reasons, the lowest free internal RAM, Wi-Fi drops and how often each uplink dropped.

## Memory (0.4.4)
Internal RAM is kept for Wi-Fi, TLS, DMA and task stacks. LVGL allocates from PSRAM (`main/lv_mem_psram.cpp`, `CONFIG_LV_USE_CUSTOM_MALLOC`), MQTT's outbox is in PSRAM (`CONFIG_MQTT_OUTBOX_DATA_ON_EXTERNAL_MEMORY`), and UI-only buffers use `EXT_RAM_BSS_ATTR`. After changing `sdkconfig.defaults`, delete `sdkconfig` before building so the new settings apply. Reach keeps its buffers in PSRAM only while its page is open (about 250 KB at most) and frees them when it closes; it adds about 80 KB of flash at most and almost nothing to internal RAM.

## Security notes
- **Input handling:** all received text is sanitized before display; packet buffers are fixed-size and length-checked.
- **Command path:** the UI only talks to the mesh task through a queue.
- **Private key storage:** the private key sits unencrypted in NVS, the same as stock MeshCore. Flash/NVS encryption needs eFuses burned and is not enabled.

## Releases
`.github/workflows/build.yml` runs the tests and builds every push. A tag that equals `PROJECT_VER` in `CMakeLists.txt` (for example `0.5.1-beta`) also makes a draft release with the update file, the first-install image and their SHA-256 files. Consoles and the website see it once the draft is published.

## Licenses
- Hoptics P4 Console: MIT (see `LICENSE`)
- Noto Emoji: Apache-2.0
- MeshCore: MIT
- rweather Crypto: MIT
- RadioLib: MIT
- base64 (Densaugeo): see `components/compat/LICENSE.base64`
