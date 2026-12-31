#!/bin/sh
# Build one app and assemble it as a package folder. make-usb.sh uses it for the apps bundled with the Launcher; on
# its own, the folder can go in the "apps" folder of a USB drive, and the Launcher lists it under "Install from USB"
# (or offers it as an update).
#   tools/make-app.sh ID [OUTDIR]     default OUTDIR: dist/apps/ID
#   NO_BUILD=1 tools/make-app.sh ...  only assemble (build/launcher is up to date)
set -e
ID=$1
[ -n "$ID" ] || { echo "usage: make-app.sh ID [OUTDIR]"; exit 2; }
REPO=$(cd "$(dirname "$0")/.." && pwd)
L=$REPO
B=$REPO/build/launcher
OUT=${2:-$REPO/dist/apps/$ID}
cd "$REPO"
[ -n "$NO_BUILD" ] || toolchain/dbuild sh -c 'cmake -S . -B build/launcher -G Ninja >/dev/null && ninja -C build/launcher >/dev/null'
rm -rf "$OUT"
mkdir -p "$OUT"
A=$L/apps/$ID
cp "$A/app.sh" "$OUT/"
[ -d "$A/init.d" ] && cp -R "$A/init.d" "$OUT/"
for f in "$A"/*.sh "$A"/*-ctl; do [ -f "$f" ] && [ "$(basename "$f")" != app.sh ] && [ "$(basename "$f")" != build.sh ] && cp "$f" "$OUT/"; done
case "$ID" in
  midi-routing) cp "$B/midi-routing" "$B/ble-midid" "$B/libs4midi.so" "$OUT/" ;;
  audio-routing) cp "$B/audio-routing" "$B/audio-routing-service" "$OUT/" ;;
  hotkeys) cp "$B/hotkeys" "$B/hotkeysd" "$OUT/"; mkdir "$OUT/knobs"; cp "$B/libs4knobs.so" "$L/knobs/s4-knobs" "$L/knobs/VERSION" "$OUT/knobs/" ;;
  wifi-setup) cp "$B/wifi-setup" "$B/s4-regdom" "$OUT/"; cp -R "$A/regdb" "$OUT/" ;;
  terminal) cp "$B/terminal" "$OUT/" ;;
  sample-server) cp "$B/sample-server" "$OUT/" ;;
  link-clock) cp "$B/link-clock-ui" "$OUT/" ;;
  *) ;;
esac
# an app's own build step (programs not built by CMake: the SMB tools, link-clock)
if [ -x "$A/build.sh" ]; then sh "$A/build.sh" "$OUT"; fi
echo "$ID $(sed -n 's/^# version: //p' "$OUT/app.sh"): $OUT"
