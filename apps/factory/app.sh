#!/bin/sh
# === LAUNCHER APP ===
# id: factory
# name: S-4 (factory)
# version: 1.2.1
# system: yes
# mode: background
# description: The stock Torso S-4 app.
# exec: sh ./app.sh run
# stop: start-stop-daemon -K --retry INT/2/TERM/2/KILL/2 -p /var/run/S4-service.pid
# === END ===
# midi-provider: hooks/midi-provider

[ "${1:-}" = run ] || exit 0

# Give JACK a moment after boot, as in the stock init script.
sleep 1
ROOT=${LAUNCHER_ROOT:-/opt/launcher}
HOOKS=$ROOT/hooks
PRELOAD=
if [ -f "$ROOT/hook.enabled" ] && [ -f "$ROOT/lib/libs4hook.so" ]; then
    PRELOAD=$ROOT/lib/libs4hook.so
fi

# Leave MIDI Routing's symlink in place so removing the provider restores it.
provider=
if [ -L "$HOOKS/midi-provider" ]; then
    target=$(readlink -f "$HOOKS/midi-provider")
    [ -n "$target" ] && [ -f "$target" ] && provider=$target
fi
for hook in "$HOOKS"/*.so; do
    [ -f "$hook" ] || continue
    if [ -n "$provider" ] && { [ "$hook" = "$HOOKS/libs4midi.so" ] || [ "$hook" -ef "$provider" ]; }; then
        continue
    fi
    PRELOAD="$PRELOAD $hook"
done
[ -n "$provider" ] && PRELOAD="$PRELOAD $provider"
[ -n "$PRELOAD" ] && export LD_PRELOAD="$PRELOAD"
exec start-stop-daemon -b -S -m -p /var/run/S4-service.pid -x /usr/bin/S4-service
