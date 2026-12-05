#!/bin/sh
# Assemble SonoBus with the X server it needs into one folder for the S-4 (which has no X11):
#   toolchain/sonobus/bundle.sh OUTDIR
# OUTDIR/bin: sonobus, Xvfb (patched to find xkbcomp in /tmp/sbx), xkbcomp; OUTDIR/lib: their libraries (and the
# X libraries of sonobus-view),
# except those the S-4 has and must be its own (C runtime, ALSA, JACK); OUTDIR/share/xkb: keyboard data;
# OUTDIR/share/licenses: the license file of each Debian package bundled.
# Runs inside the sonobus-build image; SonoBus itself must be built first (third_party/sonobus/build-s4).
set -e
OUT=$1
[ -n "$OUT" ] || { echo "usage: bundle.sh OUTDIR" >&2; exit 2; }
SB=/src/third_party/sonobus/build-s4/SonoBus_artefacts/Release/Standalone/sonobus
rm -rf "$OUT"; mkdir -p "$OUT/bin" "$OUT/lib" "$OUT/share"
cp "$SB" /usr/bin/xkbcomp "$OUT/bin/"
strip "$OUT/bin/sonobus"
# Xvfb runs "<XkbBinDirectory>/xkbcomp"; the directory is compiled in as /usr/bin. Point it at /tmp/sbx (same length),
# which the app links to its bin folder.
sed 's|/usr/bin\x00|/tmp/sbx\x00|' /usr/bin/Xvfb >"$OUT/bin/Xvfb"; chmod 755 "$OUT/bin/Xvfb"
strings "$OUT/bin/Xvfb" | grep -qx /tmp/sbx || { echo "Xvfb patch failed" >&2; exit 1; }
cp -r /usr/share/X11/xkb "$OUT/share/xkb"
# libraries: everything the binaries need, plus the X libraries JUCE opens at run time
skip='^(ld-linux|libc\.|libm\.|libdl\.|librt\.|libpthread\.|libstdc\+\+|libgcc_s|libasound|libjack|libopus|libfreetype|linux-vdso)'
extra="libXtst.so.6 libXi.so.6 libX11.so.6 libXext.so.6 libXinerama.so.1 libXrandr.so.2 libXcursor.so.1 libXrender.so.1 libXfixes.so.3 libxcb.so.1 libXau.so.6 libXdmcp.so.6"
for x in $extra; do echo "/usr/lib/aarch64-linux-gnu/$x"; done >/tmp/libs
for b in "$OUT/bin/Xvfb" "$OUT/bin/xkbcomp"; do
  ldd "$b" | awk '/=> \// { print $3 }' >>/tmp/libs
done
for x in $extra; do ldd "/usr/lib/aarch64-linux-gnu/$x" | awk '/=> \// { print $3 }' >>/tmp/libs; done
sort -u /tmp/libs | while read -r l; do
  basename "$l" | grep -Eq "$skip" && continue
  cp -L "$l" "$OUT/lib/"
done
# the license files of every Debian package bundled (SonoBus's own is copied by apps/sonobus/build.sh)
mkdir -p "$OUT/share/licenses"
{ for f in /usr/bin/Xvfb /usr/bin/xkbcomp /usr/share/X11/xkb; do echo "$f"; done; ls -d "$OUT"/lib/* | sed 's|.*/|/usr/lib/aarch64-linux-gnu/|'; } |
  while read -r f; do dpkg -S "$f" 2>/dev/null | head -n 1 | cut -d: -f1; done | sort -u | while read -r pkg; do
  [ -f "/usr/share/doc/$pkg/copyright" ] && cp "/usr/share/doc/$pkg/copyright" "$OUT/share/licenses/$pkg"
done
du -sh "$OUT"
