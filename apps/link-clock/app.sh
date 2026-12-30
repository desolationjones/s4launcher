#!/bin/sh
# === LAUNCHER APP ===
# id: link-clock
# name: Link Clock
# version: 0.3.0
# description: Ableton Link over Wi-Fi: the S-4 follows the tempo and start/stop of Link apps on the same network.
# exec: ./link-clock-ui
# mode: foreground
# requires: launcher>=1.4.1, midi-routing>=1.1.2
# services: S42link-clock
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: on | Link Clock on | sh ./link-clock-ctl on | always
# action: off | Link Clock off | sh ./link-clock-ctl off | always
# action: toggle | Link Clock on or off | sh ./link-clock-ctl toggle | always
# action: status | Show Link Clock status | sh ./link-clock-ctl status | always
# === END ===
# Off until turned on in the app; then it stays on across restarts. link-clock sends the S-4 app MIDI clock, Start and
# Stop through MIDI Routing's hub (libs4midi.so) and owns the clock while it runs, so a clock on the physical MIDI
# inputs is ignored. It links Ableton Link and is GPL-2.0-or-later (licenses/); the rest of the Launcher is MIT.
case "$1" in
  install)
    mkdir -p "$APP_DATA"
    [ -f "$APP_DATA/link.conf" ] || printf 'enabled=0\nfollow=0\n' >"$APP_DATA/link.conf"
    ;;
  uninstall)
    sh ./link-clock-ctl off >/dev/null 2>&1
    ;;
esac
exit 0
