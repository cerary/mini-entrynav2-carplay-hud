#!/bin/sh
# Removes CarPlayHudApp native settings PluginApp from EntryNav2.
# Usage: sh uninstall.sh [--purge]
APP=CarPlayHudApp
DATA=/var/local/data/CarPlayHudApp
ROOT=${CHUD_ROOT:-}
HMI=/opt/hmi
DEST=$ROOT$HMI/data/ro/Plugins/$APP

say() { echo "uninstall: $*"; }
die() { echo "uninstall: ERROR: $*" >&2; exit 1; }

rw() { mount -o remount,rw /; }
ro() { mount -o remount,ro /; }
if [ -n "$ROOT" ]; then
    rw() { :; }
    ro() { :; }
fi

case "${1:-}" in
""|--purge) ;;
*) die "unknown option '$1' (only --purge)" ;;
esac

if [ -d "$DEST" ]; then
    rw || die "cannot remount / rw"
    trap 'ro' 0
    rm -rf "$DEST" || die "cannot remove $DEST"
    command -v sync >/dev/null 2>&1 && sync
    trap - 0
    ro || say "WARN: could not remount / ro"
    say "removed $HMI/data/ro/Plugins/$APP"
else
    say "$HMI/data/ro/Plugins/$APP is not installed"
fi

if [ "${1:-}" = "--purge" ]; then
    rm -rf "$ROOT$DATA" && say "removed data folder $DATA"
else
    say "config kept in $DATA (pass --purge to remove)"
fi
say "reboot head unit to finish"
