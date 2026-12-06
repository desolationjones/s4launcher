# Native arm64 build environment matching the S-4 runtime:
# Debian 13 "trixie" = glibc 2.41 + GCC 14 (device: Buildroot 2025.08.3, glibc 2.41, GCC 14.3 libstdc++).
# ksmbd-tools is not built against: the Sample Server app ships its binary (apps/sample-server/build.sh).
FROM debian:trixie

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates file zip \
      libjack-jackd2-dev libasound2-dev libdrm-dev libfreetype-dev \
      ksmbd-tools \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
