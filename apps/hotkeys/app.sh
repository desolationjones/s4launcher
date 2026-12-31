#!/bin/sh
# === LAUNCHER APP ===
# id: hotkeys
# name: Hotkeys and Encoders
# version: 1.3.1
# description: Button chords for apps and actions, and encoder curves for the S-4 app.
# exec: ./hotkeys
# mode: foreground
# requires: launcher>=1.5.2
# services: S31hotkeys
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: test | Show a test message | /opt/launcher/bin/s4-overlay toast "Hotkeys work" -s 2 | always
# === END ===
# install: the default chord, the task switcher (only if there are no chords yet), and hotkeys inside the S-4 app (libs4hook.so, which the
# Launcher's S-4 entry preloads when /opt/launcher/hook.enabled exists; the S-4 app must restart to pick it up).
# Also the encoder curves (knobs/, shared with the standalone patch: see knobs/s4-knobs), off until turned on here.
ROOT=${LAUNCHER_ROOT:-/opt/launcher}
case "$1" in
  install)
    mkdir -p "$APP_DATA"
    if [ ! -f "$APP_DATA/hotkeys.conf" ]; then
      cat >"$APP_DATA/hotkeys.conf" <<'CONF'
# Hotkeys: CHORD = action (launcher:home, launch:APPID, or APPID:ACTIONID from an app's action: lines)
PROJECT+CONFIG+PERFORM = launcher:switcher
CONF
    fi
    [ -n "$OLD_VERSION" ] || touch "$ROOT/hook.enabled"
    sh ./knobs/s4-knobs install launcher || exit 1
    ;;
  uninstall)
    rm -f "$ROOT/hook.enabled"
    k=/opt/s4-knobs/s4-knobs; [ -f "$k" ] || k=./knobs/s4-knobs
    sh "$k" remove launcher
    ;;
esac
exit 0
