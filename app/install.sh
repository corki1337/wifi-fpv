#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The part of the installation that needs root. ../install.sh runs it after building.
set -euo pipefail
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
[ "$(id -u)" = 0 ] || { echo "Run this with sudo."; exit 1; }
app=$(cd "$(dirname "$0")" && pwd); sdr=$app/../.build/mt-wifi-sdr
dst=/usr/local/lib/wifi-fpv; pol=/usr/share/polkit-1/actions/io.github.wifi-fpv.policy
desk=/usr/local/share/applications/wifi-fpv.desktop; icon=/usr/local/share/icons/hicolor/scalable/apps/wifi-fpv.svg
if [ "${1:-}" = --uninstall ]; then rm -rf "$dst"; rm -f "$pol" "$desk" "$icon"; echo "Removed."; exit 0; fi
if [ -e /dev/mt7921_sdr ]; then echo "Close the running receiver first."; exit 1; fi

kver=$(uname -r); key=/var/lib/shim-signed/mok; built=$sdr/build/mt76/mt7921 mods=(mt7921-common mt7921e)
if [ "${1:-}" = --mt7925 ]; then built=$app/../.build/mt7925 mods=(mt7925e); fi
for m in "${mods[@]}"; do
	[ "$(modinfo -F vermagic "$built/$m.ko" 2>/dev/null | cut -d' ' -f1)" = "$kver" ] || { echo "The driver isn’t built for kernel $kver. Run install.sh."; exit 1; }
done
install -d -m 755 "$dst" "$dst/tools" "$dst/fonts" "$dst/modules/$kver" "$(dirname "$desk")" "$(dirname "$icon")"
rm -f "$dst/modules/$kver/"*.ko
for m in "${mods[@]}"; do install -m 644 "$built/$m.ko" "$dst/modules/$kver/"; done
if mokutil --sb-state 2>/dev/null | grep -q enabled && ! grep -qs "\[none\]" /sys/kernel/security/lockdown; then
	# Secure Boot only loads modules signed with a key this computer trusts: make one, once
	if [ ! -e "$key/MOK.priv" ] && ! { grep -qs "new-key" "$(command -v update-secureboot-policy)" && update-secureboot-policy --new-key; }; then
		key=/var/lib/wifi-fpv; install -d -m 700 "$key"	# not Ubuntu: a key of our own
		[ -e "$key/MOK.priv" ] || openssl req -new -x509 -newkey rsa:2048 -nodes -days 36500 -subj "/CN=Wi-Fi FPV driver/" -outform DER \
			-addext "extendedKeyUsage=codeSigning,1.3.6.1.4.1.2312.16.1.2" -keyout "$key/MOK.priv" -out "$key/MOK.der" 2>/dev/null
	fi
	if ! mokutil --test-key "$key/MOK.der" | grep -q 'already enrolled'; then
		echo "Secure Boot is on, so this computer has to be told to trust the driver. This is done once."
		echo "Choose a one-time password now. Then restart; on the blue screen pick Enroll MOK, Continue, Yes, and type it."
		mokutil --import "$key/MOK.der"; reboot=1
	fi
	for m in "${mods[@]}"; do "/lib/modules/$kver/build/scripts/sign-file" sha256 "$key/MOK.priv" "$key/MOK.der" "$dst/modules/$kver/$m.ko"; done
fi
install -m 755 "$app/helper" "$dst/helper"
if [ "${1:-}" = --mt7925 ]; then install -m 755 "$app/mt7925-mode" "$dst/tools/"; else install -m 755 "$sdr/tools/sdr-up.sh" "$sdr/tools/sdr-down.sh" "$dst/tools/"; fi
install -m 755 "$app/../wifi-fpv" "$dst/"
install -m 644 "$app/../fonts/"* "$dst/fonts/"
install -m 644 "$app/io.github.wifi-fpv.policy" "$pol"
install -m 644 "$app/wifi-fpv.desktop" "$desk"
install -m 644 "$app/wifi-fpv.svg" "$icon"
update-desktop-database "$(dirname "$desk")" 2>/dev/null || true
gtk-update-icon-cache -q -t /usr/local/share/icons/hicolor 2>/dev/null || true
echo "Done. Wi-Fi FPV is in your applications menu."
if [ -n "${reboot:-}" ]; then echo "Restart before the first use, and pick Enroll MOK on the blue screen."; fi
