#!/bin/sh
# btmode.sh: the S-4's Bluetooth radio, off at the factory (dtoverlay=disable-bt in config.txt). Turning it on comments
# that line out (marked, so it can be undone exactly); the console then moves to the other UART by itself and serial
# MIDI keeps working. Takes effect after a restart.
#   btmode.sh status        "configured=on|off running=on|off slot=/dev/mmcblk0pN"
#   btmode.sh set on|off    edit config.txt on the booted boot slot
#   btmode.sh restore       back to the factory setting (used when the app is removed)
#   btmode.sh hook          link libs4midi.so into the Launcher's hooks while Bluetooth is set on or another app has
#                           registered as a user of the MIDI hub (data/midi-routing/hub-users, one app id per line;
#                           ids of apps no longer installed are dropped), else unlink it, so the S-4 app runs without
#                           it unless something can use it (done by set, by hook-user and on install)
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
OFF='#midi-routing-off# '
LOG=/opt/launcher/log/launcher.log
MNT=/tmp/midi-routing-boot
APP=$(cd "$(dirname "$0")" && pwd)
HOOKS=${LAUNCHER_ROOT:-/opt/launcher}/hooks

say() { echo "$*"; echo "$(date '+%Y-%m-%d %H:%M:%S') btmode: $*" >>"$LOG" 2>/dev/null; }
die() { say "ERROR: $*"; exit 1; }

slot() {  # the boot partition the firmware booted from (big-endian u32 in the device tree)
  n=$(od -An -tu1 /proc/device-tree/chosen/bootloader/partition 2>/dev/null | awk '{ print $4 }')
  [ -n "$n" ] && [ "$n" -gt 0 ] || n=$(sed -n 's/^boot_partition=//p' /persistent/autoboot.txt | head -n 1)
  echo "/dev/mmcblk0p$n"
}
mount_slot() {
  dev=$(slot)
  [ -b "$dev" ] || die "boot partition $dev not found"
  mkdir -p "$MNT"
  mountpoint -q "$MNT" || mount -o rw "$dev" "$MNT" || die "cannot mount $dev"
  [ -f "$MNT/config.txt" ] || { umount "$MNT"; die "$dev has no config.txt"; }
}
umount_slot() { sync; umount "$MNT" 2>/dev/null; }
configured() { grep -q '^dtoverlay=disable-bt' "$MNT/config.txt" && echo off || echo on; }
USERS=${LAUNCHER_ROOT:-/opt/launcher}/data/midi-routing/hub-users
users() {  # installed apps registered as hub users
  [ -f "$USERS" ] || return 0
  while read -r id; do [ -n "$id" ] && [ -f "${LAUNCHER_ROOT:-/opt/launcher}/apps/$id/app.sh" ] && echo "$id"; done <"$USERS"
}
hook() {  # needs the slot mounted
  if [ "$(configured)" = on ] || [ -n "$(users)" ]; then mkdir -p "$HOOKS" && ln -sf "$APP/libs4midi.so" "$HOOKS/libs4midi.so"
  else rm -f "$HOOKS/libs4midi.so"; fi
}
running() { [ -e /sys/class/bluetooth/hci0 ] && echo on || echo off; }

set_bt() {
  c="$MNT/config.txt"
  [ "$(configured)" = "$1" ] && return 0
  [ -f "$c.midi-routing.bak" ] || cp -p "$c" "$c.midi-routing.bak"
  if [ "$1" = on ]; then
    awk -v off="$OFF" '/^dtoverlay=disable-bt$/ { print off $0; next } { print }' "$c" >"$c.tmp"
  else
    if grep -q "^$OFF" "$c"; then
      awk -v off="$OFF" 'index($0, off) == 1 { print substr($0, length(off) + 1); next } { print }' "$c" >"$c.tmp"
    else
      die "Bluetooth was not turned on by this app; not changing config.txt"
    fi
  fi
  mv "$c.tmp" "$c" && sync || die "cannot write config.txt"
  say "config.txt on $(slot): Bluetooth $1 (after a restart)"
}

case "$1" in
  status) mount_slot; echo "configured=$(configured) running=$(running) slot=$(slot)"; umount_slot ;;
  set) case "$2" in on | off) ;; *) die "usage: btmode.sh set on|off" ;; esac
       mount_slot; set_bt "$2"; hook; umount_slot ;;
  restore) mount_slot; grep -q "^$OFF" "$MNT/config.txt" && set_bt off; rm -f "$HOOKS/libs4midi.so"; umount_slot ;;
  hook) mount_slot; hook; umount_slot ;;
  *) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
exit 0
