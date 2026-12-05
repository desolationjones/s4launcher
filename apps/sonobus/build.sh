#!/bin/sh
# Builds the SonoBus app into OUTDIR (called by tools/make-app.sh sonobus): SonoBus itself (from
# third_party/sonobus, a checkout of https://github.com/sonosaurus/sonobus v1.7.2), its X server and libraries
# (toolchain/sonobus/bundle.sh) and sonobus-view. Uses the sonobus-build image (toolchain/sonobus/Dockerfile).
set -e
OUT=$1
REPO=$(cd "$(dirname "$0")/../.." && pwd)
cd "$REPO"
[ -d third_party/sonobus ] || git clone --depth 1 --branch 1.7.2 https://github.com/sonosaurus/sonobus third_party/sonobus
docker image inspect s4launcher-build:trixie >/dev/null 2>&1 || docker build -t s4launcher-build:trixie toolchain
docker image inspect sonobus-build:trixie >/dev/null 2>&1 || docker build -t sonobus-build:trixie toolchain/sonobus
RUN() { docker run --rm -v "$REPO":/src -w /src -u "$(id -u):$(id -g)" sonobus-build:trixie "$@"; }
RUN sh -c 'cd third_party/sonobus && { [ -f build-s4/CMakeCache.txt ] || cmake -B build-s4 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS=-mcpu=cortex-a72 -DCMAKE_C_FLAGS=-mcpu=cortex-a72 >/dev/null; } && cmake --build build-s4 --target SonoBus_Standalone -j 6 >/dev/null'
RUN sh toolchain/sonobus/bundle.sh /src/build/sonobus-bundle >/dev/null
RUN sh -c 'cmake -S . -B build/launcher-x -G Ninja >/dev/null && ninja -C build/launcher-x sonobus-view >/dev/null'
cp -R build/sonobus-bundle/. "$OUT/"
cp build/launcher-x/sonobus-view "$OUT/"
cp third_party/sonobus/LICENSE "$OUT/LICENSE-SonoBus" 2>/dev/null || true
