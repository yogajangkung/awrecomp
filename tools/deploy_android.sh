#!/usr/bin/env bash
# Install the APK, push the extracted game, and launch it.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APK="${AWRECOMP_APK:-$ROOT/android/app/build/outputs/apk/debug/app-debug.apk}"
PKG="com.awrecomp.android"
DEST="/sdcard/Android/data/$PKG/files/game"

test -f "$APK" || { echo "APK not found: $APK" >&2; exit 1; }
adb get-state >/dev/null 2>&1 || { echo "No adb device connected" >&2; exit 1; }

adb install -r "$APK"
adb shell mkdir -p "$DEST"
echo "Pushing game data (~6.6 GB)..."
adb push "$ROOT/dump/." "$DEST/"
# adb push creates shell-owned files with 770 dirs; the app cannot traverse
# those because it is not in ext_data_rw. Make the read-only game tree
# world-readable/traversable.
adb shell chmod -R a+rX "$DEST"
adb shell am force-stop "$PKG" 2>/dev/null || true
adb shell am start -n "$PKG/.MainActivity"
echo "Started $PKG"
