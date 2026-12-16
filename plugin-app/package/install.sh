#!/bin/sh
# Installs CarPlayHudApp native settings PluginApp on EntryNav2 (Linux ARMv7).
# Usage: cd /tmp/CarPlayHudApp && sh install.sh
# CHUD_ROOT stands in for / during host offline tests.
APP=CarPlayHudApp
LIB=libCarPlayHudApp.so
DATA=/var/local/data/CarPlayHudApp
GUARD=app-guard

ROOT=${CHUD_ROOT:-}
HMI=/opt/hmi
DEST=$ROOT$HMI/data/ro/Plugins/$APP

say() { echo "install: $*"; }
die() { echo "install: ERROR: $*" >&2; exit 1; }

for tool in ls cp rm mkdir chmod; do
    command -v "$tool" >/dev/null 2>&1 || die "missing '$tool' command"
done

case "$0" in
*/*) here=${0%/*} ;;
*) here=. ;;
esac
here=$(cd "$here" && pwd)

fsize() {
    set -- $(ls -l "$1" 2>/dev/null)
    echo "${5:-}"
}

rw() { mount -o remount,rw /; }
ro() { mount -o remount,ro /; }
if [ -n "$ROOT" ]; then
    rw() { :; }
    ro() { :; }
fi

[ -d "$ROOT$HMI/lib" ] || die "$HMI/lib is missing: is this an EntryNav2 head unit?"
[ -f "$here/FILES" ] || die "$here/FILES is missing"

names=""
n=0
while read -r size name rest; do
    case "$name" in *[!A-Za-z0-9._-]) name=${name%?} ;; esac
    [ -n "$name" ] || continue
    [ -f "$here/$name" ] || die "$name is missing from package"
    got=$(fsize "$here/$name")
    [ "$got" = "$size" ] || die "$name has $got bytes instead of $size"
    names="$names $name"
    n=$((n + 1))
done < "$here/FILES"
case " $names " in *" $LIB "*) ;; *) die "FILES does not list $LIB" ;; esac
say "package OK: $n files"

if [ -z "$ROOT" ] && [ -x /lib/ld-linux-armhf.so.3 ]; then
    missing=$(LD_TRACE_LOADED_OBJECTS=1 LD_WARN=yes LD_BIND_NOW=yes \
        LD_LIBRARY_PATH=/usr/local/lib:/opt/hmi/lib:/usr/lib:/lib \
        /lib/ld-linux-armhf.so.3 "$here/$LIB" 2>&1 | grep -E 'not found|undefined symbol' || true)
    [ -z "$missing" ] || die "head unit lacks required symbols:
$missing"
    say "libraries OK"
fi

rw || die "cannot remount / rw"
trap 'ro' 0
mkdir -p "$DEST" || die "cannot create $DEST"
rm -f "$DEST"/*
for name in $names; do
    cp "$here/$name" "$DEST/$name" || die "cannot copy $name"
done
chmod 755 "$DEST/$LIB" || die "cannot chmod $LIB"
command -v sync >/dev/null 2>&1 && sync
for name in $names; do
    want=$(fsize "$here/$name")
    got=$(fsize "$DEST/$name")
    [ "$got" = "$want" ] || die "$DEST/$name has ${got:-no} bytes instead of $want"
done
trap - 0
ro || say "WARN: could not remount / ro; reboot will restore ro"

if [ -f "$ROOT$DATA/$GUARD" ]; then
    rm -f "$ROOT$DATA/$GUARD" && say "crash guard reset"
fi
[ -f "$ROOT$DATA/app.disable" ] && say "note: $DATA/app.disable exists - remove it to enable"

say "installed $n files into $HMI/data/ro/Plugins/$APP"
say "reboot head unit (or restart HmiMain3D) to load CarPlay HUD settings menu"
