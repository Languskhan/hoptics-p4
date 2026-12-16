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
J=${IDF_PATH:-/home/claude/esp/esp-idf}/components/json/cJSON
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
