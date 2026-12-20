#!/bin/sh
# Builds link-clock (the Link service) into the Link Clock package in OUTDIR (called by tools/make-app.sh). It links
# Ableton Link (GPL-2.0-or-later, header-only), fetched at a fixed tag into build/third_party/, so it is built here
# rather than by CMake, and the package carries Link's licence files and source location in licenses/.
set -e
OUT=$1
REPO=$(cd "$(dirname "$0")/../.." && pwd)
LINK_TAG=Link-4.1.1
LINK=build/third_party/link
cd "$REPO"
if [ "$(git -C "$LINK" describe --tags 2>/dev/null)" != "$LINK_TAG" ]; then
  rm -rf "$LINK"
  git clone -q --depth 1 --branch "$LINK_TAG" --recurse-submodules --shallow-submodules https://github.com/Ableton/link.git "$LINK"
fi
toolchain/dbuild sh -c "g++ -std=c++20 -O2 -mcpu=cortex-a72 -Wall -DLINK_PLATFORM_LINUX=1 \
  -isystem $LINK/include -isystem $LINK/modules/asio-standalone/asio/include \
  -o build/link-clock apps/link-clock/src/link-clock.cpp -static-libstdc++ -static-libgcc -lpthread \
  -Wl,-Bstatic -latomic -Wl,-Bdynamic"
cp build/link-clock "$OUT/"
mkdir -p "$OUT/licenses"
cp "$LINK/LICENSE.md" "$OUT/licenses/ableton-link-LICENSE.md"
cp "$LINK/GNU-GPL-v2.0.md" "$OUT/licenses/GNU-GPL-v2.0.md"
cp "$LINK/modules/asio-standalone/LICENSE_1_0.txt" "$OUT/licenses/asio-LICENSE_1_0.txt"
cat >"$OUT/licenses/SOURCE.txt" <<TXT
link-clock is GPL-2.0-or-later because it includes Ableton Link ($LINK_TAG).
Its source: apps/link-clock/src/link-clock.cpp and apps/midi-routing/src/S4MidiClient.h in
https://github.com/desolationjones/s4launcher (the tag or commit of this release).
Ableton Link $LINK_TAG: https://github.com/Ableton/link/tree/$LINK_TAG (with its asio-standalone submodule).
TXT
