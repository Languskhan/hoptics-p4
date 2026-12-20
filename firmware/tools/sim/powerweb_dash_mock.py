#!/usr/bin/env python3
# Dashboard check: serves main/web_assets.h (page, CSS, JS) with the device's security headers and a fake API on
# http://127.0.0.1:PORT, so the page can be rendered in headless Chrome against normal or hostile data.
#   python3 -I powerweb_dash_mock.py <firmware dir> <port> <mode>
#   mode: normal | hostile (long/HTML/emoji names, huge numbers) | missing (fields left out) | garbage (not JSON)
# Any script the page manages to run from the data would set window.pwned or call /pwned (logged as PWNED).
import http.server, json, re, sys

FW, PORT, MODE = sys.argv[1], int(sys.argv[2]), sys.argv[3]
src = open(FW + "/main/web_assets.h", encoding="utf-8").read()
def asset(name):
    m = re.search(r'static const char ' + name + r'\[\] = R"HX\((.*?)\)HX";', src, re.S)
    return m.group(1).encode()
FILES = {"/": (asset("WEB_INDEX"), "text/html; charset=utf-8"), "/app.css": (asset("WEB_CSS"), "text/css"),
         "/app.js": (asset("WEB_JS"), "text/javascript")}
CSP = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; "
       "frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
XSS = '<img src=x onerror="window.pwned=1;fetch(\'/pwned\')"><script>window.pwned=2</script>'
LONG = "W" * 120

def status():
    pk = [{"age": 3, "tx": False, "type": "ADVERT", "hops": 2, "via": "a1b2", "rssi": -97.5, "snr": 6.25, "len": 120},
          {"age": 65, "tx": True, "type": "TXT", "hops": 0, "via": "", "rssi": 0, "snr": 0, "len": 40}]
    ct = [{"name": "Placerville RPT", "type": "Repeater", "hops": 1, "heard": 120,
           "rs": {"age": 300, "mv": 4012, "up": 864000, "noise": -112, "rx": 12345, "tx": 6789, "air": 120, "dups": 4, "q": 0}},
          {"name": "Mike", "type": "Chat", "hops": 255, "heard": -1}]
    s = {"ver": "0.4.8", "name": "BLUFFS P4", "id": "AB" * 32, "up": 93784,
         "radio": {"ok": True, "freq": 909.875, "bw": 62.5, "sf": 9, "cr": 5, "pwr": 22, "rx": 1500, "tx": 80, "err": 12,
                   "err_weak": 10, "err_strong": 2, "noise": -110, "air": 0.512},
         "gps": {"data": True, "view": 12, "fix": True, "sats": 9, "hdop": 0.9, "lat": 38.69, "lon": -121.23, "share": False},
         "wifi": {"ssid": "HomeNet", "ip": "192.168.1.50", "rssi": -58},
         "heap": {"int": 180000, "ps": 30000000, "int_min": 120000, "int_big": 90000},
         "diag": {"boots": 42, "wifi_drops": 1, "rejoins": 0, "resets": ["Power on", "Restart (update or settings)"]},
         "app": {"run": "ota_0", "next": "ota_1", "pend": False},
         "ota": {"state": 0, "pct": 0, "ver": "", "note": ""},
         "mqtt": {"dropped": 0, "slots": [{"on": True, "up": True, "sent": 1234, "drops": 0, "down": 0, "note": "Connected"},
                                          {"on": True, "up": False, "sent": 0, "drops": 3, "down": 700, "note": "Low on memory (18 KB block), retrying"}]},
         "packets": pk, "contacts": ct}
    if MODE == "hostile":
        s["name"] = XSS; s["ver"] = XSS[:31]; s["wifi"]["ssid"] = XSS[:32]; s["up"] = 4294967295
        s["radio"].update(rx=4294967295, tx=4294967295, err=4294967295, err_weak=4294967295, air=1e30, freq=1e300)
        s["heap"].update(int=4294967295, ps=4294967295)
        s["diag"]["resets"] = [XSS] * 5; s["diag"]["boots"] = 4294967295
        s["ota"] = {"state": 4, "pct": 100, "ver": XSS[:31], "note": XSS[:63]}
        s["mqtt"]["slots"][0]["note"] = XSS; s["mqtt"]["dropped"] = 4294967295
        names = [XSS, LONG, "\U0001F4E1\U0001F525 Emoji \U0001F9EA‍", "‮RTL override", "a\nb\tc", "&lt;&amp;&gt;"]
        s["contacts"] = [{"name": names[i % len(names)], "type": "Repeater", "hops": 63, "heard": 4294967295,
                          "rs": {"age": 4294967295, "mv": 65535, "up": 4294967295, "noise": -32768, "rx": 4294967295,
                                 "tx": 4294967295, "air": 4294967295, "dups": 4294967295, "q": 255}} for i in range(40)]
        s["packets"] = [{"age": 4294967295, "tx": False, "type": "RAW", "hops": 255, "via": XSS[:16], "rssi": -32768.0,
                         "snr": 1e9, "len": 65535}] * 20
    elif MODE == "missing":
        for k in ("radio", "gps", "wifi", "heap", "diag", "app", "ota", "mqtt", "packets"): s.pop(k, None)
        s["contacts"] = [{"name": "No fields"}, {}]
    return s

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype); self.send_header("Content-Security-Policy", CSP)
        self.send_header("X-Content-Type-Options", "nosniff"); self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        p = self.path.split("?")[0]
        if p == "/pwned": print("PWNED", flush=True); return self.send(404, b"", "text/plain")
        if p in FILES: return self.send(200, *FILES[p])
        if p == "/api/status":
            if MODE == "garbage": return self.send(200, b"{\"ver\":\"0.4.8\",<<garbage", "application/json")
            return self.send(200, json.dumps(status()).encode(), "application/json")
        if p == "/api/mqtt":
            c = {"on": True, "lm_on": True, "c_on": True, "iata": "SMF", "c_url": "mqtts://mqtt.sacmesh.org:8883", "c_auth": 2,
                 "c_user": XSS[:63] if MODE == "hostile" else "bluffs", "c_pass_set": True}
            if MODE == "missing": c = {}
            return self.send(200, json.dumps(c).encode(), "application/json")
        if p == "/api/ft":
            f = [{"name": "ft_20261215_181500.csv", "size": 18234}, {"name": "ft_nodate_000123.csv", "size": 900}]
            if MODE == "hostile": f = [{"name": XSS, "size": 4294967295}] * 3
            if MODE == "missing": return self.send(200, b"{}", "application/json")
            return self.send(200, json.dumps({"sd": True, "files": f}).encode(), "application/json")
        self.send(404, b"{}", "application/json")
    def do_POST(self):
        self.send(401, b'{"ok":false}', "application/json")

http.server.ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
