#!/bin/sh
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Clean uninstaller for mini-entrynav2-carplay-hud on EntryNav2.
set -eu

say() { echo "uninstall: $*"; }
die() { echo "uninstall: ERROR: $*" >&2; exit 1; }

ro() {
    sync 2>/dev/null || true
    mount -o remount,ro / || say "WARNING: remount ro failed — run 'sync && mount -o remount,ro /' before power-off!"
}

systemctl stop hud-bridge.service 2>/dev/null || true

# Clean any RAM-only units too
rm -f /run/systemd/system/hud-bridge.service \
      /run/systemd/system/CARPLAY.service.d/hud-shim.conf \
      /run/systemd/system/apnl6.service.d/hud-oem-obs.conf

say "remounting / read-write..."
mount -o remount,rw / || die "cannot remount / rw"
trap 'ro' 0

rm -f /etc/systemd/system/multi-user.target.wants/hud-bridge.service \
      /etc/systemd/system/hud-bridge.service \
      /etc/systemd/system/CARPLAY.service.d/hud-shim.conf \
      /etc/systemd/system/apnl6.service.d/hud-oem-obs.conf
rmdir /etc/systemd/system/CARPLAY.service.d 2>/dev/null || true
rmdir /etc/systemd/system/apnl6.service.d 2>/dev/null || true
rm -rf /opt/hud-port

sync
trap - 0
ro

say "removed /opt/hud-port and all systemd units."
say "verify '/' is mounted 'ro' (grep ' / ' /proc/mounts), then run: reboot"
