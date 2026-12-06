#!/usr/bin/env bash
# aw-nr self check on the phone, no play session needed: boots the nr app into gameplay (A tapped
# every 0.5 s until then, see awnr_boot.sh), lets the in-app check (cvar awnr_check) run, prints its
# [AWNR-CHK] lines, force-stops. Exit 0 = GREEN, 1 = RED, 2 = no verdict (crash/timeout).
#   tools/awnr_check.sh <shadow|takeover|off> [apk] [extra am-start args, e.g. --es driver system]
set -uo pipefail
MODE=${1:?mode}; shift; APK=""; case "${1:-}" in *.apk) APK=$1; shift;; esac
P=com.awrecomp.android.nr; F=/sdcard/Android/data/$P/files/awrecomp.log
OUT=$(cd "$(dirname "$0")/.." && pwd)/logs/awnr_check_${MODE}.log
[ -n "$APK" ] && { adb install -r "$APK" >/dev/null || exit 2; }
source "$(dirname "$0")/awnr_boot.sh"
t0=$(date +%s); verdict=""
awnr_boot $P $F --es awnr_check "$MODE" "$@" || verdict="CRASH"
while [ -z "$verdict" ] && [ $(( $(date +%s) - t0 )) -lt 240 ]; do
  sleep 5
  verdict=$(adb shell "grep -a -o 'AWNR-CHK\] done verdict=[A-Z]*' $F 2>/dev/null" | tail -1)
  [ -n "$verdict" ] && break
  adb shell pidof $P >/dev/null || { verdict="CRASH"; break; }
done
adb pull $F "$OUT" >/dev/null 2>&1
adb shell am force-stop $P
grep -a "AWNR-CHK\|aw-nr bloom chain\|disabled\|DEVICE_LOST\|Validation Error" "$OUT" | sed 's/^\[[^]]*\] //' | cut -c1-200 | head -60
echo "elapsed=$(( $(date +%s) - t0 ))s ${verdict:-TIMEOUT}"
case "$verdict" in *GREEN) exit 0;; *RED) exit 1;; *) exit 2;; esac
