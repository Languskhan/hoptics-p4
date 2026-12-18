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
# Hoptics Link wire format: pairing codes, keys and MACs (checked against Python), hostile discovery/status JSON
PY='import hmac,hashlib;k=hmac.new(b"hoptics-link-v1",b"K7QM2HXA9PRDW4RT",hashlib.sha256).digest();print(k.hex(),hmac.new(k,b"rsp|00112233445566778899aabbccddeeff|{\"x\":1}",hashlib.sha256).hexdigest())'
T=$(mktemp /tmp/hx_link_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I$J link_test.cpp /tmp/hx_cjson.o -lmbedcrypto -o "$T"
"$T" $(python3 -c "$PY"); rc=$?; rm -f "$T"; [ $rc -eq 0 ] || exit $rc
# Hoptics Link end to end against the reference board (tools/hxlink_peer.py), on this machine only
D=$(mktemp -d /tmp/hx_link_e2e.XXXXXX); P=$((20000 + RANDOM % 20000))
HOME=$D python3 ../tools/hxlink_peer.py pair K7QM-2HXA-9PRD-W4RT >/dev/null
HOME=$D python3 ../tools/hxlink_peer.py serve --name TEST_G3 --kind repeater --id a1b2c3d4e5f6 --port $P --bind 127.0.0.1 >/dev/null 2>&1 & PID=$!
sleep 1
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I$J link_peer_test.cpp /tmp/hx_cjson.o -lmbedcrypto -o "$D/t"
"$D/t" $P; rc=$?; kill $PID; rm -rf "$D"; [ $rc -eq 0 ] || exit $rc
