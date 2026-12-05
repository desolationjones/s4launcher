#!/bin/sh
# === LAUNCHER APP ===
# id: hotkeys
# name: Hotkeys
# version: 1.1.0
# description: Button chords that switch apps or run app actions, also inside the S-4 app.
# exec: ./hotkeys
# mode: foreground
# requires: launcher>=1.2.0
# services: S31hotkeys
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: test | Show a test message | /opt/launcher/bin/s4-overlay toast "Hotkeys work" -s 2 | always
# === END ===
# install: default chords (only if there are none yet), and hotkeys inside the S-4 app (libs4hook.so, which the
# Launcher's S-4 entry preloads when /opt/launcher/hook.enabled exists; the S-4 app must restart to pick it up).
ROOT=${LAUNCHER_ROOT:-/opt/launcher}
case "$1" in
  install)
    mkdir -p "$APP_DATA"
    if [ ! -f "$APP_DATA/hotkeys.conf" ]; then
      cat >"$APP_DATA/hotkeys.conf" <<'CONF'
# Hotkeys: CHORD = action (launcher:home, launch:APPID, or APPID:ACTIONID from an app's action: lines)
CONFIG+PERFORM = hotkeys:test
PROJECT+CONFIG+PERFORM = launcher:switcher
PROJECT+CONFIG+MATERIAL = audio-routing:load-slot-1
PROJECT+CONFIG+GRANULAR = audio-routing:load-slot-2
PROJECT+CONFIG+FILTER = audio-routing:load-slot-3
CONF
    fi
    [ -n "$OLD_VERSION" ] || touch "$ROOT/hook.enabled"
    ;;
  uninstall)
    rm -f "$ROOT/hook.enabled"
    ;;
esac
exit 0
