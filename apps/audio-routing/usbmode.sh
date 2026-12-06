#!/bin/sh
# usbmode.sh: the S-4's USB-C port as USB gadget (dwc2, factory) or as xHCI host (the USB audio click fix).
#
# In xHCI mode an external USB audio interface plugged into the S-4 is driven by the BCM2711's xHCI controller
# (hardware isochronous scheduling, no clicks), but the S-4 can no longer be a USB device for a computer: no USB
# mass storage, USB audio, MIDI or networking over that port. The firmware picks the controller at power-on, so a
# change needs a restart. Mass storage still works: a Launcher msd hook restarts the S-4 in gadget mode for one
# session, and the boot service switches back to xHCI after the drive is ejected.
#
#   usbmode.sh status         prints "configured=dwc2|xhci running=dwc2|xhci msd_pending=0|1 slot=/dev/mmcblk0pN"
#   usbmode.sh set xhci|dwc2  edits config.txt on the booted boot slot (and installs/removes the msd wrapper)
#   usbmode.sh msd-run        (launcher-msd, in place of the factory msd) in xHCI mode: restart in gadget mode for one
#                             mass-storage session; in gadget mode: the factory msd
#   usbmode.sh msd-sync       hook mass storage if the fix is on, else unhook (on install: moves older versions' wrapper)
#   usbmode.sh boot           (boot service) run a pending mass-storage session, then switch back to xHCI
#   usbmode.sh cards pin|unpin  keep USB audio interfaces on ALSA cards 4+ so they can't push the S-4's own cards
#                             (serial MIDI 0, codec 1) around; applied now if the USB audio driver is idle, else at restart
#   usbmode.sh restore        undo everything (used when the app is removed)
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
FLAG=/persistent/audio-routing.msd-once
OFF='#audio-routing-off# '
ADDED='#audio-routing-added#'
MSD=/usr/bin/msd
LOG=/opt/launcher/log/launcher.log
MNT=/tmp/audio-routing-boot

say() { echo "$*"; echo "$(date '+%Y-%m-%d %H:%M:%S') usbmode: $*" >>"$LOG" 2>/dev/null; }
die() { say "ERROR: $*"; exit 1; }

slot() {  # the boot partition the firmware booted from (big-endian u32 in the device tree)
  n=$(od -An -tu1 /proc/device-tree/chosen/bootloader/partition 2>/dev/null | awk '{ print $4 }')
  [ -n "$n" ] && [ "$n" -gt 0 ] || n=$(sed -n 's/^boot_partition=//p' /persistent/autoboot.txt | head -n 1)
  echo "/dev/mmcblk0p$n"
}

mount_slot() {  # mounts the booted boot partition read-write at $MNT
  if [ -n "$USBMODE_TEST_DIR" ]; then MNT=$USBMODE_TEST_DIR; return; fi  # testing: a folder with a config.txt copy
  dev=$(slot)
  [ -b "$dev" ] || die "boot partition $dev not found"
  mkdir -p "$MNT"
  mountpoint -q "$MNT" || mount -o rw "$dev" "$MNT" || die "cannot mount $dev"
  [ -f "$MNT/config.txt" ] || { umount "$MNT"; die "$dev has no config.txt"; }
}
umount_slot() { sync; [ -n "$USBMODE_TEST_DIR" ] || umount "$MNT" 2>/dev/null; }

configured() { grep -q '^otg_mode=1' "$MNT/config.txt" && echo xhci || echo dwc2; }
running() { [ -e /sys/class/udc/fe980000.usb ] && echo dwc2 || echo xhci; }

set_config() {  # set_config xhci|dwc2 (boot slot must be mounted)
  c="$MNT/config.txt"
  [ "$(configured)" = "$1" ] && return 0
  [ -f "$c.audio-routing.bak" ] || cp -p "$c" "$c.audio-routing.bak"
  if [ "$1" = xhci ]; then
    grep -q '^dtoverlay=dwc2' "$c" || die "config.txt has no dtoverlay=dwc2 line; not changing it"
    awk -v off="$OFF" -v add="$ADDED" '
      /^dtoverlay=dwc2/ { print off $0; print add " xHCI host mode for the USB-C port (Audio Routing app)"; print "otg_mode=1"; next }
      { print }' "$c" >"$c.tmp"
  else
    awk -v off="$OFF" -v add="$ADDED" '
      index($0, add) == 1 { skip = 1; next }
      skip && /^otg_mode=1/ { skip = 0; next }
      { skip = 0 }
      index($0, off) == 1 { print substr($0, length(off) + 1); next }
      { print }' "$c" >"$c.tmp"
  fi
  mv "$c.tmp" "$c" && sync || die "cannot write config.txt"
  say "config.txt on $(slot): USB port set to $1 (after a restart)"
}

# Mass storage in xHCI mode: the Launcher's msd hooks (launcher-msd) run "usbmode.sh msd-run" instead of the factory
# msd, which restarts the S-4 in gadget mode for one session.
LMSD=/opt/launcher/bin/launcher-msd
wrap_msd() { "$LMSD" replace audio-routing "$(cd "$(dirname "$0")" && pwd)/usbmode.sh" || die "cannot hook mass storage"; }
# A USB audio interface plugged in at power-on can enumerate before the S-4's own sound cards (always in xHCI mode)
# and take ALSA card 0, pushing the codec from card 1 to card 2; S29jackd starts jackd on hw:1 and fails, and the S-4
# app waits for JACK forever. Pinning keeps USB audio interfaces on cards 4 and up.
MODCONF=/etc/modprobe.d/audio-routing.conf
pin_cards() {
  grep -q 'index=-16' "$MODCONF" 2>/dev/null && return 0  # (older versions wrote fixed numbers: rewrite)
  mkdir -p /etc/modprobe.d
  # A negative index is a mask of allowed card numbers: -16 = first free card from 4 up. Cards 0-3 are the S-4's own:
  # serial MIDI, codec and (in gadget mode) the USB audio and USB MIDI gadgets. A fixed number fails if it is taken.
  printf '# audio-routing: USB audio interfaces use ALSA cards 4+ (0-3: serial MIDI, codec, USB audio/MIDI gadgets)\noptions snd-usb-audio index=-16,-16,-16,-16,-16,-16,-16,-16\n' >"$MODCONF" &&
    say "USB audio interfaces pinned to ALSA cards 4+ ($MODCONF)"
}
unpin_cards() { [ -f "$MODCONF" ] && rm -f "$MODCONF" && say "removed $MODCONF"; return 0; }
reload_usb_audio() {  # applies the module options now when no interface is in use; prints "now" or "restart"
  if [ -d /sys/module/snd_usb_audio ]; then
    [ "$(cat /sys/module/snd_usb_audio/refcnt 2>/dev/null)" = 0 ] && rmmod snd_usb_audio 2>/dev/null && modprobe snd_usb_audio 2>/dev/null &&
      { echo now; return; }
    echo restart
  else
    echo now
  fi
}

unwrap_msd() {
  "$LMSD" remove audio-routing
  # Audio Routing 1.2.1 and older replaced /usr/bin/msd itself
  if grep -q 'audio-routing: msd wrapper' "$MSD" 2>/dev/null && [ -f "$MSD.factory" ]; then
    mv "$MSD.factory" "$MSD" && say "restored the original $MSD"
  fi
  return 0
}

case "$1" in
  status)
    mount_slot
    echo "configured=$(configured) running=$(running) msd_pending=$([ -f $FLAG ] && echo 1 || echo 0) slot=$(slot) cards=$([ -f $MODCONF ] && echo pinned || echo default)"
    umount_slot
    ;;
  set)
    case "$2" in xhci | dwc2) ;; *) die "usage: usbmode.sh set xhci|dwc2" ;; esac
    mount_slot
    set_config "$2"
    umount_slot
    if [ "$2" = xhci ]; then wrap_msd; pin_cards; else unwrap_msd; rm -f "$FLAG"; fi
    sync
    ;;
  cards)
    case "$2" in
      pin) pin_cards; echo "applied=$(reload_usb_audio)" ;;
      repin) unpin_cards >/dev/null; pin_cards; echo "applied=$(reload_usb_audio)" ;;
      unpin) [ "$(mount_slot; configured; umount_slot)" = xhci ] && die "the USB audio click fix needs pinned cards; turn the fix off first"
        unpin_cards; echo "applied=$(reload_usb_audio)" ;;
      *) die "usage: usbmode.sh cards pin|unpin" ;;
    esac
    ;;
  msd-sync)
    unwrap_msd
    [ "$(mount_slot; configured; umount_slot)" = xhci ] && wrap_msd
    ;;
  msd-run)
    shift
    [ -e /sys/class/udc/fe980000.usb ] && exec /usr/bin/msd.factory "$@"
    exec sh "$0" msd-reboot
    ;;
  msd-reboot)
    # shown by S4-splash, like the original msd's message
    echo " USB MASS STORAGE<br><br>Restarting in USB device mode ..."
    say "mass storage requested in xHCI mode: restarting in gadget mode for one session"
    touch "$FLAG"
    mount_slot
    set_config dwc2
    umount_slot
    sleep 3
    reboot
    ;;
  boot)
    [ -f "$FLAG" ] || exit 0
    if [ "$(running)" = dwc2 ]; then
      say "running the pending mass-storage session"
      export MESA_GLES_VERSION_OVERRIDE=3.2
      S4-splash 'n=0; while ! check-usb >/dev/null && [ $n -lt 300 ]; do echo "Connect the S-4 to a computer for USB mass storage ..."; sleep 1; n=$((n + 1)); done'
      check-usb >/dev/null && S4-splash msd
    fi
    rm -f "$FLAG"
    mount_slot
    set_config xhci
    umount_slot
    say "mass-storage session over: restarting in xHCI mode"
    S4-splash 'echo " Restarting in USB host mode ..."; sleep 2' 2>/dev/null
    reboot
    ;;
  restore)
    mount_slot
    set_config dwc2
    umount_slot
    unwrap_msd
    unpin_cards
    rm -f "$FLAG"
    [ "$(running)" = xhci ] && say "the USB port returns to gadget mode after a restart"
    ;;
  *)
    sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
exit 0
