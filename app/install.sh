#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The part of the installation that needs root. ../install.sh runs it after building.
set -euo pipefail
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
[ "$(id -u)" = 0 ] || { echo "Run this with sudo."; exit 1; }
app=$(cd "$(dirname "$0")" && pwd); sdr=$app/../.build/mt-wifi-sdr
dst=/usr/local/lib/wifi-fpv; pol=/usr/share/polkit-1/actions/io.github.wifi-fpv.policy
desk=/usr/local/share/applications/wifi-fpv.desktop; icon=/usr/local/share/icons/hicolor/scalable/apps/wifi-fpv.svg
units=/etc/systemd/system
if [ "${1:-}" = --uninstall ]; then
	systemctl disable --now wifi-fpv-driver.timer 2>/dev/null || true; systemctl stop wifi-fpv-driver.service 2>/dev/null || true
	rm -rf "$dst" /var/cache/wifi-fpv /var/cache/private/wifi-fpv; rm -f "$pol" "$desk" "$icon" "$units"/wifi-fpv-driver.{service,timer}
	systemctl daemon-reload 2>/dev/null || true
	echo "Removed."; exit 0
fi
if [ -e /dev/mt7921_sdr ]; then echo "Close the running receiver first."; exit 1; fi

built=$sdr/build/mt76/mt7921; [ "${1:-}" != --mt7925 ] || built=$app/../.build/mt7925
install -d -m 755 "$dst" "$dst/tools" "$dst/fonts" "$dst/ai" "$(dirname "$desk")" "$(dirname "$icon")"
r=0; "$app/install-modules" "$built" --ask || r=$?
case $r in 0) reboot= ;; 3) reboot=1 ;; *) exit "$r" ;; esac
install -m 755 "$app/install-modules" "$app/rebuild" "$dst/"
install -m 755 "$app/helper" "$dst/helper"
if [ "${1:-}" = --mt7925 ]; then install -m 755 "$app/mt7925-mode" "$dst/tools/"; else install -m 755 "$sdr/tools/sdr-up.sh" "$sdr/tools/sdr-down.sh" "$dst/tools/"; fi
install -m 755 "$app/../wifi-fpv" "$dst/"
install -m 644 "$app/../fonts/"* "$dst/fonts/"
for f in "$app/../ai/"*.bin; do [ ! -e "$f" ] || install -m 644 "$f" "$dst/ai/"; done
install -m 644 "$app/io.github.wifi-fpv.policy" "$pol"
install -m 644 "$app/wifi-fpv.desktop" "$desk"
install -m 644 "$app/wifi-fpv.svg" "$icon"
# After a kernel update a timer builds the driver again, from this copy that only root can change
rm -rf "$dst/src"; install -d -m 755 "$dst/src/.build"
cp -r --no-preserve=ownership "$app/../install.sh" "$app/../patches" "$app/../mt7925" "$dst/src/"
if [ "${1:-}" = --mt7925 ]; then touch "$dst/src/.experimental"
else cp -a --no-preserve=ownership "$sdr" "$dst/src/.build/"; rm -rf "$dst/src/.build/mt-wifi-sdr/"{build,evidence}; fi
chmod -R go-w,a+rX "$dst/src"
if [ -d /run/systemd/system ]; then
	install -m 644 "$app"/wifi-fpv-driver.{service,timer} "$units/"
	systemctl daemon-reload && systemctl enable --now wifi-fpv-driver.timer 2>/dev/null || echo "Note: could not set up rebuilding after kernel updates. Run install.sh after them."
fi
update-desktop-database "$(dirname "$desk")" 2>/dev/null || true
gtk-update-icon-cache -q -t /usr/local/share/icons/hicolor 2>/dev/null || true
echo "Done. Wi-Fi FPV is in your applications menu."
if [ -n "${reboot:-}" ]; then echo "Restart before the first use, and pick Enroll MOK on the blue screen."; fi
