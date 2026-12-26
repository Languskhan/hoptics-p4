#!/usr/bin/env python3
"""Stand-in map tiles for the simulator (no network): a rough Sacramento Valley in OpenStreetMap's colours, written as
/sd/tiles/<z>/<x>/<y>.png so the real tile loader reads them when the simulator runs with SIM_TILES=1. Rivers, roads and
towns are at their real places to about a mile: enough to see that routes and map line up. Needs Pillow.
    python3 gen_tiles.py [outdir=/sd/tiles] [zmin=7] [zmax=12]"""
import math, os, sys
from PIL import Image, ImageDraw, ImageFont
OUT = sys.argv[1] if len(sys.argv) > 1 else "/sd/tiles"
Z0, Z1 = int(sys.argv[2]) if len(sys.argv) > 2 else 7, int(sys.argv[3]) if len(sys.argv) > 3 else 12
WATER, PARK, LAND = (170, 211, 223), (200, 215, 171), (242, 239, 233)
BOX = (37.4, 40.0, -123.0, -119.8)
RIVERS = [[(40.0,-122.1),(39.75,-122.0),(39.42,-122.0),(39.15,-121.85),(38.9,-121.8),(38.78,-121.63),(38.6,-121.52),(38.45,-121.5),(38.25,-121.55),(38.05,-121.85)],
          [(38.7,-121.16),(38.63,-121.27),(38.57,-121.4),(38.6,-121.51)], [(39.53,-121.5),(39.35,-121.63),(39.13,-121.6),(38.9,-121.6),(38.78,-121.63)]]
LAKES = [[(38.77,-121.12),(38.82,-121.06),(38.75,-121.09),(38.70,-121.1),(38.71,-121.17)], [(39.2,-120.1),(39.23,-119.97),(39.0,-119.95),(38.94,-120.05),(39.08,-120.16)],
         [(39.6,-121.45),(39.6,-121.3),(39.53,-121.4),(39.54,-121.49)], [(38.65,-122.25),(38.6,-122.2),(38.52,-122.12),(38.55,-122.23)]]
PARKS = [[(39.9,-121.2),(39.9,-119.8),(38.5,-119.8),(38.6,-120.6),(39.2,-120.9)], [(39.25,-121.9),(39.25,-121.75),(39.15,-121.75),(39.15,-121.9)]]
MOTOR = [[(40.0,-122.2),(39.5,-122.2),(39.0,-122.05),(38.68,-121.75),(38.58,-121.51),(38.4,-121.48),(38.0,-121.3),(37.4,-121.0)],
         [(37.8,-122.3),(38.1,-122.23),(38.35,-121.98),(38.54,-121.74),(38.58,-121.5),(38.64,-121.4),(38.75,-121.28),(38.9,-121.07),(39.1,-120.95),(39.32,-120.3),(39.5,-119.8)],
         [(38.57,-121.5),(38.56,-121.38),(38.64,-121.18),(38.68,-121.0),(38.73,-120.8),(38.77,-120.3),(38.9,-120.0)], [(38.57,-121.46),(38.4,-121.37),(38.13,-121.26),(37.4,-120.7)]]
ROAD = [[(38.6,-121.5),(38.78,-121.55),(39.13,-121.62),(39.5,-121.55),(39.73,-121.84)], [(38.75,-121.28),(38.9,-121.3),(39.14,-121.58)],
        [(38.54,-121.74),(38.68,-121.77),(39.0,-121.8)], [(38.9,-121.07),(39.22,-121.05)], [(38.9,-121.07),(38.73,-120.8)]]
TOWN = [("Sacramento",38.58,-121.49,3),("Davis",38.545,-121.74,2),("Woodland",38.678,-121.773,2),("Folsom",38.678,-121.176,2),("Roseville",38.752,-121.288,2),("Auburn",38.897,-121.077,2),
        ("Yuba City",39.14,-121.617,2),("Chico",39.728,-121.837,3),("Placerville",38.73,-120.8,2),("Elk Grove",38.409,-121.372,2),("Lodi",38.13,-121.272,2),("Stockton",37.957,-121.29,3),
        ("Vacaville",38.357,-121.988,2),("Oroville",39.514,-121.556,1),("Grass Valley",39.219,-121.061,1),("Rocklin",38.79,-121.236,1),("Colusa",39.214,-122.009,1),("Galt",38.255,-121.3,1)]
def font(sz):
    for p in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",):
        if os.path.exists(p): return ImageFont.truetype(p, sz)
    return ImageFont.load_default()
def px(la, lo, z):
    n = 256 << z; r = math.radians(la)
    return (lo + 180) / 360 * n, (1 - math.asinh(math.tan(r)) / math.pi) / 2 * n
for z in range(Z0, Z1 + 1):
    x0, y0 = px(BOX[1], BOX[2], z); x1, y1 = px(BOX[0], BOX[3], z)
    tx0, ty0, tx1, ty1 = int(x0) >> 8, int(y0) >> 8, int(x1) >> 8, int(y1) >> 8
    im = Image.new("RGB", ((tx1 - tx0 + 1) * 256, (ty1 - ty0 + 1) * 256), LAND); d = ImageDraw.Draw(im)
    P = lambda pts: [(a - tx0 * 256, b - ty0 * 256) for a, b in (px(la, lo, z) for la, lo in pts)]
    for p in PARKS: d.polygon(P(p), PARK)
    for t, la, lo, k in TOWN:
        (a, b), r = P([(la, lo)])[0], k * 1.4 * 2 ** (z - 9) * 6
        d.ellipse((a - r, b - r, a + r, b + r), (224, 223, 223))
    for p in RIVERS: d.line(P(p), WATER, max(2, z - 6), "curve")
    for p in LAKES: d.polygon(P(p), WATER)
    for p in ROAD: d.line(P(p), (252, 214, 164), max(1, z - 8), "curve")
    for p in MOTOR: d.line(P(p), (232, 146, 162), max(2, z - 7), "curve")
    for t, la, lo, k in TOWN:
        if k + z >= 11: d.text(P([(la, lo)])[0], t, (60, 60, 60), font(10 + k), anchor="mm", stroke_width=2, stroke_fill=(255, 255, 255))
    for x in range(tx0, tx1 + 1):
        os.makedirs(f"{OUT}/{z}/{x}", exist_ok=True)
        for y in range(ty0, ty1 + 1):
            im.crop(((x - tx0) * 256, (y - ty0) * 256, (x - tx0 + 1) * 256, (y - ty0 + 1) * 256)).save(f"{OUT}/{z}/{x}/{y}.png")
