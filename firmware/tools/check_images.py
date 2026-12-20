#!/usr/bin/env python3
"""Checks the files of a release before anyone installs them: check_images.py FOLDER PROJECT_VER"""
import hashlib, os, struct, sys
d, ver = sys.argv[1], sys.argv[2]
def load(n):
    b = open(os.path.join(d, n), "rb").read()
    assert open(os.path.join(d, n + ".sha256")).read().strip() == hashlib.sha256(b).hexdigest(), n + ": wrong checksum file"
    print(n, len(b), "bytes, SHA-256", hashlib.sha256(b).hexdigest()); return b
app, full = load("hoptics_p4.bin"), load("hoptics_p4.factory.bin")
assert app[0] == 0xE9 and struct.unpack("<H", app[12:14])[0] == 18, "not an ESP32-P4 app"
assert app[48:80].split(b"\0")[0].decode() == ver, "version isn't " + ver
assert hashlib.sha256(app[:-32]).digest() == app[-32:], "app's own hash is wrong"
assert len(app) <= 0x500000, "too big for its slot"
assert full[0x2000] == 0xE9 and full[0x8000:0x8002] == b"\xaa\x50", "no bootloader or partition table"
assert full[0x50000:] == app, "the app isn't at 0x50000"
assert set(full[0x9000:0x49000]) == {0xFF}, "settings area isn't blank"
parts = {}
for i in range(0x8000, 0x8C00, 32):
    if full[i:i + 2] != b"\xaa\x50": break
    parts[full[i + 12:i + 28].split(b"\0")[0].decode()] = struct.unpack("<II", full[i + 4:i + 12])
assert parts["nvs"] == (0x9000, 0x40000) and parts["otadata"] == (0x4A000, 0x2000) and parts["ota_0"] == (0x50000, 0x500000), parts
print("images OK: version", ver, "- app uses %d%% of its slot" % (len(app) * 100 // 0x500000))
