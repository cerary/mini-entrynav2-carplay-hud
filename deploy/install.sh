#!/bin/sh
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Persistent installer for mini-entrynav2-carplay-hud on EntryNav2 (Linux ARMv7).
# Installs binaries into /opt/hud-port/ and guarded systemd units into /etc/systemd/system/,
# then remounts / read-only. Does NOT reboot automatically so you can verify /proc/mounts first.
set -eu

say() { echo "install: $*"; }
die() { echo "install: ERROR: $*" >&2; exit 1; }

case "$0" in
*/*) HERE=${0%/*} ;;
*)   HERE=. ;;
esac
HERE=$(cd "$HERE" && pwd)

BIN_DIR="$HERE"
[ -f "$HERE/build/hud_bridge" ] && BIN_DIR="$HERE/build"
SYS_DIR="$HERE/systemd"
[ -d "$HERE/../systemd" ] && [ ! -d "$SYS_DIR" ] && SYS_DIR="$HERE/../systemd"

for f in hud_bridge hud_probe carplay-shim.so apnl6-hud-shim.so; do
    [ -f "$BIN_DIR/$f" ] || die "missing $BIN_DIR/$f"
done
for f in hud-bridge-persist.service CARPLAY.service.d/hud-shim-persist.conf apnl6.service.d/hud-oem-obs-persist.conf; do
    [ -f "$SYS_DIR/$f" ] || die "missing $SYS_DIR/$f"
done

[ -d /usr/local/lib ] && [ -d /etc/systemd/system ] || die "unexpected filesystem layout: is this an EntryNav2 head unit?"

# Pre-flight dynamic loader check BEFORE touching the read-only root partition
if [ -x /lib/ld-linux-armhf.so.3 ]; then
    missing=$(LD_TRACE_LOADED_OBJECTS=1 LD_WARN=yes LD_BIND_NOW=yes \
        LD_LIBRARY_PATH=/usr/local/lib:/usr/lib:/lib \
        /lib/ld-linux-armhf.so.3 "$BIN_DIR/hud_bridge" 2>&1 | grep -E 'not found|undefined symbol' || true)
    [ -z "$missing" ] || die "head unit libraries incompatible (nothing installed; build from source for this firmware):
$missing"
    say "libraries OK"
fi

ro() {
    sync 2>/dev/null || true
    mount -o remount,ro / || say "WARNING: remount ro failed — run 'sync && mount -o remount,ro /' before power-off!"
}

say "remounting / read-write..."
mount -o remount,rw / || die "cannot remount / rw"
trap 'ro' 0

mkdir -p /opt/hud-port /etc/systemd/system/CARPLAY.service.d /etc/systemd/system/multi-user.target.wants

# Remove old files before copying so a running binary/shared library is never overwritten in place
rm -f /opt/hud-port/hud_bridge /opt/hud-port/hud_probe /opt/hud-port/carplay-shim.so /opt/hud-port/apnl6-hud-shim.so
cp "$BIN_DIR/hud_bridge" "$BIN_DIR/hud_probe" "$BIN_DIR/carplay-shim.so" "$BIN_DIR/apnl6-hud-shim.so" /opt/hud-port/
chmod 0755 /opt/hud-port/hud_bridge /opt/hud-port/hud_probe /opt/hud-port/carplay-shim.so /opt/hud-port/apnl6-hud-shim.so

cp "$SYS_DIR/hud-bridge-persist.service" /etc/systemd/system/hud-bridge.service
ln -sf /etc/systemd/system/hud-bridge.service /etc/systemd/system/multi-user.target.wants/hud-bridge.service
cp "$SYS_DIR/CARPLAY.service.d/hud-shim-persist.conf" /etc/systemd/system/CARPLAY.service.d/hud-shim.conf

if [ -x /opt/navi/asia_navi/apnl6 ]; then
    mkdir -p /etc/systemd/system/apnl6.service.d
    cp "$SYS_DIR/apnl6.service.d/hud-oem-obs-persist.conf" /etc/systemd/system/apnl6.service.d/hud-oem-obs.conf
    say "installed Asia-nav OEM HUD yield drop-in (apnl6.service.d)"
else
    say "no /opt/navi/asia_navi/apnl6 detected — skipped apnl6 OEM yield drop-in"
fi

sync
trap - 0
ro

say "installed into /opt/hud-port and /etc/systemd/system."
say "verify '/' is mounted 'ro' (grep ' / ' /proc/mounts), then run: reboot"
