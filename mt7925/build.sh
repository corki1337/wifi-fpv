#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
# Builds mt7925e.ko with receive mode: build.sh MT76_SOURCE KERNEL_BUILD_DIR OUTPUT_DIR
# MT76_SOURCE is drivers/net/wireless/mediatek/mt76 of exactly the running kernel. The system's own mt7925-common stays in use.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); src=$1 kdir=$2 out=$3
rm -rf "$out"; mkdir -p "$out"; cp -r "$src" "$out/mt76"
python3 -B "$here/hook.py" "$out/mt76/mt7925"
make -C "$kdir" M="$out/mt76/mt7925" CONFIG_MT7925_COMMON=m CONFIG_MT7925E=m CONFIG_MT7925U=n CONFIG_DEBUG_INFO_BTF_MODULES= -j"${JOBS:-$(nproc)}" modules
cp "$out/mt76/mt7925/mt7925e.ko" "$out/"
sync
