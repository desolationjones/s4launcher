#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu

factory=$(cd "$(dirname "$0")/../apps/factory" && pwd)/app.sh
root=$(mktemp -d)
root=$(cd "$root" && pwd -P)
trap 'rm -rf "$root"' EXIT
mkdir -p "$root/bin" "$root/hooks" "$root/lib"
cat > "$root/bin/start-stop-daemon" <<'STUB'
#!/bin/sh
printf '%s\n' "${LD_PRELOAD:-}"
STUB
cat > "$root/bin/sleep" <<'STUB'
#!/bin/sh
exit 0
STUB
chmod +x "$root/bin/"*
unset LD_PRELOAD
export LAUNCHER_ROOT=$root
export PATH="$root/bin:$PATH"

expect() {
    actual=$(sh "$factory" run)
    [ "$actual" = "$1" ] || {
        printf 'Expected "%s", got "%s"\n' "$1" "$actual" >&2
        exit 1
    }
}

expect ''
touch "$root/stock.so" "$root/provider.so" "$root/hooks/other.so" "$root/lib/libs4hook.so" "$root/hook.enabled"
ln -s "$root/stock.so" "$root/hooks/libs4midi.so"
fallback="$root/lib/libs4hook.so $root/hooks/libs4midi.so $root/hooks/other.so"
expect "$fallback"
ln -s "$root/provider.so" "$root/hooks/midi-provider"
ln -s "$root/provider.so" "$root/hooks/provider-alias.so"
expect "$root/lib/libs4hook.so $root/hooks/other.so $root/provider.so"
rm "$root/hooks/provider-alias.so" "$root/provider.so"
expect "$fallback"
rm "$root/hooks/midi-provider"
expect "$fallback"
printf 'Factory MIDI preload cases passed.\n'
