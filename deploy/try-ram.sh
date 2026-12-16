#!/bin/sh
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# RAM-only trial launcher for mini-entrynav2-carplay-hud (writes ONLY to /tmp and /run;
# never touches the read-only root filesystem, reverts completely on reboot).
set -eu

say() { echo "try-ram: $*"; }
die() { echo "try-ram: ERROR: $*" >&2; exit 1; }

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
for f in hud-bridge.service CARPLAY.service.d/hud-shim.conf apnl6.service.d/hud-oem-obs.conf; do
    [ -f "$SYS_DIR/$f" ] || die "missing $SYS_DIR/$f"
done

# Pre-flight dynamic loader check before touching any running service
if [ -x /lib/ld-linux-armhf.so.3 ]; then
    missing=$(LD_TRACE_LOADED_OBJECTS=1 LD_WARN=yes LD_BIND_NOW=yes \
        LD_LIBRARY_PATH=/usr/local/lib:/usr/lib:/lib \
        /lib/ld-linux-armhf.so.3 "$BIN_DIR/hud_bridge" 2>&1 | grep -E 'not found|undefined symbol' || true)
    [ -z "$missing" ] || die "head unit libraries incompatible (build from source for this firmware):
$missing"
fi

say "staging binaries into /tmp (RAM only)..."
rm -f /tmp/hud_bridge /tmp/hud_probe /tmp/carplay-shim.so /tmp/apnl6-hud-shim.so
cp "$BIN_DIR/hud_bridge" "$BIN_DIR/hud_probe" "$BIN_DIR/carplay-shim.so" "$BIN_DIR/apnl6-hud-shim.so" /tmp/
chmod 0755 /tmp/hud_bridge /tmp/hud_probe /tmp/carplay-shim.so /tmp/apnl6-hud-shim.so

say "installing RAM-only systemd units under /run/systemd/system..."
mkdir -p /run/systemd/system/CARPLAY.service.d
cp "$SYS_DIR/hud-bridge.service" /run/systemd/system/hud-bridge.service
cp "$SYS_DIR/CARPLAY.service.d/hud-shim.conf" /run/systemd/system/CARPLAY.service.d/hud-shim.conf

HAS_APNL6=0
if [ -x /opt/navi/asia_navi/apnl6 ]; then
    HAS_APNL6=1
    mkdir -p /run/systemd/system/apnl6.service.d
    cp "$SYS_DIR/apnl6.service.d/hud-oem-obs.conf" /run/systemd/system/apnl6.service.d/hud-oem-obs.conf
fi

systemctl daemon-reload
systemctl restart hud-bridge.service

# Wait briefly for /tmp/carplay_rgd.sock
i=0
while [ "$i" -lt 20 ] && [ ! -S /tmp/carplay_rgd.sock ]; do
    sleep 1
    i=$((i + 1))
done
[ -S /tmp/carplay_rgd.sock ] || die "hud_bridge did not create /tmp/carplay_rgd.sock"

# Safe CARPLAY restart: CARPLAY.service uses KillMode=none; never run bare `systemctl restart CARPLAY.service`
say "stopping CARPLAY cleanly (KillMode=none safe sequence)..."
systemctl stop CARPLAY.service || true
for p in $(pidof CARPLAY 2>/dev/null || true); do
    kill -TERM "$p" 2>/dev/null || true
done
i=0
while [ "$i" -lt 25 ] && [ -n "$(pidof CARPLAY 2>/dev/null || true)" ]; do
    sleep 1
    i=$((i + 1))
done
for p in $(pidof CARPLAY 2>/dev/null || true); do
    kill -KILL "$p" 2>/dev/null || true
done
sleep 1
systemctl start CARPLAY.service

if [ "$HAS_APNL6" -eq 1 ]; then
    say "restarting apnl6 with OEM HUD yield observer..."
    systemctl restart apnl6.service || say "note: apnl6.service restart returned non-zero; check systemctl status apnl6.service"
fi

say "RAM-only session active! Start CarPlay navigation on your iPhone to test HUD."
say "Nothing was written to flash; rebooting restores stock behavior completely."
