#!/bin/sh
# === LAUNCHER APP ===
# id: midi-routing
# name: MIDI Routing
# version: 1.0.1
# description: Bluetooth (BLE) MIDI devices such as the OP-1 Field, played into the S-4 app through its DIN or USB input.
# exec: ./midi-routing
# mode: foreground
# requires: launcher>=1.3.0
# services: S32midi-routing
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: ble-on | BLE MIDI on | sh ./midi-routing-ctl ble on | always
# action: ble-off | BLE MIDI off | sh ./midi-routing-ctl ble off | always
# action: reconnect | Reconnect BLE MIDI | sh ./midi-routing-ctl reconnect | always
# action: status | Show BLE MIDI status | sh ./midi-routing-ctl status | always
# action: input-din | BLE MIDI into the S-4 as DIN | sh ./midi-routing-ctl input din | always
# action: input-usb | BLE MIDI into the S-4 as USB | sh ./midi-routing-ctl input usb | always
# === END ===
# Bluetooth is off at the factory: the MIDI Routing screen turns it on (needs a restart). While it is on, libs4midi.so
# is linked into /opt/launcher/hooks/, so the Launcher preloads it into the S-4 app; with Bluetooth off the S-4 app
# runs without it.
ROOT=${LAUNCHER_ROOT:-/opt/launcher}
case "$1" in
  install)
    mkdir -p "$APP_DATA"
    [ -f "$APP_DATA/ble.conf" ] || printf 'enabled=1\ntarget=auto\n' >"$APP_DATA/ble.conf"
    [ -f "$APP_DATA/s4-input" ] || echo din >"$APP_DATA/s4-input"
    sh ./btmode.sh hook
    ;;
  uninstall)
    rm -f "$ROOT/hooks/libs4midi.so"
    sh ./btmode.sh restore
    ;;
esac
exit 0
