#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Installs Wi-Fi FPV: builds the receive driver for the running kernel and the app, then puts both in place.
#   ./install.sh                 run it again after a kernel update
#   ./install.sh --build-only    build, install nothing
#   ./install.sh --uninstall
# Run it as yourself: it asks for your password only for the steps that need it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); work=$here/.build; cd "$here"
say() { printf '\n%s\n' "$*"; }
die() { printf '\nStopped: %s\n' "$*" >&2; exit 1; }
[ "${1:-}" = --uninstall ] && exec sudo "$here/app/install.sh" --uninstall
[ "$(id -u)" != 0 ] || die "run this as yourself, without sudo."

# 1. Is this a computer it can work on?
card=
for d in /sys/bus/pci/devices/*; do
	case "$(cat "$d/vendor") $(cat "$d/device")" in
	"0x14c3 0x7922" | "0x14c3 0x0616" | "0x0b48 0x7922") card="MT7922" ;;
	"0x14c3 0x7961" | "0x14c3 0x0608") card="MT7921 (untested: please report how it goes)" ;;
	esac
done
[ -n "$card" ] || [ "${1:-}" = --build-only ] || die "no MediaTek MT7922 or MT7921 Wi-Fi card in a PCIe or M.2 slot. USB adapters don't work with this app."
[ "$(uname -m)" = x86_64 ] || die "only 64-bit PCs (x86_64) are supported."
kver=$(uname -r); . /etc/os-release
read -r _ sig _ < /proc/version_signature 2>/dev/null || die "this needs an Ubuntu kernel (Ubuntu, Mint, Pop and similar with Ubuntu's own kernel)."
[[ $sig == *-generic ]] || die "only Ubuntu's -generic kernels are supported, this is $kver."
sig=${sig%-generic}; series=$(cut -d. -f1,2 <<< "$sig")
case $series in 6.8 | 7.0) ;; *) die "no driver patch for kernel $series. Supported: Ubuntu's 6.8 and 7.0." ;; esac
[ "$(df --output=avail -k "$here" | tail -1)" -gt 2500000 ] || die "less than 2.5 GB free on this disk."
say "Card: ${card:-none}. Kernel: $kver."

# 2. Packages
need=()
for p in build-essential git curl patch python3 flex bison pkg-config libsdl2-dev libjpeg-dev "linux-headers-$kver" mokutil; do
	dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q 'ok installed' || need+=("$p")
done
command -v ffmpeg > /dev/null || [ -n "$(ls ~/.local/bin/ffmpeg ~/bin/ffmpeg ~/tools/bin/ffmpeg 2>/dev/null)" ] || need+=(ffmpeg)
if [ ${#need[@]} -gt 0 ]; then
	say "Installing packages: ${need[*]}"
	sudo apt-get install -y "${need[@]}" || die "apt could not install the packages. Run: sudo apt update, then try again."
fi

# 3. Driver: mt-wifi-sdr at a known commit, on top of this kernel's own mt76 source
sdr=$work/mt-wifi-sdr rev=0228e70 mt76=drivers/net/wireless/mediatek/mt76; mkdir -p "$work"
built() { [ "$(cat "$work/built" 2>/dev/null)" = "$rev $kver $(cat patches/*.patch | sha256sum)" ] && [ -s "$sdr/build/mt76/mt7921/mt7921e.ko" ]; }
if built; then
	say "Driver: already built for this kernel."
else
	say "Driver: downloading and building. The first time takes a few minutes."
	[ -d "$sdr/.git" ] || git clone --quiet https://github.com/snokvist/mt-wifi-sdr "$sdr"
	git -C "$sdr" -c advice.detachedHead=false checkout --quiet "$rev"
	[ -x "$sdr/.toolchain/nds32/bin/nds32le-elf-as" ] || { bash "$sdr/tools/nds32-binutils.sh" > "$work/toolchain.log" 2>&1 || die "building the assembler failed, see $work/toolchain.log"; rm -rf "$sdr"/.toolchain/binutils-*; }
	case $sig in *~*) tag=Ubuntu-hwe-$series-${sig/\~/_} ;; *) tag=Ubuntu-$sig ;; esac
	rm -rf "$work/linux"
	git clone --quiet --depth 1 --filter=blob:none --sparse --branch "$tag" -c advice.detachedHead=false \
		"https://git.launchpad.net/~ubuntu-kernel/ubuntu/+source/linux/+git/${UBUNTU_CODENAME:-$VERSION_CODENAME}" "$work/linux" 2> "$work/source.log" ||
		die "could not get the source of kernel $sig (tag $tag), see $work/source.log"
	git -C "$work/linux" sparse-checkout set "$mt76" 2>> "$work/source.log"
	p=$here/patches/mt76-sdr-ubuntu-$series.patch; [ -e "$p" ] || p=$sdr/driver/mt76-sdr-ubuntu-$series.patch
	NDS32_CROSS=$sdr/.toolchain/nds32/bin/nds32le-elf- MT76_PATCH=$p KMAKE_ARGS="CONFIG_DEBUG_INFO_BTF_MODULES=" \
		bash "$sdr/tools/build.sh" "$work/linux/$mt76" > "$work/driver.log" 2>&1 || die "building the driver failed, see $work/driver.log"
	rm -rf "$work/linux"; echo "$rev $kver $(cat patches/*.patch | sha256sum)" > "$work/built"
fi

# 4. App
say "App: building."
./build.sh
[ "${1:-}" = --build-only ] && { say "Built. Nothing was installed."; exit 0; }
say "Installing. This needs your password."
sudo "$here/app/install.sh"
