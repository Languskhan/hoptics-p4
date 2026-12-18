#!/usr/bin/env python3
"""Hoptics Link v1 reference board (peer). Python 3 standard library only.

Lets a Hoptics P4 Console find this machine on the local network, pair with it, and read its status.
Use it as a starting point for Hoptics Scope (openHop plugin) or any Linux board. Spec: docs/hoptics-link.md

  python3 hxlink_peer.py pair K7QM-2HXA-9PRD-W4RT     # type the code the console shows (once per console)
  python3 hxlink_peer.py serve --name BLUFFS_G3_OH --kind repeater
  python3 hxlink_peer.py list | forget <n>

Read-only by design: it answers discovery and signed status requests, nothing else. Pairing keys are kept in
~/.hoptics-link.json (mode 600). Replace status() with your board's real numbers.
"""
import argparse, hashlib, hmac, json, os, re, socket, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT_UDP = 47474
B32 = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
STORE = os.path.expanduser("~/.hoptics-link.json")
START = time.time()


def norm_code(s):
    out = ""
    for c in s.upper():
        if c in "- ":
            continue
        c = {"O": "0", "I": "1", "L": "1"}.get(c, c)
        if c not in B32:
            return None
        out += c
    return out if len(out) == 16 else None


def key_of(code_norm):
    return hmac.new(b"hoptics-link-v1", code_norm.encode(), hashlib.sha256).digest()


def load():
    try:
        with open(STORE) as f:
            d = json.load(f)
        return [bytes.fromhex(k) for k in d.get("keys", []) if re.fullmatch(r"[0-9a-f]{64}", k)]
    except (OSError, ValueError):
        return []


def save(keys):
    fd = os.open(STORE + ".tmp", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump({"keys": [k.hex() for k in keys]}, f)
    os.replace(STORE + ".tmp", STORE)


def status(args):
    """This board's status. Every field is optional; see docs/hoptics-link.md for names and units."""
    return {"name": args.name, "kind": args.kind, "fw": args.fw, "uptime_s": int(time.time() - START)}


def board_id(args):
    if args.id:
        return args.id
    return hashlib.sha256(socket.gethostname().encode()).hexdigest()[:12]


def serve(args):
    keys = load()
    if not keys:
        print("Not paired yet: run 'pair <code>' with the code the console shows.", file=sys.stderr)
    bid = board_id(args)
    hello = json.dumps({"hxl": 1, "id": bid, "name": args.name, "kind": args.kind, "fw": args.fw, "port": args.port},
                       separators=(",", ":")).encode()
    seen, lock = [], threading.Lock()

    def udp():
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(("", PORT_UDP))
        last = 0.0
        while True:
            data, addr = s.recvfrom(64)
            if data == b"HXL1?" and time.time() - last > 0.1:      # at most 10 answers a second
                last = time.time()
                s.sendto(hello, addr)

    class H(BaseHTTPRequestHandler):
        server_version = "HopticsLink/1"
        sys_version = ""

        def log_message(self, *a):
            pass

        def deny(self, code):
            self.send_response(code)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()

        def do_GET(self):
            m = re.fullmatch(r"/hxlink/v1/status\?c=([0-9a-f]{12})&n=([0-9a-f]{32})&m=([0-9a-f]{64})", self.path)
            if not m:
                return self.deny(404)
            c, n, mac = m.groups()
            msg = f"req|{c}|{n}".encode()
            key = next((k for k in keys if hmac.compare_digest(hmac.new(k, msg, hashlib.sha256).hexdigest(), mac)), None)
            if key is None:
                return self.deny(401)                              # not paired with this console (yet)
            with lock:
                if n in seen:
                    return self.deny(409)                          # a nonce is good once
                seen.append(n)
                del seen[:-256]
            body = json.dumps(status(args), separators=(",", ":")).encode()
            if len(body) > 4096:
                return self.deny(500)
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("X-HXL-Mac", hmac.new(key, b"rsp|" + n.encode() + b"|" + body, hashlib.sha256).hexdigest())
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)

    threading.Thread(target=udp, daemon=True).start()
    print(f"Hoptics Link board '{args.name}' id {bid}: discovery on UDP {PORT_UDP}, status on TCP {args.port}")
    ThreadingHTTPServer((args.bind, args.port), H).serve_forever()


def main():
    p = argparse.ArgumentParser(description="Hoptics Link v1 reference board")
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("serve")
    s.add_argument("--name", default=socket.gethostname()[:31])
    s.add_argument("--kind", default="scope")
    s.add_argument("--fw", default="hxlink_peer 1.0")
    s.add_argument("--id", help="12 lower-case hex (default: from the host name)")
    s.add_argument("--port", type=int, default=8088)
    s.add_argument("--bind", default="0.0.0.0")
    pr = sub.add_parser("pair")
    pr.add_argument("code")
    sub.add_parser("list")
    f = sub.add_parser("forget")
    f.add_argument("n", type=int)
    a = p.parse_args()
    if a.cmd == "serve":
        if a.id and not re.fullmatch(r"[0-9a-f]{12}", a.id):
            sys.exit("--id must be 12 lower-case hex characters")
        serve(a)
    elif a.cmd == "pair":
        c = norm_code(a.code)
        if not c:
            sys.exit("That isn't a pairing code (16 characters, like K7QM-2HXA-9PRD-W4RT).")
        keys = load()
        k = key_of(c)
        if k not in keys:
            keys.append(k)
            save(keys)
        print("Paired. Restart 'serve' if it is running.")
    elif a.cmd == "list":
        for i, k in enumerate(load()):
            print(i, "console key", k.hex()[:8] + "...")
    elif a.cmd == "forget":
        keys = load()
        if 0 <= a.n < len(keys):
            del keys[a.n]
            save(keys)


if __name__ == "__main__":
    main()
