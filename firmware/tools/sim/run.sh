#!/bin/bash
# Hoptics P4 UI simulator: build, run every script in scripts/ (every theme unless the script says otherwise), check
# the taps, make contact sheets, and print PASS/FAIL per script. Exit code 0 only if every script passed.
#   bash firmware/tools/sim/run.sh [outdir] [script ...]       (no scripts given: every scripts/*.txt)
# A script can steer how it is run with lines at the top:
#   #@ themes 0                    run only in these themes (default: $THEMES)
#   #@ each RG_MODE 1 2 3 4        run once per value with that environment variable set; shots get a _<value> suffix
# Env: FW, LVGL_DIR, BUILD, THEMES ("0 1 ... 14"), JOBS.
set -u
SIM="$(cd "$(dirname "$0")" && pwd)"; FW="$(cd "${FW:-$SIM/../..}" && pwd)"
OUT="${1:-/tmp/hx_sim_out}"; shift || true
LVGL_DIR="${LVGL_DIR:-/tmp/p4b/deps/lvgl__lvgl}"; THEMES="${THEMES:-$(seq -s " " 0 14)}"; JOBS="${JOBS:-2}"
[ -f "$LVGL_DIR/lvgl.h" ] || { echo "LVGL 9.3 not found at $LVGL_DIR (set LVGL_DIR)"; exit 2; }
# Build dir keyed on the firmware path AND what every object depends on globally (LVGL version, the LVGL Kconfig
# stand-in, the Makefile's flags), so another LVGL or config never reuses stale objects. -MMD covers header edits.
KEY="$( { echo "$FW" "$LVGL_DIR"; cat "$LVGL_DIR/lv_version.h" "$SIM/include/sim_kconfig.h" "$SIM/Makefile"; } | md5sum | cut -c1-8)"
BUILD="${BUILD:-/tmp/hx_sim_build_$KEY}"
EMOJI="$FW/main/fonts/emoji20.bin"; [ -f "$EMOJI" ] || EMOJI="/tmp/p4b/main/fonts/emoji20.bin"
make -s -C "$SIM" -j"$JOBS" FW="$FW" LVGL_DIR="$LVGL_DIR" BUILD="$BUILD" EMOJI="$EMOJI" || { echo "sim build failed"; exit 2; }
mkdir -p "$OUT"; rm -f "$OUT"/t*_*.png "$OUT"/log_*.txt "$OUT"/contact_sheet*.png
[ $# -gt 0 ] && SCRIPTS=("$@") || SCRIPTS=("$SIM"/scripts/*.txt)
rc=0; SUMMARY=""
for s in "${SCRIPTS[@]}"; do
  name="$(basename "$s" .txt)"; log="$OUT/log_$name.txt"; : > "$log"
  th="$(sed -n 's/^#@ themes //p' "$s" | head -1)"; th="${th:-$THEMES}"
  each="$(sed -n 's/^#@ each //p' "$s" | head -1)"; var="${each%% *}"; vals="${each#* }"; [ -n "$each" ] || vals="-"
  fails=0; runs=0
  for t in $th; do
    for v in $vals; do
      runs=$((runs + 1)); echo "=== $name theme $t${each:+ $var=$v}" >> "$log"
      before="$(ls "$OUT"/t"$t"_*.png 2>/dev/null)"
      if [ "$v" = "-" ]; then "$BUILD/hx_sim" --theme "$t" --out "$OUT" --script "$s" >> "$log" 2>&1 || fails=$((fails + 1))
      else env "$var=$v" "$BUILD/hx_sim" --theme "$t" --out "$OUT" --script "$s" >> "$log" 2>&1 || fails=$((fails + 1))
        for f in $(ls "$OUT"/t"$t"_*.png 2>/dev/null); do         # this run's shots get the value as a suffix
          echo "$before" | grep -qx "$f" || mv "$f" "${f%.png}_$v.png"
        done
      fi
    done
  done
  checks="$(grep -c -E '^  (PASS|FAIL)' "$log")"; nf="$(grep -c -E '^  FAIL|^ERROR' "$log")"
  if [ $fails -eq 0 ] && [ "$nf" -eq 0 ]; then st=PASS; else st=FAIL; rc=1; fi
  SUMMARY+="$(printf '%-4s %-16s runs %-3d checks %-4d failed %d' "$st" "$name" $runs "$checks" "$nf")"$'\n'
done
python3 -I "$SIM/contact_sheet.py" "$OUT" || echo "(no contact sheet: needs python3 with Pillow)"
echo "PNGs: $(ls "$OUT"/t*_*.png 2>/dev/null | wc -l) in $OUT   logs: $OUT/log_*.txt"
grep -h -E "\[Warn\]|\[Error\]" "$OUT"/log_*.txt | sort | uniq -c | sort -rn | head -20
printf '%s' "$SUMMARY"
[ $rc = 0 ] && echo "sim OK: every script passed" || echo "sim: some scripts FAILED (see the logs above)"
exit $rc
