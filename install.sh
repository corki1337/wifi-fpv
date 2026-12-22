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
[ "$(id -u)" != 0 ] || [ "${1:-}" = --build-only ] || die "run this as yourself, without sudo."
root() { if [ "$(id -u)" = 0 ]; then "$@"; else sudo "$@"; fi; }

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
kver=${WIFI_FPV_KVER:-$(uname -r)}	# WIFI_FPV_KVER: for test builds, see tools/test-build.sh
. /etc/os-release
[ ! -e /run/ostree-booted ] || die "image-based systems such as Silverblue and Bazzite aren't supported."
# The kernel's name tells whose it is. The driver has to be built from the same source, so unknown kernels are refused.
case $kver in
*-0.rc*) die "this is a pre-release kernel ($kver). Start a released one." ;;
*.fc[0-9]*.x86_64) family=fedora ;;
*-arch[0-9]*-[0-9]* | *-[0-9]*-lts) family=arch ;;
*)
	if [[ $kver =~ ^[0-9.]+(\+[a-z0-9.~]+)?-amd64$ ]]; then family=debian
	elif [[ $kver == *-generic ]] && read -r _ sig _ < /proc/version_signature 2>/dev/null && [[ $sig == *-generic ]]; then family=ubuntu
	else die "unknown kernel $kver. Supported: the standard kernels of Ubuntu, Debian, Fedora and Arch (linux, linux-lts)."; fi ;;
esac
if [ $family = ubuntu ]; then ver=${sig%-generic}; else ver=${kver%%[-+]*}; fi
series=$(cut -d. -f1,2 <<< "$ver")
sdr=$work/mt-wifi-sdr
case $family-$series in
ubuntu-6.8) patch=$here/patches/mt76-sdr-ubuntu-6.8.patch ;;
ubuntu-7.0 | *-6.12 | *-6.18) patch=$sdr/driver/mt76-sdr-ubuntu-7.0.patch ;;
*-7.2) patch=$sdr/driver/mt76-sdr.patch ;;
*-7.3 | *-7.4) patch=$here/patches/mt76-sdr-7.3.patch ;;
*) die "no driver patch for kernel $series. Supported: 6.8 and 7.0 on Ubuntu; 6.12, 6.18, 7.2, 7.3 and 7.4 on Debian, Fedora and Arch." ;;
esac
[ "$(df --output=avail -k "$here" | tail -1)" -gt 2500000 ] || die "less than 2.5 GB free on this disk."
say "Card: ${card:-none}. Kernel: $kver."

# 2. Packages
case $family in
ubuntu | debian)
	pkgs=(build-essential git curl ca-certificates xz-utils patch python3 flex bison pkg-config libsdl2-dev libjpeg-dev "linux-headers-$kver" mokutil openssl) media=ffmpeg
	have() { dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q 'ok installed'; }
	get() { root apt-get install -y "$@"; }; update="sudo apt update && sudo apt upgrade" ;;
fedora)
	pkgs=(gcc gcc-c++ make git curl xz patch diffutils python3 flex bison pkgconf-pkg-config SDL2-devel libjpeg-turbo-devel elfutils-libelf-devel "kernel-devel-$kver" mokutil openssl) media=ffmpeg-free
	have() { rpm -q --whatprovides "$1" > /dev/null 2>&1; }
	get() { root dnf install -y "$@"; }; update="sudo dnf upgrade" ;;
arch)
	h=linux-headers; [[ $kver == *-lts ]] && h=linux-lts-headers
	pkgs=(base-devel git curl python sdl2-compat libjpeg-turbo "$h") media=ffmpeg
	have() { pacman -Qq "$1" > /dev/null 2>&1; }
	get() { root pacman -S --needed --noconfirm "$@"; }; update="sudo pacman -Syu" ;;
esac
need=()
for p in "${pkgs[@]}"; do have "$p" || need+=("$p"); done
command -v ffmpeg > /dev/null || [ -n "$(ls ~/.local/bin/ffmpeg ~/bin/ffmpeg ~/tools/bin/ffmpeg 2>/dev/null)" ] || need+=($media)
if [ ${#need[@]} -gt 0 ]; then
	say "Installing packages: ${need[*]}"
	get "${need[@]}" || die "could not install the packages. Update the system ($update), restart, then try again."
fi
[ -e "/lib/modules/$kver/build/Makefile" ] || die "the headers for the running kernel $kver aren't there, probably because a newer kernel is installed. Update the system ($update), restart, then try again."

# 3. Driver: mt-wifi-sdr at a known commit, on top of this kernel's own mt76 source
rev=0228e70 mt76=drivers/net/wireless/mediatek/mt76; mkdir -p "$work"
built() { [ "$(cat "$work/built" 2>/dev/null)" = "$rev $kver $(cat patches/*.patch | sha256sum)" ] && [ -s "$sdr/build/mt76/mt7921/mt7921e.ko" ]; }
if built; then
	say "Driver: already built for this kernel."
else
	say "Driver: downloading and building. The first time takes a few minutes."
	[ -d "$sdr/.git" ] || git clone --quiet https://github.com/snokvist/mt-wifi-sdr "$sdr"
	git -C "$sdr" -c advice.detachedHead=false checkout --quiet "$rev"
	[ -x "$sdr/.toolchain/nds32/bin/nds32le-elf-as" ] || { bash "$sdr/tools/nds32-binutils.sh" > "$work/toolchain.log" 2>&1 || die "building the assembler failed, see $work/toolchain.log"; rm -rf "$sdr"/.toolchain/binutils-*; }
	rm -rf "$work/linux"; : > "$work/source.log"
	src() { git clone --quiet --depth 1 --filter=blob:none --sparse --branch "$2" -c advice.detachedHead=false "$1" "$work/linux" 2>> "$work/source.log"; }
	if [ $family = ubuntu ]; then
		case $ver in *~*) tag=Ubuntu-hwe-$series-${ver/\~/_} ;; *) tag=Ubuntu-$ver ;; esac
		src "https://git.launchpad.net/~ubuntu-kernel/ubuntu/+source/linux/+git/${UBUNTU_CODENAME:-$VERSION_CODENAME}" "$tag"
	else	# these three don't change this driver: the kernel's own source is the right one
		tag=v${ver%.0}
		src https://github.com/gregkh/linux "$tag" || src https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git "$tag"
	fi || die "could not get the source of kernel $ver (tag $tag), see $work/source.log"
	git -C "$work/linux" sparse-checkout set "$mt76" 2>> "$work/source.log"
	NDS32_CROSS=$sdr/.toolchain/nds32/bin/nds32le-elf- MT76_PATCH=$patch KMAKE_ARGS="CONFIG_DEBUG_INFO_BTF_MODULES=" \
		bash "$sdr/tools/build.sh" "$work/linux/$mt76" "/lib/modules/$kver/build" > "$work/driver.log" 2>&1 || die "building the driver failed, see $work/driver.log"
	! grep -q "undefined!" "$work/driver.log" || die "the driver doesn't fit this kernel, see $work/driver.log"
	rm -rf "$work/linux"; echo "$rev $kver $(cat patches/*.patch | sha256sum)" > "$work/built"
fi

# 4. App
say "App: building."
./build.sh
[ "${1:-}" = --build-only ] && { say "Built. Nothing was installed."; exit 0; }
say "Installing. This needs your password."
sudo "$here/app/install.sh"
