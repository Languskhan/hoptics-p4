#!/bin/bash
# Host tests with ASan/UBSan. Usage: bash test/run.sh
set -e
cd "$(dirname "$0")"
R=../components/rweather_crypto
read B32 B1 B2 TAG HM < <(python3 -c "
import base64,hashlib,hmac
k=bytes((i*37+11)&255 for i in range(32))
print(base64.b64encode(k).decode(), base64.b64encode(k[:1]).decode(), base64.b64encode(k[:2]).decode(), hashlib.sha256(b'#test').digest()[:16].hex(), hmac.new(b'\x0b'*32,b'Hi There',hashlib.sha256).hexdigest())")
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -I$R -I$R/utility host_test.cpp $R/SHA256.cpp $R/Hash.cpp $R/Crypto.cpp -o /tmp/hx_host_test
/tmp/hx_host_test "$B32" "$B1" "$B2" "$TAG" "$HM"
# Region page parsers (CoreScope JSON) against saved samples and hostile input; cJSON from ESP-IDF
J=${IDF_PATH:?set IDF_PATH to your ESP-IDF folder}/components/json/cJSON
gcc -std=c99 -g -fsanitize=address,undefined -fno-sanitize-recover=all -c $J/cJSON.c -o /tmp/hx_cjson.o
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I$J -DFIXDIR=\"$PWD/fixtures\" region_test.cpp /tmp/hx_cjson.o -o /tmp/hx_region_test
/tmp/hx_region_test
# Reach server parsers (CoreScope packet, traces, resolve-hops, reach, search, adverts) incl. hostile replies
T=$(mktemp /tmp/hx_reach_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I$J -DFIXDIR=\"$PWD/fixtures\" reach_parse_test.cpp /tmp/hx_cjson.o -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# [RS] repeater stats parser
T=$(mktemp /tmp/hx_repstat_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra repstat_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# MQTT observer formats (URL checks, token, JSON escaping and bounds)
T=$(mktemp /tmp/hx_mqtt_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra mqtt_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Vendored MeshCore receive path (Mesh.cpp HOPTICS PATCH bounds checks) against hostile PATH / TRACE packets.
# The ed25519 C library is built with ASan only: it shifts negative values by design (UBSan would flag that).
C=$(cd ../components && pwd); R=$C/rweather_crypto; M=$C/meshcore; O=$(mktemp -d /tmp/hx_mesh_rx.XXXXXX)
FL="-std=c++17 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -w -I$M/src -I$M/lib/ed25519 -I$R -I$R/utility -I$C/compat/include -include Arduino.h"
for f in $M/lib/ed25519/*.c; do gcc -std=c99 -g -O1 -fsanitize=address -w -I$M/lib/ed25519 -c "$f" -o "$O/$(basename "$f").o"; done
for f in $M/src/Mesh.cpp $M/src/Dispatcher.cpp $M/src/Packet.cpp $M/src/Utils.cpp $M/src/Identity.cpp mesh_rx_test.cpp \
         $R/AES128.cpp $R/AESCommon.cpp $R/BlockCipher.cpp $R/SHA256.cpp $R/SHA512.cpp $R/Hash.cpp $R/Crypto.cpp $R/Ed25519.cpp \
         $R/Curve25519.cpp $R/BigNumberUtil.cpp; do g++ $FL -c "$f" -o "$O/$(basename "$f").o"; done
g++ -fsanitize=address,undefined "$O"/*.o -o "$O/t" 2>/dev/null
"$O/t"; rc=$?; rm -rf "$O"; [ $rc -eq 0 ] || exit $rc
# Holo Terrain files (built-in map, card files, every corrupt or hostile variant)
T=$(mktemp /tmp/hx_dem_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -DFIXDIR=\"$PWD/fixtures\" dem_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Radio presets and checks
T=$(mktemp /tmp/hx_radio_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra radio_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Notification tones (RTTTL parser, editor generator)
T=$(mktemp /tmp/hx_tone_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra tone_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Clock chip and weather sensor maths
T=$(mktemp /tmp/hx_devices_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra devices_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Companion serial framing
T=$(mktemp /tmp/hx_companion_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra companion_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# UTM / MGRS against the reference package
T=$(mktemp /tmp/hx_mgrs_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra mgrs_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Area desk parsers (NWS, USGS, WFIGS, SWPC)
T=$(mktemp /tmp/hx_area_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I$J -DFIXDIR=\"$PWD/fixtures\" area_test.cpp /tmp/hx_cjson.o -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Mesh Time Machine record format and day-file names
T=$(mktemp /tmp/hx_tm_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra tm_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Settings backup: format, allow list, PBKDF2 (checked against Python) and AES-256-GCM (needs libmbedtls-dev)
H=$(python3 -c "import hashlib;print(hashlib.pbkdf2_hmac('sha256',b'correct horse',bytes(range(16)),1000,32).hex())")
T=$(mktemp /tmp/hx_bk_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra bk_test.cpp -lmbedcrypto -o "$T"
"$T" "$H"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Hoptics Chasqui team messages and team codes
T=$(mktemp /tmp/hx_chq_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra chq_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# The command post itself, on a stand-in radio and clock (stub/)
T=$(mktemp /tmp/hx_chasqui_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Wno-missing-field-initializers -Istub -I../main -I$J chasqui_test.cpp /tmp/hx_cjson.o -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Time zones
T=$(mktemp /tmp/hx_tz_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra tz_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Blocked senders (match, merge, limit, saved blob against hostile input)
T=$(mktemp /tmp/hx_block_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra block_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Reach: Test verdict (cases from Scope's reachlib.js), distances, test store blob against damage, sent log ring and labels
T=$(mktemp /tmp/hx_reach_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra reach_calc_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Options: clock text, map scale and the Verified mark's counting
T=$(mktemp /tmp/hx_prefs_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra prefs_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# The start-up splash: every picture at any time
T=$(mktemp /tmp/hx_splash_test.XXXXXX)
g++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra splash_test.cpp ../main/splash_draw.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# The themes: contrast, and what a saved pick turns into
T=$(mktemp /tmp/hx_theme_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra theme_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
