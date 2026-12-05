# Build toolchain

Binaries for the S-4 are built natively (arm64, no emulation) in a **Debian 13 "trixie"** container. Trixie has
glibc 2.41 and GCC 14, the same as the device (S-4 OS 2.2.0, Buildroot 2025.08.3: glibc 2.41, GCC 14.3 libstdc++).
Library `-dev` packages come from apt, and the device provides the matching runtime `.so`s (libjack.so.0,
libasound.so.2, libdrm, libfreetype).

## One-time setup (macOS, Apple Silicon)

```bash
brew install colima docker
colima start --vm-type vz --arch aarch64 --cpu 6 --memory 6 --disk 40
```

After a Mac reboot, run `colima start` again. Any arm64 Linux machine with Docker works too.

## Use

```bash
toolchain/dbuild <command...>        # run anything in the build container, repo mounted at /src
toolchain/check-compat <binary>      # verify a binary's libs + symbol versions exist on the S-4 (over ssh)
```

The image (`s4launcher-build:trixie`) is built from `toolchain/Dockerfile` on first use. After editing the
Dockerfile, rebuild it with `docker build -t s4launcher-build:trixie toolchain`.

## Caveat

Debian's library versions don't exactly match Buildroot's. Linking only against libraries that exist on the device,
and running `check-compat` on each new binary, catches any mismatch (a missing soname, or a needed GLIBC/GLIBCXX
version the device lacks).
