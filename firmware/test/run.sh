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
# [R] repeater stats parser
T=$(mktemp /tmp/hx_repstat_test.XXXXXX)
g++ -std=c++17 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra repstat_test.cpp -o "$T"
"$T"; rc=$?; rm -f "$T"; exit $rc
