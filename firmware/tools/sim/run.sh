#!/bin/bash
# Hoptics P4 UI simulator: build, render every page and pop-up in all 5 themes, run the tap checks, make a contact sheet.
#   bash firmware/tools/sim/run.sh [outdir] [script ...]
# Defaults: outdir /tmp/hx_sim_out; scripts: scripts/pages.txt in every theme, then scripts/taps.txt in theme 0.
# Extra scripts given on the command line run in every theme instead. Env: LVGL_DIR, BUILD, THEMES ("0 1 2 3 4"), JOBS.
set -u
SIM="$(cd "$(dirname "$0")" && pwd)"; FW="$(cd "${FW:-$SIM/../..}" && pwd)"
OUT="${1:-/tmp/hx_sim_out}"; shift || true
LVGL_DIR="${LVGL_DIR:-/tmp/p4b/deps/lvgl__lvgl}"; BUILD="${BUILD:-/tmp/hx_sim_build_$(echo "$FW" | md5sum | cut -c1-8)}"; THEMES="${THEMES:-0 1 2 3 4}"; JOBS="${JOBS:-2}"
EMOJI="$FW/main/fonts/emoji20.bin"; [ -f "$EMOJI" ] || EMOJI="/tmp/p4b/main/fonts/emoji20.bin"
[ -f "$LVGL_DIR/lvgl.h" ] || { echo "LVGL 9.3 not found at $LVGL_DIR (set LVGL_DIR)"; exit 2; }
make -s -C "$SIM" -j"$JOBS" FW="$FW" LVGL_DIR="$LVGL_DIR" BUILD="$BUILD" EMOJI="$EMOJI" || { echo "sim build failed"; exit 2; }
mkdir -p "$OUT"; rm -f "$OUT"/t*_*.png "$OUT"/log_*.txt "$OUT"/contact_sheet*.png
rc=0
if [ $# -gt 0 ]; then
  for t in $THEMES; do for s in "$@"; do "$BUILD/hx_sim" --theme "$t" --out "$OUT" --script "$s" >> "$OUT/log_t$t.txt" 2>&1 || rc=1; done; done
else
  for t in $THEMES; do "$BUILD/hx_sim" --theme "$t" --out "$OUT" --script "$SIM/scripts/pages.txt" > "$OUT/log_t$t.txt" 2>&1 || rc=1; done
  "$BUILD/hx_sim" --theme 0 --out "$OUT" --script "$SIM/scripts/taps.txt" > "$OUT/log_taps.txt" 2>&1 || rc=1
  "$BUILD/hx_sim" --theme 0 --out "$OUT" --script "$SIM/scripts/power.txt" > "$OUT/log_power.txt" 2>&1 || rc=1
fi
python3 -I "$SIM/contact_sheet.py" "$OUT" || echo "(no contact sheet: needs python3 with Pillow)"
echo "PNGs: $(ls "$OUT"/t*_*.png 2>/dev/null | wc -l) in $OUT   logs: $OUT/log_*.txt"
grep -h -E "FAIL|ERROR|\[Warn\]|\[Error\]" "$OUT"/log_*.txt | sort | uniq -c | sort -rn | head -20
[ $rc = 0 ] && echo "sim OK" || echo "sim: some checks FAILED (see logs)"
exit $rc
