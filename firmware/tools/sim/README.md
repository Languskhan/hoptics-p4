# Hoptics P4 UI simulator

Runs the real console UI (`main/ui*.cpp`, `theme.cpp`, `fonts.cpp`, `fonts/*`, `hx_logo.c`, `map.cpp`) on a Linux
host against LVGL 9.3, with a headless 1024x600 RGB565 display (partial rendering, like the panel), a scripted touch
screen and fake node data. It renders every page and pop-up in every theme to PNG and checks that taps land.
Nothing in `main/` is changed for it: every ESP-IDF, FreeRTOS, NVS and node API the UI calls has a stand-in here.

## Run it

```
bash firmware/tools/sim/run.sh [outdir] [script ...]   # default outdir: /tmp/hx_sim_out; default: every scripts/*.txt
```

Every script runs in all five themes unless its first lines say otherwise: `#@ themes 0` (only theme 0, for
time or tap checks that assume the default theme) and `#@ each RG_MODE 1 2 3 4` (once per value with that
environment variable set; its shots get a `_<value>` suffix). The end of the output is one PASS/FAIL line per
script; the exit code is non-zero if any script failed. The build dir is keyed on the firmware path, the LVGL
version, `sim_kconfig.h` and the Makefile, and objects track the headers they include (`-MMD`), so header or LVGL
changes rebuild what they should.

It builds (first time about 20 s on 2 cores, then only what changed), then writes to `outdir`:

- `t<theme>_<shot>.png`: every shot from `scripts/pages.txt` in each theme (0 Hoptics HUD, 1 Night red,
  2 Phosphor, 3 Amber ops, 4 Classic), plus the shots from the tap and power scripts (theme 0)
- `contact_sheet.png` (rows = shots, columns = themes) and `contact_sheet_t<N>.png` (one theme)
- `log_t<N>.txt`, `log_taps.txt`, `log_power.txt`: what each step did, PASS/FAIL lines, LVGL warnings
  (for example a missing glyph), and `[stub]` lines for every call the UI made into the node, Wi-Fi or web code

The exit code is 0 only if every `expect_*` line passed and every script line was understood.

Options (environment variables):

| Variable | Default | What |
|---|---|---|
| `FW` | the `firmware/` this script sits in | firmware tree to render (point it at another worktree) |
| `LVGL_DIR` | `/tmp/p4b/deps/lvgl__lvgl` | LVGL 9.3 source (read only, never modified) |
| `BUILD` | `/tmp/hx_sim_build_<hash>` | object files (hash of FW, LVGL version, sim_kconfig.h, Makefile) |
| `THEMES` | `0 1 2 3 4` | themes for scripts without a `#@ themes` line |
| `JOBS` | `2` | compile jobs |
| `SIM_TILES` | unset | `1`: run the map's real tile loader on tiles in `/sd/tiles` on this PC (`gen_tiles.py` draws stand-ins) |

Run your own script in every theme instead of the defaults: `bash run.sh /tmp/out my_script.txt`.
Or one theme by hand: `$BUILD/hx_sim --theme 1 --out /tmp/out --script my_script.txt`.

## Scripts

One command per line, `#` starts a comment. Simulated time only moves when a command runs: the UI starts after
70 s of fake traffic (so rates and strips have data), and every command advances the clock in 5 ms steps.

| Command | What it does |
|---|---|
| `page home\|map\|fleet\|chats\|region\|radio\|alerts\|settings` | show that page (as the rail does) |
| `shot NAME` | save `t<theme>_NAME.png` (the backlight level is applied: a dark screen is black) |
| `tap X Y` | press 80 ms and release at screen pixel X,Y; logs `CLICKED <class> "<text>" at x,y wxh` or `(no click)` |
| `longpress X Y` | same, held 1.5 s |
| `press X Y` / `release` | finger down (shot it to see the pressed state) / up |
| `drag X1 Y1 X2 Y2` | swipe in 300 ms (scrolling lists) |
| `wait MS` | let time pass |
| `reach N` | open the packet details for the N-th newest packet |
| `trace NAME` | trace to the first contact whose name contains NAME (answer comes back after 1.8 s) |
| `nearby` | open "who hears me" (answers arrive every 0.7 s) |
| `confirm` / `dconfirm` | open a sample two-button confirmation dialog (`dconfirm`: the danger variant) |
| `type TEXT` | put TEXT in the field the keyboard is typing in (tap the field first) |
| `repstat NAME` | open the repeater stats pop-up for the first contact whose name contains NAME |
| `fieldtest` | open the field test view (set-up, live or results, from the fake state: `set ft`) |
| `close` | close pop-ups (deletes message boxes, taps outside other pop-ups) |
| `msg dm\|chan\|team FROM TEXT` | an incoming message, as if heard on the air (`team`: on the Chasqui team channel) |
| `set gps\|clock\|wifi\|named 0\|1` | turn the fake GPS fix, clock, Wi-Fi link, node name on or off |
| `set ota 0..4` | fake OTA state (2 = waiting for Install on the screen, 3 = installing) |
| `set ft 0..3` | fake field test: 0 idle (set-up), 1 running (default, 25 samples), 2 paused, 3 finished (results) |
| `set rs N` | repeater stats job (for Placerville RPT) in `repstat.h` state N: 2 waiting for login (default), 4 done, 5 no answer, 6 refused... |
| `reachpg N`, `reachfollow N` | open Reach on tab N (0..4) / "Follow in Reach" for the N-th newest packet |
| `set rx N`, `set rxsent N`, `set rxlate MS` | Reach's server side (modes in `src/sim_reach.cpp`), its sent log, and `rxlate`: the server and Wi-Fi known only MS after open, as if only the Region feed task set them (then Wi-Fi follows `set wifi`) |
| `expect_asks KIND LO HI`, `rxbump` | Reach server asks of an `RX_Q_*` kind since the last check / bump the result's seq with nothing new |
| `heardadv NAME HOPS [other]` | a contact's advert heard just now (its last heard moves; HOPS > 0 adds a repeat of it, `other` another node's advert); while any is there the generated adverts leave the packet log |
| `inspect X Y` | print every visible object under X,Y with its size and text (layout debugging) |
| `expect_page NAME`, `expect_toast TEXT`, `expect_tap click\|noclick`, `expect_backlight PCT`, `expect_clicks N` | checks (PASS/FAIL) |
| `expect_text TEXT`, `expect_no_text TEXT` | a visible label on the screen or the top layer contains TEXT (or none does) |
| `othertrace` | a trace someone else started on the shared slot (the field test), with path code ABCD |
| `toast TEXT` | show a toast (wrapping and placement checks) |
| `echo TEXT` | print a note in the log |

Screen coordinates: the rail is x 0..95 (buttons centred at x 48, y 88, 156, 224, 292, 360, 428, 496, 564),
the top bar y 0..51, pages start at x 96, y 52. `inspect` and the `CLICKED ... at x,y wxh` lines give exact boxes.

### Adding a scripted tap

1. Find the target: take a `shot`, or `inspect X Y` near it.
2. Add `tap X Y` and a check, for example:
   ```
   page radio
   tap 788 181                       # Advert
   expect_toast Advert sent across the mesh
   ```
3. Run `bash run.sh`; read `log_taps.txt` (or your own log) for `CLICKED` and PASS/FAIL lines.

## Fake data

All of it is in `src/sim_data.cpp` and is the same every run:

- contacts: the `FC[]` table (name, type 1 chat / 2 repeater / 3 room / 4 sensor, minutes since heard, position
  offset from Sacramento, stored route, 24 h heard pattern). Two repeaters share a 2-byte path code on purpose.
- packets: `make_packet()` makes one every 6.5 s from a hash of its number (types, routes, SNR, paths through the
  repeaters in `RPT[]`)
- messages: `make_messages()` (channels `CHANS[]`, DMs, one failed send, one refused by the send limit, one with heard-by
  repeats); sends go through the real chat limit from `node_util.h` (1 s apart, 10 a minute) and a refused one is kept as failed
- node status (`hx_get_status`), Wi-Fi (`net_*`), MQTT slots, web/OTA, trace and discover answers: further down
- repeater stats (`src/sim_repstat.cpp`): Folsom Lake RPT has two readings (deltas), Auburn Ridge RPT one, Placerville RPT a
  login in flight; "Get stats" runs a 3 s fake exchange
- field test (`src/sim_fieldtest.cpp`): 25 samples against Folsom Lake RPT along a route east of Sacramento, with a dead
  stretch and one sample without a GPS fix
- region feed (`src/sim_region.cpp`): a live.sacmesh.org-shaped snapshot; `RG_MODE=1..5` (environment) for loading,
  error, empty, stale and no source set

Add a contact by adding a line to `FC[]`; change what the node reports in `hx_get_status()`. If the firmware gains a
new function the UI calls, the link step names it: add a stand-in to `sim_data.cpp` (data) or `sim_platform.cpp`
(ESP-IDF), and a header to `include/` if the UI includes a new ESP-IDF header.

## Files

- `run.sh`: build + run + contact sheet; `Makefile`: the build (LVGL objects are compiled once per build dir)
- `src/sim_main.cpp`: display, touch, script runner, PNG writer (uses LVGL's private class header for widget names)
- `src/sim_platform.cpp`: simulated clock, in-memory NVS, logging; `src/sim_data.cpp`: fake node, Wi-Fi, MQTT, web, hardware
- `include/`: stand-in ESP-IDF/FreeRTOS headers and `sim_kconfig.h` (the firmware's LVGL 9.3 Kconfig values from a
  build's `sdkconfig`, with plain malloc and LVGL warnings on)
- `scripts/*.txt`: pages, taps, power, region, region_states, repstat, fieldtest, powerweb, uipolish, uipolish_r3 (all run by run.sh)
- `contact_sheet.py`: needs Python 3 with Pillow

## Limits

- No map tiles (the tile loader task does not run): the map shows markers on the plain background.
- One thread: background tasks never run; their results come from the fakes.
- The emoji pack (`main/fonts/emoji20.bin`, not in git) is used if present, else from `/tmp/p4b/main/fonts`; without
  it, emoji show as missing glyphs.
- Pixel output matches LVGL's software renderer; the panel's colours and speed are not simulated.
