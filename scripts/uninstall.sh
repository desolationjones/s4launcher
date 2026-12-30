#!/bin/sh
# Restore the stock boot: the S-4 app starts directly, without the Launcher.
#   /opt/launcher/uninstall.sh           restore /etc/init.d/S30s4 (Launcher files stay)
#   /opt/launcher/uninstall.sh --purge   also remove all apps (and their boot services) and /opt/launcher
ROOT=/opt/launcher
LOG=$ROOT/log/launcher.log
say() { echo "$*"; echo "$(date '+%Y-%m-%d %H:%M:%S') uninstall: $*" >>"$LOG" 2>/dev/null; }
if [ ! -f "$ROOT/S30s4.factory" ]; then say "ERROR: no stock init script at $ROOT/S30s4.factory"; exit 1; fi
if ! grep -q "S4-service" "$ROOT/S30s4.factory"; then say "ERROR: $ROOT/S30s4.factory does not look like the stock script"; exit 1; fi
cp "$ROOT/S30s4.factory" /etc/init.d/S30s4.tmp && chmod 755 /etc/init.d/S30s4.tmp && mv /etc/init.d/S30s4.tmp /etc/init.d/S30s4 || {
  say "ERROR: could not write /etc/init.d/S30s4"; exit 1; }
sync
say "stock /etc/init.d/S30s4 restored; the S-4 app starts directly at the next boot"
if [ "$1" = "--purge" ]; then
  for a in "$ROOT"/apps/*/app.sh; do
    [ -f "$a" ] || continue
    id=$(basename "$(dirname "$a")")
    grep -q '^# *system: *yes' "$a" && continue
    "$ROOT/bin/launcher-pkg" remove "$id"
  done
  # the mass-storage wrapper goes when the last app hook does; make sure the factory script is back
  [ -x "$ROOT/bin/launcher-msd" ] && rm -f "$ROOT"/msd.d/* && "$ROOT/bin/launcher-msd" remove none
  for p in $(pidof s4-input); do kill "$p" 2>/dev/null; done
  cd / && rm -rf "$ROOT"
  sync
  echo "removed $ROOT"
fi
exit 0
