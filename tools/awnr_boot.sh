# Sourced by the aw-nr loop scripts. awnr_boot <package> <device log> [am-start extras...]:
# starts the app and presses A every 0.5 s from launch (through the Bink intro and menus) until
# gameplay (fixed 40 s; ~34 s measured on the ferry save), then stops. A is sent both as a 200 ms hold on
# the overlay button and as a gamepad BUTTON_A key event. Returns 1 on crash or 150 s timeout.
AWNR_A_X=1352; AWNR_A_Y=412   # overlay A button (VirtualPadView: 0.8665w, 0.5729h), 1560x720 landscape
awnr_boot() {
  local p=$1 f=$2; shift 2
  adb shell am force-stop "$p"; adb shell rm -f "$f"
  adb shell am start -n "$p/com.awrecomp.android.MainActivity" "$@" >/dev/null
  local t0=$(date +%s) n=0
  while [ $(( $(date +%s) - t0 )) -lt 150 ]; do
    (adb shell "input swipe $AWNR_A_X $AWNR_A_Y $AWNR_A_X $AWNR_A_Y 200; input keyevent KEYCODE_BUTTON_A" &)
    sleep 0.5
    if [ $(( ++n % 4 )) -eq 0 ]; then
      adb shell pidof "$p" >/dev/null || { echo "app exited during boot"; return 1; }
      if [ $(( $(date +%s) - t0 )) -ge 40 ]; then echo "gameplay assumed after 40s, A presses stopped"; return 0; fi
    fi
  done
  echo "no gameplay after 150s"; return 1
}
