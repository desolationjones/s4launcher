#!/bin/sh
# === LAUNCHER APP ===
# id: factory
# name: S-4 (factory)
# version: 1.3.0
# system: yes
# mode: background
# description: The stock Torso S-4 app.
# exec: sleep 1; P=""; [ -f /opt/launcher/hook.enabled ] && [ -f /opt/launcher/lib/libs4hook.so ] && P=/opt/launcher/lib/libs4hook.so; for h in /opt/launcher/hooks/*.so; do [ -f "$h" ] && P="$P $h"; done; [ -f /opt/s4-knobs/libs4knobs.so ] && P="/opt/s4-knobs/libs4knobs.so $P"; [ -n "$P" ] && export LD_PRELOAD="$P"; start-stop-daemon -b -S -m -p /var/run/S4-service.pid -x /usr/bin/S4-service
# stop: start-stop-daemon -K --retry INT/2/TERM/2/KILL/2 -p /var/run/S4-service.pid
# === END ===
# Built into the Launcher: always listed first and can't be removed. Starts the S-4 app's supervisor like the stock
# init script (the sleep gives jackd a moment after boot). If /opt/launcher/hook.enabled exists (the Hotkeys app sets
# it), the S-4 app gets libs4hook.so preloaded for overlays and hotkeys, plus any library an app puts (as a link)
# in /opt/launcher/hooks/ (MIDI Routing's libs4midi.so). The encoder curves (/opt/s4-knobs, from Hotkeys and Encoders or
# the standalone patch) go first, so that overlays see the real turns. Nothing of the S-4 app on disk is changed either way.
exit 0
