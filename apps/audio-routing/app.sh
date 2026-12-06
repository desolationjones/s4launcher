#!/bin/sh
# === LAUNCHER APP ===
# id: audio-routing
# name: Audio Routing
# version: 1.2.2
# description: Choose which S-4 signals go to which USB audio channels; optional USB audio click fix.
# exec: ./audio-routing
# mode: foreground
# requires: launcher>=1.4.0
# services: S29zaudio-routing
# install: sh ./usbmode.sh msd-sync
# uninstall: sh ./usbmode.sh restore
# action: load-slot-1 | Load slot 1 | sh ./audio-routing-ctl load 1 | always
# action: load-slot-2 | Load slot 2 | sh ./audio-routing-ctl load 2 | always
# action: load-slot-3 | Load slot 3 | sh ./audio-routing-ctl load 3 | always
# === END ===
# The routing service (init.d/S29zaudio-routing -> audio-routing-service) applies $APP_DATA/routing.conf.
# Removing the app puts the USB port back into gadget mode and removes its mass-storage hook (launcher-msd).
exit 0
