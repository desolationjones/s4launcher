#!/bin/sh
# Launcher installer for the Torso S-4. Lives at <USB drive>/launcher/install.sh.
#
# Started by the s4diagnostics stub at the root of the USB drive (the S-4 runs that file by itself when the drive
# is inserted, with the S-4 app stopped), or by the Launcher's own "update" option (--from-launcher).
# Safe to run repeatedly: an already-installed version is left alone (create launcher/FORCE to reinstall).
#
# Log: launcher-install.log on the USB drive and /opt/launcher/log/install.log.

PKG=$(cd "$(dirname "$0")" && pwd)
STICK=$(dirname "$PKG")
ROOT=/opt/launcher
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
FROM_LAUNCHER=0; [ "$1" = "--from-launcher" ] && FROM_LAUNCHER=1
NEW=$(tr -d '\r\n ' 2>/dev/null <"$PKG/VERSION")

STICKLOG="$STICK/launcher-install.log"
( : >>"$STICKLOG" ) 2>/dev/null || STICKLOG=/tmp/launcher-install.log
log() {
  line="$(date '+%Y-%m-%d %H:%M:%S') $*"
  echo "$line"
  echo "$line" >>"$STICKLOG" 2>/dev/null
  [ -d "$ROOT/log" ] && echo "$line" >>"$ROOT/log/install.log"
}
SPLASH=""
splash() {  # splash TEXT [SECONDS]: message on the S-4's screen (not when run from the Launcher)
  [ $FROM_LAUNCHER = 1 ] && return
  [ -n "$SPLASH" ] && kill "$SPLASH" 2>/dev/null && wait "$SPLASH" 2>/dev/null
  SPLASH=""
  [ -x "$PKG/bin/launcher" ] || return
  if [ -n "$2" ]; then "$PKG/bin/launcher" --splash "$1" --seconds "$2" >/dev/null 2>&1
  else "$PKG/bin/launcher" --splash "$1" >/dev/null 2>&1 & SPLASH=$!; fi
}
finish() {  # finish CODE MESSAGE
  log "RESULT: $2"
  log "==== end ===="
  sync
  if [ "$1" = 0 ]; then splash "$2" 3; else splash "Install failed: $2. See launcher-install.log on the USB drive." 8; fi
  exit "$1"
}

log "==== Launcher installer v$NEW (from $PKG$([ $FROM_LAUNCHER = 1 ] && echo ', started by the Launcher')) ===="
# Show something at once: reading the package can take a minute on the S-4 (USB drives read at about 40 KB/s as host,
# measured 2026-11-30), and a blank screen with a flashing drive light looks like a hang.
splash "Launcher v$NEW: checking the files on the USB drive. This can take a minute. Don't unplug the drive."
T0=$(cut -d' ' -f1 /proc/uptime)
log "system: $(uname -sm), $(grep PRETTY_NAME /etc/os-release 2>/dev/null | cut -d= -f2 | tr -d '"')"

# ---- 1. checks --------------------------------------------------------------------------------------------
[ -n "$NEW" ] || finish 1 "no VERSION file in $PKG (incomplete copy?)"
[ "$(uname -m)" = aarch64 ] || finish 1 "this is not an S-4 (architecture $(uname -m))"
[ -x /usr/bin/S4-service ] || finish 1 "/usr/bin/S4-service missing: this does not look like an S-4"
for f in bin/launcher bin/launcher-pkg bin/launcher-ctl bin/launcher-msd bin/launcher-safemode bin/s4-overlay bin/s4-input lib/libs4hook.so S30s4 uninstall.sh apps/factory/app.sh; do
  [ -f "$PKG/$f" ] || finish 1 "missing $f in $PKG (incomplete copy?)"
done
if [ -f "$PKG/SHA256SUMS" ]; then
  if ( cd "$PKG" && sha256sum -c SHA256SUMS >/tmp/launcher-sums.txt 2>&1 ); then
    log "checksums OK ($(awk -v a="$T0" -v b="$(cut -d' ' -f1 /proc/uptime)" 'BEGIN { printf "%.0f", b - a }') s to read the package)"
  else
    grep -v ': OK$' /tmp/launcher-sums.txt | while read -r l; do log "  $l"; done
    finish 1 "files on the USB drive are damaged (checksum mismatch); copy them again"
  fi
else
  log "warning: no SHA256SUMS, files not verified"
fi

# ---- 2. optional Wi-Fi + SSH key (values come from the s4diagnostics stub) ----------------------------------
clean() { printf '%s' "$1" | tr -d '\r'; }
WIFI_SSID=$(clean "$WIFI_SSID"); WIFI_PASS=$(clean "$WIFI_PASS"); WIFI_COUNTRY=$(clean "$WIFI_COUNTRY")
WIFI_HIDDEN=$(clean "$WIFI_HIDDEN")
case "$WIFI_SSID" in
  "" | YourNetworkName) [ $FROM_LAUNCHER = 1 ] || log "Wi-Fi: no network set in s4diagnostics (placeholder), skipping" ;;
  *)
    if [ "$WIFI_PASS" = YourPassword ]; then
      log "Wi-Fi: the password is still the placeholder 'YourPassword'; skipping (use '' for an open network)"
    else
      r=$(WIFI_PASS="$WIFI_PASS" WIFI_COUNTRY="$WIFI_COUNTRY" sh "$PKG/apps/wifi-setup/wifi.sh" add "$WIFI_SSID" "${WIFI_HIDDEN:-0}" 2>&1)
      case "$r" in
        changed) log "Wi-Fi: saved network '$WIFI_SSID'"; log "Wi-Fi: $(sh "$PKG/apps/wifi-setup/wifi.sh" apply 2>&1)"
          ( n=0; while [ $n -lt 30 ]; do
              ip=$(ip -4 addr show wlan0 2>/dev/null | awk '/inet /{ sub(/\/.*/, "", $2); print $2; exit }')
              [ -n "$ip" ] && { log "Wi-Fi: IP address $ip (ssh root@$ip)"; sync; exit 0; }
              sleep 2; n=$((n + 1)); done
            log "Wi-Fi: no IP address after 60 s"; sync ) & ;;
        unchanged) log "Wi-Fi: network '$WIFI_SSID' already saved, unchanged" ;;
        *) log "Wi-Fi: FAILED to save '$WIFI_SSID': $r" ;;
      esac
    fi ;;
esac
if [ -s "$STICK/authorized_keys" ]; then
  # /persistent/authorized_keys is copied to /root/.ssh at every boot (S21init) and survives OS updates
  mkdir -p /root/.ssh && chmod 700 /root/.ssh
  for dest in /persistent/authorized_keys /root/.ssh/authorized_keys; do
    touch "$dest"
    tr -d '\r' <"$STICK/authorized_keys" | while IFS= read -r k; do
      [ -n "$k" ] && ! grep -qxF "$k" "$dest" && echo "$k" >>"$dest"
    done
    chmod 600 "$dest"
  done
  log "SSH: authorized_keys installed"
fi

# ---- 3. version check -----------------------------------------------------------------------------------------
OLD=$(tr -d '\r\n ' 2>/dev/null <"$ROOT/VERSION")
FORCE=0; { [ -f "$PKG/FORCE" ] || [ -n "$LAUNCHER_FORCE" ]; } && FORCE=1
vercmp() { awk -v a="$1" -v b="$2" 'BEGIN { na = split(a, x, "."); nb = split(b, y, "."); n = na > nb ? na : nb
  for (i = 1; i <= n; i++) { p = x[i] + 0; q = y[i] + 0; if (p < q) { print -1; exit } if (p > q) { print 1; exit } } print 0 }'; }
if [ -n "$OLD" ] && grep -q LAUNCHER_INIT /etc/init.d/S30s4 2>/dev/null && [ $FORCE = 0 ]; then
  c=$(vercmp "$NEW" "$OLD")
  [ "$c" = 0 ] && finish 0 "Launcher v$OLD is already installed, nothing to do (add a file named FORCE to the launcher folder to reinstall)"
  [ "$c" -lt 0 ] && finish 0 "Launcher v$OLD is newer than v$NEW on the USB drive, nothing done (FORCE to downgrade)"
fi
[ $FORCE = 1 ] && log "FORCE: reinstalling"
splash "Installing Launcher v$NEW ... Don't unplug the drive."
log "installing Launcher v$NEW${OLD:+ over v$OLD}"

# ---- 4. files -------------------------------------------------------------------------------------------------
mkdir -p "$ROOT/bin" "$ROOT/apps" "$ROOT/log" "$ROOT/data" || finish 1 "cannot create $ROOT"
put() {  # put SRC DEST MODE: copy next to DEST, then rename (safe while the old file is running)
  cp "$1" "$2.new" && chmod "$3" "$2.new" && mv -f "$2.new" "$2" || finish 1 "cannot write $2 (disk full?)"
}
put "$PKG/bin/launcher" "$ROOT/bin/launcher" 755
put "$PKG/bin/launcher-pkg" "$ROOT/bin/launcher-pkg" 755
put "$PKG/bin/launcher-ctl" "$ROOT/bin/launcher-ctl" 755
put "$PKG/bin/launcher-msd" "$ROOT/bin/launcher-msd" 755
put "$PKG/bin/launcher-safemode" "$ROOT/bin/launcher-safemode" 755
put "$PKG/bin/s4-overlay" "$ROOT/bin/s4-overlay" 755
put "$PKG/bin/s4-input" "$ROOT/bin/s4-input" 755
# the running input service is the old version: the Launcher starts the new one
for p in $(pidof s4-input); do kill "$p" 2>/dev/null; done
mkdir -p "$ROOT/lib"
put "$PKG/lib/libs4hook.so" "$ROOT/lib/libs4hook.so" 644
put "$PKG/uninstall.sh" "$ROOT/uninstall.sh" 755
log "installed $ROOT/bin"

# keep the stock init script for "Restore factory boot"
if [ ! -f "$ROOT/S30s4.factory" ]; then
  # the current script if it is the factory one (or a newer OS's version of it), else the copy in this package
  if grep -q "S4-service" /etc/init.d/S30s4 && ! grep -q LAUNCHER_INIT /etc/init.d/S30s4; then
    cp -p /etc/init.d/S30s4 "$ROOT/S30s4.factory" && log "saved the stock /etc/init.d/S30s4"
  else
    cp "$PKG/S30s4.stock" "$ROOT/S30s4.factory" && log "/etc/init.d/S30s4 was already modified; using the package's stand-in for the stock script"
  fi
fi
put "$PKG/S30s4" /etc/init.d/S30s4 755
log "installed /etc/init.d/S30s4 (boot starts the Launcher; hold CTRL at power-on to skip it)"

echo "$NEW" >"$ROOT/VERSION"  # before the apps: they may require launcher>=version

# ---- 5. bundled apps ----------------------------------------------------------------------------------------
# Each bundled app is installed once ($ROOT/bundled.list remembers which); after that only updated.
# An app the user removed stays removed.
mf() { sed -n "/^# === LAUNCHER APP ===/,/^# === END ===/s/^#[[:space:]]*$2:[[:space:]]*//p" "$1" | head -n 1 | tr -d '\r'; }
APPFAIL=0
for d in "$PKG"/apps/*/; do
  d=${d%/}; a="$d/app.sh"
  [ -f "$a" ] || continue
  id=$(mf "$a" id); ver=$(mf "$a" version); sys=$(mf "$a" system)
  have=$(mf "$ROOT/apps/$id/app.sh" version 2>/dev/null)
  if [ -n "$have" ]; then
    [ "$(vercmp "$ver" "$have")" -le 0 ] && [ $FORCE = 0 ] && { log "app $id $have is up to date"; continue; }
  elif [ "$sys" != yes ] && grep -qx "$id" "$ROOT/bundled.list" 2>/dev/null; then
    log "app $id was removed earlier, skipping"; continue
  fi
  splash "Installing Launcher v$NEW: app $(mf "$a" name) ... Don't unplug the drive."
  if LAUNCHER_PKG_DOWNGRADE=$FORCE "$ROOT/bin/launcher-pkg" install "$d" >/tmp/launcher-install-pkg.txt 2>&1; then
    log "app $id $ver installed${have:+ (was $have)}"
    grep -qx "$id" "$ROOT/bundled.list" 2>/dev/null || echo "$id" >>"$ROOT/bundled.list"
  else
    log "app $id FAILED:"; tail -n 5 /tmp/launcher-install-pkg.txt | while read -r l; do log "  $l"; done
    APPFAIL=$((APPFAIL + 1))
  fi
done

[ -f "$ROOT/launcher.conf" ] || printf 'default=factory\ntimeout=5\nfast_boot=0\nserver=\norder=\n' >"$ROOT/launcher.conf"
sync
[ $APPFAIL -gt 0 ] && finish 1 "Launcher v$NEW installed, but $APPFAIL app(s) failed"
finish 0 "Launcher v$NEW installed${OLD:+ (was v$OLD)}"
