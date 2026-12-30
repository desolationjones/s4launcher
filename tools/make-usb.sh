#!/bin/sh
# Build the Launcher and its bundled apps (every app in apps/, unless listed in NOT_BUNDLED below), and assemble the
# USB drive contents in dist/launcher-usb/, plus dist/launcher-usb-vVERSION.zip with the same contents.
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
cp "$B/launcher" "$B/s4-overlay" "$B/s4-input" "$L/scripts/launcher-pkg" "$L/scripts/launcher-ctl" "$L/scripts/launcher-msd" "$L/scripts/launcher-safemode" "$OUT/launcher/bin/"
cp "$B/libs4hook.so" "$OUT/launcher/lib/"
cp "$L/scripts/install.sh" "$L/scripts/S30s4" "$L/scripts/S30s4.stock" "$L/scripts/uninstall.sh" "$L/VERSION" "$OUT/launcher/"
# Every app in apps/ is bundled, except those listed here (only after agreeing to keep one out of the bundle).
NOT_BUNDLED=""
for d in "$L"/apps/*/; do
  app=$(basename "$d")
  case " $NOT_BUNDLED " in *" $app "*) continue ;; esac
  NO_BUILD=1 sh "$L/tools/make-app.sh" "$app" "$OUT/launcher/apps/$app" >/dev/null
done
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

# The removal stick: takes the Launcher off an S-4 even if its menu doesn't work (see scripts/remove/s4diagnostics).
ROUT="$(dirname "$OUT")/launcher-remove"
rm -rf "$ROUT"; mkdir -p "$ROUT"
cp "$L/scripts/remove/s4diagnostics" "$L/scripts/S30s4.stock" "$ROUT/"
cp "$L/docs/REMOVE-README.txt" "$ROUT/README.txt"
RZIP="$(dirname "$OUT")/launcher-remove-v$VER.zip"
rm -f "$RZIP"
(cd "$ROUT" && zip -qrX "$RZIP" . -x '.*')
echo "Removal zip: $RZIP"
