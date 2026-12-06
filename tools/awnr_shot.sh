#!/bin/bash
# aw-nr visual check: boot into gameplay (A taps), screencap 10 s later, force-stop, then diff against
# logs/shot_off.png (all aw-nr features off). Usage: tools/awnr_shot.sh <tag> [am-start extras]
set -u
TAG=${1:?tag}; shift
P=com.awrecomp.android.nr; F=/sdcard/Android/data/$P/files/awrecomp.log
source "$(dirname "$0")/awnr_boot.sh"
awnr_boot $P $F "$@" || { adb shell am force-stop $P; exit 2; }
for i in 1 2; do sleep 5; done   # 10 s of gameplay without input
[ "$TAG" = off ] && { adb exec-out screencap -p > logs/shot_off.png; adb shell am force-stop $P; echo baseline saved; exit 0; }
adb exec-out screencap -p > logs/shot_$TAG.png
adb shell am force-stop $P
python3 -I - logs/shot_off.png logs/shot_$TAG.png <<'PY'
import sys
import numpy as np
from PIL import Image
a, b = (np.asarray(Image.open(f).convert('L'), dtype=np.float32) for f in sys.argv[1:3])
d = np.abs(a - b)
# 16x16 blocks: a localized break (dark character, missing light shaft) shows as big block diffs.
h, w = (d.shape[0] // 16) * 16, (d.shape[1] // 16) * 16
blocks = d[:h, :w].reshape(h // 16, 16, w // 16, 16).mean(axis=(1, 3))
print(f"{sys.argv[2]}: meandiff={d.mean():.2f} lum={a.mean():.1f}/{b.mean():.1f} "
      f"blocks>40={int((blocks > 40).sum())} blocks>20={int((blocks > 20).sum())} "
      f"verdict={'RED' if (blocks > 40).sum() > 10 else 'GREEN'}")
sys.exit(1 if (blocks > 40).sum() > 10 else 0)
PY
