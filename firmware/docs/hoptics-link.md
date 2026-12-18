# Hoptics Link v1

How a Hoptics P4 Console reads the status of your other Hoptics boards (Hoptics Scope, Hoptics-MC, Hoptics MT, any Linux board) over your home Wi-Fi. No radio airtime is used. v1 is **read-only**: there are no commands.

A working board is in [`tools/hxlink_peer.py`](../tools/hxlink_peer.py) (Python 3 standard library). The console side is `main/link.cpp` and `main/link_fmt.h`. `test/run.sh` checks the two against each other.

## 1. Discovery (UDP 47474)
The console sends the 5 bytes `HXL1?` as a broadcast to port 47474 three times, 0.5 s apart, then listens for 3 s. It only does this when you tap **Find boards**, plus a quiet search every 5 minutes or less often when a paired board stops answering, to follow a new address.

Each board answers the sender (unicast) with one JSON object of 1024 bytes or less:
```json
{"hxl":1,"id":"a1b2c3d4e5f6","name":"BLUFFS_G3_OH","kind":"repeater","fw":"Hoptics Scope 0.3","port":8088}
```
| field | rule |
|---|---|
| `hxl` | 1 |
| `id` | 12 lower-case hex. Use the first 6 bytes of the board's MeshCore public key when it has one. It must stay the same across restarts. |
| `name` | up to 31 bytes, required |
| `kind` | `repeater`, `companion`, `room`, `sensor` or `scope` (up to 15 bytes) |
| `fw` | up to 31 bytes |
| `port` | the TCP port of the status endpoint |

The address comes from the UDP sender, never from the JSON. The console ignores replies from non-private addresses (it accepts only 10/8, 172.16/12, 192.168/16 and 169.254/16).

## 2. Pairing
1. The console makes 80 random bits and shows them as 16 Crockford base32 characters, like `K7QM-2HXA-9PRD-W4RT`. The code is shown once.
2. The user types the code on the board. Before using it, the board:
   - ignores dashes and spaces
   - accepts lower case
   - reads O as 0, and I or L as 1
3. Both sides compute `key = HMAC-SHA256(key="hoptics-link-v1", msg=<16 code characters>)`.

A board may keep keys for several consoles.

## 3. Status (HTTP GET)
```
GET /hxlink/v1/status?c=<console id, 12 hex>&n=<nonce, 32 hex>&m=<64 hex>
m = HMAC-SHA256(key, "req|" + c + "|" + n)
```
The board finds the key whose `m` matches, using a constant-time compare. It answers:
- **401** if no key matches (not paired yet)
- **409** if the nonce was already used
- **404** for any other path

Otherwise it answers **200** with:
- `Content-Length`. Chunked replies are refused.
- `Connection: close`
- a JSON body of 4096 bytes or less, nested no deeper than 4
- `X-HXL-Mac: HMAC-SHA256(key, "rsp|" + n + "|" + body)` as 64 hex characters

The console believes a reply only if that MAC matches its own fresh nonce. It polls every 30 s with a 3 s connect timeout.

All body fields are optional. A field that is out of range or of the wrong type is ignored.
| field | unit / range |
|---|---|
| `name`, `kind`, `fw` | text, as in discovery |
| `uptime_s` | seconds |
| `batt_pct` | 0–100 |
| `batt_mv` | millivolts |
| `temp_c` | °C |
| `rx`, `tx` | packet counts (both or neither) |
| `noise_dbm` | dBm, −160–0 |
| `neighbors` | count |
| `freq_mhz`, `sf`, `bw_khz` | radio settings (all three or none) |
| `airtime_pct` | 0–100 |
| `last_rssi`, `last_snr` | last packet heard (both or neither) |
| `alerts` | up to 3 short strings, shown on the card |

## Security notes
- An attacker on the network can't fake or replay a status reply: it is signed over a nonce the console just made.
- A request is signed too, so a board shows its status only to consoles it is paired with.
- HTTP is not encrypted, so someone on your network can read the status. Don't put secrets in it.
- A device on the network can answer discovery with a paired board's `id`. That points the console's polls at itself, and the card then shows the board as offline or "pair again" until the real board answers. It can't make the console show false data.
