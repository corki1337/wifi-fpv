#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Builds driver and app for a system's newest kernel, in a throwaway container of that system:
#   docker run --rm -v "$PWD:/src:ro" debian:trixie /src/tools/test-build.sh       (also fedora:latest, archlinux:latest)
# It shows that everything compiles and links. Only a computer with the card shows that it receives.
set -euo pipefail
mkdir /w && cd /src && tar c --exclude=./.build --exclude=./.git . | tar x -C /w && cd /w
if command -v apt-get > /dev/null; then apt-get update -qq; apt-get install -y -qq --no-install-recommends linux-headers-amd64 python3-numpy > /dev/null
elif command -v dnf > /dev/null; then dnf install -y -q --setopt=install_weak_deps=False kernel-devel python3-numpy findutils > /dev/null
else pacman -Syu --noconfirm "${ARCH_KERNEL:-linux}-headers" python-numpy > /dev/null; fi
kver=$({ find /lib/modules/ /usr/src/kernels/ -mindepth 1 -maxdepth 1 -printf '%f\n' 2> /dev/null || true; } | sort -V | tail -1)
[ -e "/lib/modules/$kver/build" ] || { mkdir -p "/lib/modules/$kver"; ln -s "/usr/src/kernels/$kver" "/lib/modules/$kver/build"; }
WIFI_FPV_KVER=$kver ./install.sh --build-only || { tail -n 30 .build/*.log; exit 1; }
cp .build/driver.log /tmp/mt7922.log
WIFI_FPV_KVER=$kver ./install.sh --build-only --experimental || { tail -n 30 .build/*.log; exit 1; }
[ "$(modinfo -F vermagic .build/mt7925/mt7925e.ko | cut -d' ' -f1)" = "$kver" ] && echo "mt7925e: built"
grep -E "warning: |WARNING" .build/driver.log | sort | uniq -c | head || true
m=.build/mt-wifi-sdr/build/mt76/mt7921
for f in mt7921-common mt7921e; do echo "$f: $(modinfo -F vermagic "$m/$f.ko")"; done
[ "$(modinfo -F vermagic $m/mt7921e.ko | cut -d' ' -f1)" = "$kver" ]
grep -E "warning: |WARNING" /tmp/mt7922.log | sort | uniq -c | head || true
[ -x "/lib/modules/$kver/build/scripts/sign-file" ] && echo "sign-file: there"
tools/test.sh
