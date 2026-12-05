#!/bin/sh
# Build the Launcher and its bundled apps, and assemble the USB drive contents in dist/launcher-usb/, plus
# dist/launcher-usb-vVERSION.zip with the same contents.
#   tools/make-usb.sh [OUTDIR]
# Copy everything inside OUTDIR (or unzip the zip) to the root of a FAT32 USB drive.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
L=$REPO
OUT=${1:-$REPO/dist/launcher-usb}
cd "$REPO"
toolchain/dbuild sh -c 'cmake -S . -B build/launcher -G Ninja >/dev/null && ninja -C build/launcher >/dev/null'
B=$REPO/build/launcher
VER=$(cat "$L/VERSION")

rm -rf "$OUT"
mkdir -p "$OUT/launcher/bin" "$OUT/launcher/lib" "$OUT/apps"
cp "$L/scripts/s4diagnostics" "$OUT/"
cp "$B/launcher" "$B/s4-overlay" "$L/scripts/launcher-pkg" "$L/scripts/launcher-ctl" "$OUT/launcher/bin/"
cp "$B/libs4hook.so" "$OUT/launcher/lib/"
cp "$L/scripts/install.sh" "$L/scripts/S30s4" "$L/scripts/S30s4.stock" "$L/scripts/uninstall.sh" "$L/VERSION" "$OUT/launcher/"
for app in factory wifi-setup terminal audio-routing hotkeys; do
  mkdir -p "$OUT/launcher/apps/$app"
  cp "$L/apps/$app/app.sh" "$OUT/launcher/apps/$app/"
done
cp "$L/apps/wifi-setup/wifi.sh" "$B/wifi-setup" "$OUT/launcher/apps/wifi-setup/"
cp "$B/terminal" "$OUT/launcher/apps/terminal/"
A=$OUT/launcher/apps/audio-routing
mkdir -p "$A/init.d"
cp "$L/apps/audio-routing/usbmode.sh" "$L/apps/audio-routing/audio-routing-ctl" "$B/audio-routing" "$B/audio-routing-service" "$A/"
cp "$L/apps/audio-routing/init.d/S29zaudio-routing" "$A/init.d/"
H=$OUT/launcher/apps/hotkeys
mkdir -p "$H/init.d"
cp "$B/hotkeys" "$B/hotkeysd" "$H/"
cp "$L/apps/hotkeys/init.d/S31hotkeys" "$H/init.d/"
cat >"$OUT/apps/README.txt" <<'TXT'
Put Launcher app packages here (a folder with an app.sh, a single .sh installer, or a .tar.gz).
The Launcher lists them under "Install from USB" whenever this drive is plugged in.
TXT
cp "$L/docs/USB-README.txt" "$OUT/README.txt"
(cd "$OUT/launcher" && find . -type f ! -name SHA256SUMS | sort | xargs shasum -a 256 >SHA256SUMS)
# a zip of the same contents, to share: unzip onto the root of a FAT32 drive
ZIP="$(dirname "$OUT")/launcher-usb-v$VER.zip"
rm -f "$ZIP"
(cd "$OUT" && zip -qrX "$ZIP" . -x '.*' -x '*/.*')
echo "Launcher v$VER USB contents: $OUT"
echo "Zip: $ZIP"
