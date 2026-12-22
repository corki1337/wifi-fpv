#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Prints what a bug report needs. No names, addresses or network details: read it before you paste it.
cd "$(dirname "$0")/.." || exit 1
clean() { sed -E -e 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/(address)/g' -e "s#$HOME#~#g" -e "s/$(id -un)/(user)/g" -e "s/$(hostname)/(computer)/g"; }
{
	echo "Source:     $(cat VERSION) $(git rev-parse --short HEAD 2>/dev/null)"
	echo "Installed:  $(/usr/local/lib/wifi-fpv/wifi-fpv --version 2>/dev/null || echo 'no, or older than 0.2.0')"
	echo "System:     $(. /etc/os-release; echo "$PRETTY_NAME"), ${XDG_SESSION_TYPE:-?}, ${XDG_CURRENT_DESKTOP:-?}"
	echo "Kernel:     $(uname -r)"
	echo "Driver for: $(ls /usr/local/lib/wifi-fpv/modules 2>/dev/null | tr '\n' ' ')"
	echo "Processor:  $(sed -n 's/^model name.*: //p' /proc/cpuinfo | head -1)"
	for d in /sys/bus/pci/devices/*; do [[ $(cat "$d/class") == 0x028* ]] && echo "Card:       $(cut -c3- "$d/vendor"):$(cut -c3- "$d/device")"; done
	echo "SecureBoot: $(mokutil --sb-state 2>&1 | head -1)"
	echo; echo "Driver messages:"; journalctl -k -b --no-hostname -o short-monotonic 2>/dev/null | grep -E 'sdr:|wfpv|mt792[15]' | tail -25
	for f in toolchain source driver; do [ -s ".build/$f.log" ] && [ ! -e .build/built ] && { echo; echo "End of $f.log:"; tail -15 ".build/$f.log"; }; done
} | clean
