#!/bin/sh
# === LAUNCHER APP ===
# id: sonobus
# name: SonoBus
# version: 1.0.0
# description: Wireless audio with other SonoBus users (sonobus.net), with SonoBus's own controls on the S-4 screen.
# exec: ./sonobus-view
# mode: foreground
# requires: launcher>=1.3.0
# services: S34sonobus
# install: sh ./app.sh install
# uninstall: sh ./app.sh uninstall
# action: start | Start SonoBus | sh ./sonobus-ctl start | always
# action: stop | Stop SonoBus | sh ./sonobus-ctl stop | always
# action: toggle | Start or stop SonoBus | sh ./sonobus-ctl toggle | always
# action: status | Show SonoBus status | sh ./sonobus-ctl status | always
# === END ===
# SonoBus 1.7.2 (GPLv3, https://github.com/sonosaurus/sonobus) with a virtual X server (Xvfb) it draws into, since
# the S-4 has no X11; sonobus-view shows that screen. SonoBus keeps running in the background after leaving the app
# (stop it with MOD + TRIANGLE in the app, or a Hotkeys action). Its JACK ports are SonoBus:in_1/2 and out_1/2;
# Audio Routing (1.2.0 or later) chooses what they connect to.
case "$1" in
  install)
    mkdir -p "$APP_DATA/home"
    # started at power-on only when it was running at the last shutdown (sonobus-ctl keeps $APP_DATA/autostart)
    ;;
  uninstall)
    sh ./sonobus-ctl stop >/dev/null 2>&1
    rm -f /tmp/sbx
    ;;
esac
exit 0
