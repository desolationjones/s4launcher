#!/bin/sh
# === LAUNCHER APP ===
# id: sample-server
# name: Sample Server
# version: 1.0.2
# description: Wireless file sharing: open the S-4's samples and projects from a computer on the same network.
# exec: ./sample-server
# mode: foreground
# requires: launcher>=1.4.1
# services: S41sample-server
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: start | Start sharing | sh ./sample-server-ctl start | always
# action: stop | Stop sharing | sh ./sample-server-ctl stop | always
# action: toggle | Start or stop sharing | sh ./sample-server-ctl toggle | always
# action: status | Show the address | sh ./sample-server-ctl status | always
# === END ===
# Off until turned on in the app. Sharing uses the kernel's SMB server (ksmbd) with ksmbd.tools from Debian's
# ksmbd-tools (GPL-2.0; license files in licenses/). While sharing is on, a Launcher msd hook (launcher-msd) stops it
# for USB mass storage.
case "$1" in
  install)
    mkdir -p "$APP_DATA"
    ;;
  uninstall)
    sh ./sample-server-ctl halt >/dev/null 2>&1
    /opt/launcher/bin/launcher-msd remove sample-server
    ;;
esac
exit 0
