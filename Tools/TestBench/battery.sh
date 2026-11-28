#!/usr/bin/env bash
# Plays the whole battery one after the other on the same binary, then analyses every log.
# About half an hour. Usage: bash battery.sh [prefix]
HERE="$(cd "$(dirname "$0")" && pwd)"
P="${1:-bat}"
RUNS="${RUNS:-walk:130 view:160 patrol:160 lookat:140 share:130 roam:150 explore:160 stopgo:160 sprint:155 loiter:90 plant:120}"
NAMES=""
for r in $RUNS; do
  s="${r%%:*}"; b="${r##*:}"
  echo ">>> $s ($b s)  $(date +%H:%M:%S)"
  SKIP_BUILD=1 bash "$HERE/run.sh" "${P}_$s" "$b" "$HERE/scenarios/scenario_$s.txt" | tail -1
  NAMES="$NAMES run_${P}_$s"
done
py "$HERE/analyze_battery.py" $NAMES
