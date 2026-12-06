#!/bin/bash
# Boot to gameplay, stand still 20 s, then walk with the overlay left stick and turn the camera with
# the right stick for ~50 s; pulls the app log to logs/awnr_move.log and force-stops.
P=com.awrecomp.android.nr; F=/sdcard/Android/data/$P/files/awrecomp.log
OUT=$(cd "$(dirname "$0")/.." && pwd)/logs/awnr_move.log
source "$(dirname "$0")/awnr_boot.sh"
awnr_boot $P $F "$@" || { adb shell am force-stop $P; exit 1; }
sleep 20; adb shell "echo MOVE-START >> $F" 2>/dev/null
adb shell "top -H -b -d 1 -n 55 -p $(adb shell pidof $P) -o TID,%CPU,NAME" > "${OUT%.log}_top.txt" &
L="218 505"; R="1310 505"
for d in "218 380" "100 505" "218 630" "336 505" "218 380" "130 420"; do
  adb shell "input swipe $L $d 7000" &
  sleep 2; adb shell "input swipe $R 1430 505 3000" 2>/dev/null; wait
done
adb shell "echo MOVE-END >> $F" 2>/dev/null; sleep 2
adb pull $F "$OUT" >/dev/null; adb shell am force-stop $P; echo "log: $OUT"
