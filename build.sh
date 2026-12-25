#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="$ROOT/build"
RUNTIME_LIB="${RUNTIME_LIB:-$ROOT/../runtime/usr/local/lib}"
LINK_DIR="${LINK_DIR:-${TMPDIR:-/tmp}/mini-hud-link}"
READELF="${READELF:-$(command -v llvm-readelf || true)}"
if [ -z "$READELF" ] && [ -x "$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-readelf" ]; then
  READELF="$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-readelf"
fi

echo "[0/5] Running host unit tests (test_hud_render, test_hud_bridge, test_apnl6_shim, test_hud_app_host, test_obd_probe)..."
cc -Wall -Wextra -Werror -O2 -I"$ROOT/include" "$ROOT/tests/test_hud_render.c" "$ROOT/src/hud_render.c" -lm -o "${TMPDIR:-/tmp}/test_hud_render_host"
"${TMPDIR:-/tmp}/test_hud_render_host"
rm -f "${TMPDIR:-/tmp}/test_hud_render_host"
cc -Wall -Wextra -Werror -Wno-unused-function -O2 -I"$ROOT/include" "$ROOT/tests/test_hud_bridge.c" "$ROOT/src/hud_render.c" -lm -o "${TMPDIR:-/tmp}/test_hud_bridge_host"
"${TMPDIR:-/tmp}/test_hud_bridge_host"
rm -f "${TMPDIR:-/tmp}/test_hud_bridge_host"
cc -Wall -Wextra -Werror -Wno-unused-function -O2 -I"$ROOT/include" "$ROOT/tests/test_apnl6_shim.c" -lpthread -o "${TMPDIR:-/tmp}/test_apnl6_shim_host"
"${TMPDIR:-/tmp}/test_apnl6_shim_host"
rm -f "${TMPDIR:-/tmp}/test_apnl6_shim_host"
cc -Wall -Wextra -Werror -O2 -I"$ROOT/include" "$ROOT/tests/test_obd_probe.c" "$ROOT/src/obd_proto.c" -lm -lpthread -o "${TMPDIR:-/tmp}/test_obd_probe_host"
"${TMPDIR:-/tmp}/test_obd_probe_host"
rm -f "${TMPDIR:-/tmp}/test_obd_probe_host"
c++ -std=gnu++98 -Wall -Wextra -Werror -O2 -I"$ROOT/include" -I"$ROOT/plugin-app/src" "$ROOT/plugin-app/tests/test_hud_app_host.cpp" -lpthread -o "${TMPDIR:-/tmp}/test_hud_app_host"
"${TMPDIR:-/tmp}/test_hud_app_host"
rm -f "${TMPDIR:-/tmp}/test_hud_app_host"
python3 "$ROOT/plugin-app/tests/test_hud_app_resources.py"

if [ ! -f "$RUNTIME_LIB/libvmostclient.so.1.6.0" ] || [ ! -f "$RUNTIME_LIB/libvmost.so.1.6.0" ]; then
  echo "ERROR: Missing EntryNav2 runtime libraries under RUNTIME_LIB=$RUNTIME_LIB" >&2
  echo "Expected libvmostclient.so.1.6.0 and libvmost.so.1.6.0 pulled from /usr/local/lib on the head unit." >&2
  exit 1
fi

mkdir -p "$OUT_DIR" "$LINK_DIR"

# Ensure exact SONAME symlinks libvmostclient.so.1 and libvmost.so.1
cp -f "$RUNTIME_LIB/libvmostclient.so.1.6.0" "$LINK_DIR/libvmostclient.so.1"
ln -sf "libvmostclient.so.1" "$LINK_DIR/libvmostclient.so"
cp -f "$RUNTIME_LIB/libvmost.so.1.6.0" "$LINK_DIR/libvmost.so.1"
ln -sf "libvmost.so.1" "$LINK_DIR/libvmost.so"

echo "[1/4] Building hud_probe..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra \
  -I"$ROOT/include" \
  "$ROOT/src/hud_probe.c" \
  -L"$LINK_DIR" -lvmostclient -lvmost \
  -Wl,-rpath,/usr/local/lib \
  -Wl,--allow-shlib-undefined \
  -o "$OUT_DIR/hud_probe"

echo "[2/4] Building carplay-shim.so..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra -shared -fPIC \
  -I"$ROOT/include" \
  "$ROOT/src/carplay_shim.c" \
  -ldl -lpthread \
  -Wl,-soname,carplay-shim.so \
  -o "$OUT_DIR/carplay-shim.so"

echo "[3/4] Building rgd_listen..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra \
  -I"$ROOT/include" \
  "$ROOT/src/rgd_listen.c" \
  -o "$OUT_DIR/rgd_listen"

echo "[4/5] Building apnl6-hud-shim.so..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra -shared -fPIC \
  -I"$ROOT/include" \
  "$ROOT/src/apnl6_shim.c" \
  -ldl -lpthread \
  -Wl,-soname,apnl6-hud-shim.so \
  -o "$OUT_DIR/apnl6-hud-shim.so"

echo "[5/6] Building hud_bridge..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra \
  -I"$ROOT/include" \
  "$ROOT/src/hud_bridge.c" \
  "$ROOT/src/hud_render.c" \
  -L"$LINK_DIR" -lvmostclient -lvmost -lm \
  -Wl,-rpath,/usr/local/lib \
  -Wl,--allow-shlib-undefined \
  -o "$OUT_DIR/hud_bridge"

echo "[6/7] Building obd_probe..."
zig cc \
  -target arm-linux-gnueabihf.2.15 \
  -mcpu=cortex_a15+neon \
  -O2 -Wall -Wextra \
  -I"$ROOT/include" \
  "$ROOT/src/obd_probe.c" \
  "$ROOT/src/obd_proto.c" \
  -L"$LINK_DIR" -lvmostclient -lvmost -lm \
  -Wl,-rpath,/usr/local/lib \
  -Wl,--allow-shlib-undefined \
  -o "$OUT_DIR/obd_probe"

python3 "$ROOT/tests/check_diagnostic_assets.py" "$OUT_DIR"

RUNTIME_TAR="${RUNTIME_TAR:-$ROOT/../runtime.tar}"
if [ -f "$RUNTIME_TAR" ]; then
  echo "[7/7] Building CarPlayHudApp.tar (native settings PluginApp)..."
  python3 "$ROOT/plugin-app/toolchain/hud_app_arm.py" build --runtime "$RUNTIME_TAR" --package "$OUT_DIR/CarPlayHudApp.tar"
else
  echo "[7/7] Skipping CarPlayHudApp.tar (set RUNTIME_TAR=/path/to/runtime.tar to build PluginApp)"
fi

echo "=== Verification ==="
for art in "$OUT_DIR/hud_probe" "$OUT_DIR/carplay-shim.so" "$OUT_DIR/apnl6-hud-shim.so" "$OUT_DIR/rgd_listen" "$OUT_DIR/hud_bridge" "$OUT_DIR/obd_probe"; do
  echo "--- $art ---"
  file "$art"
  if [ -n "$READELF" ] && [ -x "$READELF" ]; then
    "$READELF" -h -d --version-info "$art" | grep -E "Machine:|Flags:|NEEDED|Name: GLIBC" | head -n 20
  fi
done
