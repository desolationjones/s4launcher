#!/bin/sh
# Build the standalone encoder curves patch: dist/encoder-curves/ (install/, uninstall/, README.txt) and a zip of it.
#   tools/make-knobs.sh           NO_BUILD=1: only assemble (build/launcher is up to date)
set -e
cd "$(dirname "$0")/.."
[ -n "$NO_BUILD" ] || toolchain/dbuild sh -c 'cmake -S . -B build/launcher -G Ninja >/dev/null && ninja -C build/launcher s4knobs >/dev/null'
OUT=dist/encoder-curves
VER=$(cat knobs/VERSION)
rm -rf "$OUT"
for k in install uninstall; do
  P=$OUT/$k/encoder-curves
  mkdir -p "$P"
  cp "knobs/usb/$k/s4diagnostics" "$OUT/$k/"
  cp knobs/usb/run.sh knobs/s4-knobs knobs/VERSION "$P/"
  [ $k = uninstall ] || cp build/launcher/libs4knobs.so "$P/"
  (cd "$P" && find . -type f ! -name SHA256SUMS | sort | xargs shasum -a 256 >SHA256SUMS)
done
cp knobs/usb/README.txt LICENSE "$OUT/"
ZIP=dist/s4-encoder-curves-v$VER.zip
rm -f "$ZIP"
(cd "$OUT" && zip -qrX "../../$ZIP" . -x '.*' -x '*/.*')
echo "Encoder curves $VER: $OUT, $ZIP"
