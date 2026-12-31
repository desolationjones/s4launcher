#!/bin/sh
# === LAUNCHER APP ===
# id: wifi-setup
# name: Wireless Setup
# version: 1.2.2
# description: Join a Wi-Fi network with the on-screen keyboard or a USB keyboard.
# exec: ./wifi-setup
# mode: foreground
# requires: launcher>=1.0.0
# services: S20wifi-region
# === END ===
# S20wifi-region loads the signed regulatory.db in regdb/ at boot so the Wi-Fi config's country= line takes effect
# (the S-4 ships without it and stays on world rules). See region.sh.
exit 0
