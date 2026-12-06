#!/bin/sh
# Adds the SMB server's user-space tools to the Sample Server package in OUTDIR (called by tools/make-app.sh):
# ksmbd.tools from Debian trixie's ksmbd-tools (GPL-2.0), and the libraries it needs that the S-4 lacks (GLib, PCRE2,
# libatomic), with their license files in licenses/. The server itself is the S-4 kernel's ksmbd module.
set -e
OUT=$1
REPO=$(cd "$(dirname "$0")/../.." && pwd)
cd "$REPO"
# images built before ksmbd-tools was added to toolchain/Dockerfile: rebuild
toolchain/dbuild test -x /usr/libexec/ksmbd.tools 2>/dev/null || docker build -q -t s4launcher-build:trixie toolchain >/dev/null
toolchain/dbuild sh -c 'O=build/sample-server-extra; rm -rf $O; mkdir -p $O/lib $O/licenses &&
  cp /usr/libexec/ksmbd.tools $O/ &&
  for l in libglib-2.0.so.0 libpcre2-8.so.0 libatomic.so.1; do cp -L /lib/aarch64-linux-gnu/$l $O/lib/; done &&
  for p in ksmbd-tools libglib2.0-0t64 libpcre2-8-0 libatomic1; do cp /usr/share/doc/$p/copyright $O/licenses/$p; done'
cp -R build/sample-server-extra/. "$OUT/"
