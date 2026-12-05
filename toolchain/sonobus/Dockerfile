# Build image for SonoBus (JUCE): the s4launcher toolchain plus SonoBus's Linux build dependencies, and the X server
# (Xvfb) and X client libraries that the SonoBus app bundles, since the S-4 has no X11.
FROM s4launcher-build:trixie
USER root
RUN apt-get update && apt-get install -y --no-install-recommends \
      git cmake libjack-jackd2-dev libopus-dev libasound2-dev libx11-dev libxext-dev libxinerama-dev \
      libxrandr-dev libxcursor-dev libgl-dev libfreetype-dev libcurl4-openssl-dev pkg-config ca-certificates \
      xvfb x11-xkb-utils xkb-data libxtst-dev \
    && rm -rf /var/lib/apt/lists/*
