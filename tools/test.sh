#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Decodes generated signals, clean and noisy, and checks the picture against the scene that went in. Needs python3-numpy.
set -uo pipefail
cd "$(dirname "$0")/.."; d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; bad=0
./wifi-fpv --selftest || bad=1
python3 -B mt7925/pump.py --check && gcc -O2 -Wall -Wextra -o "$d/unpack" mt7925/test.c && "$d/unpack" || { echo "FAIL MT7925 frames"; bad=1; }
one() { # name, snr, port, largest mean error (0-255) allowed, field rate, generator options
	python3 tools/testsignal.py "$d/$1.bin" --snr="$2" "${@:6}" || return 1
	mkdir "$d/$1"; timeout 20 ./wifi-fpv --file "$d/$1.bin" --ant 1 --port "$3" --dump "$d/$1" > /dev/null
	python3 - "$d/$1" "$1" "$4" "$5" <<'P'
import glob, sys
import numpy as np
sys.path.insert(0, 'tools'); import testsignal
want = testsignal.scene() * 255; f = sorted(glob.glob(sys.argv[1] + '/*.ppm')); errs, hue = [], []
for p in f:
    b = open(p, 'rb').read(); w, h = map(int, b.split(b'\n', 1)[0].split()[1:3]); a = np.frombuffer(b[-w * h * 3:], np.uint8).reshape(h, w, 3).astype(float)
    a = a[np.arange(480) * h // 480]; blk = lambda x: x[16:464, 16:624].reshape(28, 16, 38, 16, 3).mean((1, 3))   # 16x16 averages: noise and edges out, colour in
    errs.append(np.abs(blk(a) - blk(want)).mean()); c = lambda x: x - x.mean(-1, keepdims=True); hue.append((c(blk(a)) * c(blk(want))).sum() / (c(blk(want)) ** 2).sum())
ok = len(f) == 12 and h == {50: 576, 60: 480}[int(sys.argv[4])] and max(errs) < float(sys.argv[3])
print(f'{"ok  " if ok else "FAIL"} {sys.argv[2]}: error {np.mean(errs):.1f} (limit {sys.argv[3]}), colour {100 * np.mean(hue):.0f}%'); sys.exit(not ok)
P
}
one ntsc 25 8411 5 60 & a=$!; one pal 25 8412 6 50 --pal & b=$!; one ntsc-weak 1 8413 13 60 & c=$!; one pal-weak 1 8414 13 50 --pal & e=$!; one pal-verynoisy -2 8415 24 50 --pal & g=$!
one ntsc-cut 25 8416 6 60 --cut 9 & h=$!; one pal-cut 25 8417 7 50 --pal --cut 3.3 & i=$!          # no torn picture after missing samples
for p in $a $b $c $e $g $h $i; do wait "$p" || bad=1; done
exit $bad
